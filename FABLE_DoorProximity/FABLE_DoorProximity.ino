/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  FABLE_DoorProximity.ino — 메인 Arduino 스케치
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  Blog    : https://blog.naver.com/ozsys/223024987084
 *  License : CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [프로젝트 개요]
 *    BLE 기반 iPhone / Apple Watch 자동 감지 현관 도어 제어 시스템.
 *    등록된 기기가 근접하면 자동으로 도어락을 오픈하여 비밀번호 입력
 *    없이 집에 들어갈 수 있게 하는 편의 기기.
 *
 *  [주요 기능]
 *    • BLE Passive Scan + IRK 기반 iPhone / Apple Watch 자동 식별
 *    • RSSI 자동 학습 → 설치 환경별 개인화된 거리 판정
 *    • 등록 기기 최대 30대 (NVS 영속)
 *    • HID Keyboard + Heart Rate Service 동시 페어링 (iPhone + Watch)
 *    • USB Serial CLI (기기 관리 / 진단)
 *    • WiFi AP + Captive Portal 웹 UI (설정 / 실시간 로그 / 웹 CLI)
 *    • 2단계 Factory Reset (BLE 만 / 전체)
 *
 *  [핵심 기술]
 *    - BLE Passive Scan (NimBLE-Arduino 2.5.0)
 *    - iPhone / Apple Watch RPA → IRK 해석 (AES-128 기반)
 *    - RSSI 자동 학습 기반 거리 판정
 *    - FreeRTOS Queue 비동기 로그 시스템 (Core 1 전용 Task)
 *    - NVS 영속 저장 (fable_dp / fable_wifi 네임스페이스 분리)
 *    - BLE + WiFi Coex 듀티 조정 (SCAN_WINDOW = 30%)
 *
 *  [하드웨어]
 *    - ESP32-S3 DevKitC-1 (GPIO 48 내장 WS2812)
 *    - AQY212EH 솔리드스테이트 릴레이 (150Ω 전류 제한, 5000 Vrms 절연)
 *
 *  [라이브러리 의존성]
 *    - NimBLE-Arduino 2.5.0 (라이브러리 매니저)
 *    - Ticker             (ESP32 Arduino 내장)
 *    - Preferences        (ESP32 Arduino 내장)
 *    - WiFi / WebServer / DNSServer / ESPmDNS (ESP32 Arduino 내장)
 *    - mbedtls            (ESP-IDF 내장, AES-128 계산용)
 *    - Adafruit NeoPixel  (선택, led_ctrl 사용 시)
 *
 *  [아키텍처 개요]
 *
 *                  ┌─────────────┐
 *                  │   setup()   │  (한 번만)
 *                  └──────┬──────┘
 *                         │  모든 모듈 초기화 (의존성 순서)
 *                         ▼
 *                  ┌─────────────┐
 *                  │   loop()    │  (Core 1 에서 계속 순회)
 *                  └──────┬──────┘
 *                         │
 *         ┌───────────────┼───────────────┬──────────────┐
 *         ▼               ▼               ▼              ▼
 *    do_led_loop    serial_cli_task   server_task   wifi_portal_task
 *    (LED 점멸)     (USB CLI 입력)    (BLE 후처리)  (HTTP + DNS 처리)
 *
 *    별도 Task :
 *      - log_task       (Core 1)  비동기 로그 출력 전담
 *      - NimBLE host    (Core 0)  BLE 스택 내부
 *      - WiFi driver    (Core 0)  WiFi 스택 내부
 *      - Ticker callback         1초 주기 작업들
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include <Ticker.h>
#include <Preferences.h>

#include "config.h"
#include "utils.h"
#include "log_queue.h"
#include "sys_state.h"
#include "do_led.h"
#include "door_ctrl.h"
#include "device_registry.h"
#include "ble_scanner.h"
#include "ble_server.h"
#include "serial_cli.h"
#include "wifi_portal.h"   // WiFi AP + Captive Portal
#include "log_sse.h"       // 웹 로그 뷰어 링 버퍼


// ═══════════════════════════════════════════════════════════
//  Ticker (1초 주기 작업 타이머)
// ═══════════════════════════════════════════════════════════
// ESP32 Ticker는 esp_timer를 래핑. 내부적으로 esp_timer Task에서
// 호출되므로 ISR이 아닌 일반 Task 컨텍스트. delay() 외 모든 API 사용 가능.
Ticker g_tick_1sec;


// ═══════════════════════════════════════════════════════════
//  메인 모듈 내부 상태
// ═══════════════════════════════════════════════════════════
static uint32_t s_pairing_timer = 0;    // 페어링 모드 경과 시간 (초)
static uint32_t s_reboot_timer  = 0;    // 자동 재시작 누적 카운트
static uint32_t s_longkey_timer = 0;    // 학습키 길게 누름 카운트
static bool     s_key_prev      = HIGH; // 이전 키 상태 (edge detection용)


// 외부 접근용: CLI의 `pair` 명령이 페어링 타이머 리셋에 사용
void pairing_timer_reset() { s_pairing_timer = 0; }


// ═══════════════════════════════════════════════════════════
//  1초 Ticker 콜백
// ═══════════════════════════════════════════════════════════

// [실행 컨텍스트]
//   ESP32의 Ticker는 esp_timer Task에서 호출됨 (ISR 아님).
//   따라서 delay(), printf() 등 일반 API 사용 가능.
//
// [여기서 처리하는 일]
//   1. 도어 쿨다운 타이머 감소
//   2. BLE 스캐너의 near/miss 타이머 처리
//   3. 페어링 모드 60초 타임아웃
//   4. 자동 재부팅 카운트 (10일)
//   5. 학습키 입력 감지 (짧게/길게)
void on_tick_1sec() {
    // ── 1) 도어 쿨다운 감소 ──────────────────────────────
    door_ctrl_tick();

    // ── 2) BLE 스캐너 타이머 처리 ───────────────────────
    // Near 상태 슬롯의 miss_timer/loss_timer 증가/체크
    scanner_tick();

    // ── 3) 페어링 모드 타임아웃 ─────────────────────────
    // 60초간 페어링 안 되면 재부팅하여 평상시로 복귀
    if (g_pairing_mode) {
        s_pairing_timer++;
        if (s_pairing_timer >= PAIRING_TIMEOUT_SEC) {
            DBG("[MAIN] Pairing timeout → reboot\n");
            utils_reboot("pairing timeout");
        }
    }

    // ── 4) 자동 재부팅 카운트 ──────────────────────────
    // 10일마다 자발적 재부팅 (Heap 단편화, 미세 메모리 누수 대응)
    s_reboot_timer++;
    if (s_reboot_timer >= AUTO_REBOOT_SEC) {
        DBG("[MAIN] Auto reboot (interval=%ds)\n", AUTO_REBOOT_SEC);
        utils_reboot("auto reboot");
    }

    // ── 5) 학습키 처리 (edge detection) ─────────────────
    bool key_cur = digitalRead(PAIRING_PIN);  // Active LOW

    if (key_cur == LOW) {
        // 키 눌린 상태 → 카운트 증가
        s_longkey_timer++;

        // 10초 이상 누름 → Factory Reset
        if (s_longkey_timer >= LONGKEY_SEC) {
            DBGE("[MAIN] Long key → factory reset\n");
            sys_event(EVT_FACTORY_RESET);
            registry_delete_all();
            NimBLEDevice::deleteAllBonds();
            utils_reboot("long key factory reset");
        }
    } else {
        // 키 뗐음 → 짧게 누름 감지 (이전=LOW, 현재=HIGH, 10초 미만)
        if (s_key_prev == LOW && s_longkey_timer < LONGKEY_SEC) {
            // 이미 페어링 중이거나 BT 연결 중이면 무시
            if (!g_pairing_mode && !g_device_connected) {
                DBGE("[MAIN] Short key → Pairing Mode\n");
                s_pairing_timer = 0;
                g_pairing_mode  = true;
                server_set_pairing_mode(true);
                sys_event(EVT_PAIRING_START);
                DBGE("[MAIN] Pairing Mode ON (timeout=%ds)\n", PAIRING_TIMEOUT_SEC);
            }
        }
        s_longkey_timer = 0;
    }

    // edge detection을 위해 현재 상태 저장
    s_key_prev = key_cur;
}


// ═══════════════════════════════════════════════════════════
//  setup() — 부팅 시 1회 실행
// ═══════════════════════════════════════════════════════════

// [초기화 순서의 근거]
//   의존성 낮은 것부터 높은 것 순으로. 특히:
//   1. Serial + 로그 시스템이 먼저 (이후 모듈들이 로그 사용하므로)
//   2. NVS (device_registry)가 BLE보다 먼저 (BLE 서버가 기기 목록 참조)
//   3. Ticker는 맨 마지막 (모든 모듈 준비 후 주기 작업 시작)
void setup() {
    // ── 0) Serial 초기화 ─────────────────────────────────
    Serial.begin(DEBUG_BAUD);

    // USB CDC 재연결 대기 (최대 3초)
    // PC Serial Monitor가 열려있으면 즉시 통과,
    // 안 열려있어도 3초 후 자동 진행 (현장 배포 시에도 지연 없음)
    uint32_t t = millis();
    while (!Serial && (millis() - t < 3000)) {
        delay(10);
    }
    delay(100);  // Serial 안정화 시간
  
    utils_print_banner();     // 부팅 배너

    // ── 1) WDT 초기화 ───────────────────────────────────
    utils_init();

    // ── 2) 로그 시스템 (Queue + Task) 시작 ──────────────
    // 이후 DBG 매크로들이 비동기 로그 사용 가능
    log_init();

    // [Phase 2 단계 D] 웹 로그 뷰어용 링 버퍼 초기화
    // log_init() 이후에 호출 — log_task가 push를 시작하기 전에 버퍼 준비되어야 함
    log_sse_init();

    utils_print_sysinfo();    // 시스템 정보

    // ── 3) GPIO 초기화 ──────────────────────────────────
    pinMode(PAIRING_PIN, INPUT_PULLUP);   // 학습키 (내부 풀업)
    do_led_init();                         // WS2812B LED
    door_ctrl_init();                      // 릴레이 GPIO

    // ── 4) NVS에서 기기 목록 로드 ───────────────────────
    registry_init();
    registry_print_all();

    // ── 5) 저장된 도어 timeout 복원 ─────────────────────
    // CLI timeout 명령으로 변경했다면 그 값 사용
    {
        Preferences p;
        p.begin(NVS_NAMESPACE, true);  // true = read-only
        uint32_t saved = p.getUInt(NVS_KEY_TIMEOUT, DOOR_RETRY_TIMEOUT);
        p.end();
        door_ctrl_set_timeout((uint8_t)saved);
    }

    // ── 6) WiFi AP + Captive Portal ─────────────────────
    // [순서 중요] BLE 보다 먼저 WiFi AP 를 시동합니다.
    //
    // 이유: ESP32 의 BLE/WiFi coex 스케줄러는 "먼저 초기화된 스택" 을
    //       기준으로 타임슬롯을 할당합니다. 나중에 올라온 스택은
    //       양보해야 하는 쪽이 됩니다.
    //
    //       반대 순서 (BLE 먼저 → WiFi 나중) 에서는 BLE 가 거의 상시
    //       채널을 점유하여 iPhone 의 WPA2 4-way handshake (수십~수백
    //       ms 연속 송수신 필요) 가 중간에 끊겨 실패합니다
    //       ("연결할 수 없음" 메시지 + Serial 로그에는 아무것도 안 찍힘).
    //
    //       WiFi 를 먼저 올리면 coex 가 WiFi 이벤트를 우선 스케줄하므로
    //       WPA2 핸드셰이크가 안정적으로 완료됩니다.
    wifi_portal_init();

    // ── 7) BLE 장치명 생성 + 서버 초기화 ────────────────
    // 이름은 "FABLE-XXXXXXXX-KEY" 형식 (MAC CRC32 기반)
    char dev_name[40];
    utils_make_device_name(dev_name, sizeof(dev_name));
    DBGE("[MAIN] BLE Name: %s\n", dev_name);

    server_init(dev_name);    // HID 서비스 구성, 광고 초기화

    // ── 8) BLE 스캐너 시작 ──────────────────────────────
    scanner_init();           // Passive Scan 무한 시작

    // ── 8-b) USB Serial CLI ─────────────────────────────
    serial_cli_init();

    // ── 9) 1초 Ticker 시작 ──────────────────────────────
    g_tick_1sec.attach(1.0f, on_tick_1sec);

    // ── 10) 부팅 완료 시각적 알림 ──────────────────────
    // Green LED 2회 점멸 (1.2초 blocking)
    do_led_post("0,15,0,1200,blink,300");
    delay(1200);

    sys_init();  // SYS_IDLE 상태 진입 (Green 천천히 점멸)

    DBGE("[MAIN] Setup complete. Scanning...\n");
}


// ═══════════════════════════════════════════════════════════
//  loop() — 무한 반복
// ═══════════════════════════════════════════════════════════

// [loop의 역할]
//   여기서는 "폴링 스타일" 모듈들만 호출. 실제 작업은 각 모듈이
//   알아서 함.
//
//   주요 활동은 다른 곳에서 일어남:
//   - BLE 스캔 콜백 → NimBLE 내부 Task
//   - BLE 연결 이벤트 → NimBLE 내부 Task
//   - 1초 주기 작업 → Ticker 콜백 (esp_timer Task)
//   - 로그 출력 → log_task (Core 1)
//
// [WDT reset의 중요성]
//   utils_wdt_reset()을 빠트리면 30초 후 자동 재부팅.
//   loop 본문이 절대 30초 이상 블로킹되지 않도록 주의!
void loop() {
    utils_wdt_reset();     // "나 살아있어" 신호

    // LED 점멸 타이밍 처리 (millis 기반, 비블로킹)
    do_led_loop();

    // USB Serial CLI 입력 처리 (Serial.available 폴링)
    serial_cli_task();

    // BLE 스캔 재개 (BT 연결 중이면 내부에서 return)
    scanner_start();

    // BLE 서버 콜백에서 예약된 disconnect/재부팅 처리
    server_task();

    // WiFi Captive Portal — HTTP + DNS 요청 폴링 (non-blocking)
    wifi_portal_task();

    delay(100);  // 100ms 마다 순회 (CPU 양보)
}
