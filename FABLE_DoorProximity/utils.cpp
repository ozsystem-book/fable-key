/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  utils.cpp — 유틸리티 함수 구현
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 *
 *  Target : ESP-IDF 5.x (Arduino-ESP32 3.3.x) 호환
 * ════════════════════════════════════════════════════════════════
 *
 *  [WDT (Watchdog Timer) 동작 원리]
 *    WDT 는 CPU 와 독립된 하드웨어 타이머입니다. 설정된 시간이 지나기
 *    전에 `esp_task_wdt_reset()` 이 호출되지 않으면, WDT 가 panic 을
 *    발생시켜 시스템을 강제 재부팅합니다.
 *
 *    원리를 비유하자면: 주기적으로 "아직 깨어 있어" 라고 알람을 꺼줘야
 *    하는 모래시계. 알람이 울리면 하드웨어가 "너는 멈췄다" 고 판단.
 *
 *    이 프로젝트의 메인 루프는 100 ms 주기이고 WDT 타임아웃은 30 초.
 *    즉 한 번의 loop() 호출이 30초 이상 끝나지 않으면 재부팅됩니다.
 *    대부분의 hang/deadlock 상황을 자동으로 회복시키는 안전 장치.
 *
 *  [CRC32 를 MAC 축약에 쓰는 이유]
 *    ESP32 의 eFuse MAC 은 48 bit (6 bytes) 로 길이가 길어서 사용자
 *    표시용 이름에 그대로 넣기엔 어색합니다.
 *    CRC32 로 축약하면 32 bit (4 bytes, 8자리 hex) 로 짧으면서도
 *    서로 다른 MAC 이 같은 CRC 를 가질 확률이 매우 낮아 실용적 고유성
 *    을 유지합니다 (수십억 대 규모에서나 충돌 고민).
 *
 *    결과 예:
 *      MAC  = 60:57:C8:43:53:92
 *      CRC  = 0x4189E2E0
 *      이름 = "FABLE-4189E2E0-KEY" (BLE)
 *             "FABLE-4189E2E0"     (WiFi SSID, "-KEY" 제거)
 * ════════════════════════════════════════════════════════════════
 */
#include "utils.h"
#include <esp_task_wdt.h>
#include <esp_system.h>
#include <esp_efuse.h>        // esp_efuse_mac_get_default

// 부팅 시각 (uptime 계산용 기준점).
// utils_init() 에서 기록되며, 이후 millis() 와의 차로 uptime 산출.
static uint32_t s_boot_ms = 0;


// ═══════════════════════════════════════════════════════════
//  WDT 관리
// ═══════════════════════════════════════════════════════════

// WDT 초기화.
//
// [ESP-IDF 버전별 API 차이]
//   Arduino-ESP32 3.x 는 ESP-IDF 5.x 기반이라 예전 4.x API 와
//   시그니처가 다릅니다. 구버전 호환을 위해 컴파일 타임 분기:
//     - 5.x : 구조체로 옵션 전달 (esp_task_wdt_config_t)
//     - 4.x : 단순 2-인자 함수 (timeout, panic 플래그)
//
// [Arduino 런타임과의 충돌 회피]
//   Arduino-ESP32 는 이미 setup() 진입 시 기본 WDT 를 initialize 해둡니다.
//   그래서 esp_task_wdt_init() 를 다시 부르면 "already initialized" 에러.
//   대신 reconfigure 로 기존 WDT 의 타임아웃만 우리가 원하는 값으로 변경.
void utils_init() {
    s_boot_ms = millis();

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    // ESP-IDF 5.x 스타일: 구조체로 설정값 전달
    esp_task_wdt_config_t wdt_cfg = {
        .timeout_ms     = WDT_TIMEOUT_SEC * 1000,
        .idle_core_mask = 0,       // 특정 코어 제외 안 함 (모든 코어 감시)
        .trigger_panic  = true,    // 만료 시 panic → 자동 재부팅 트리거
    };
    esp_task_wdt_reconfigure(&wdt_cfg);
#else
    // ESP-IDF 4.x 스타일
    esp_task_wdt_init(WDT_TIMEOUT_SEC, true);
#endif

    // 현재 Task (메인 loop 가 도는 Arduino Task) 를 WDT 감시 대상에 추가.
    // NULL = "나 자신".
    esp_task_wdt_add(NULL);
    DBG("[UTILS] WDT enabled (%ds)\n", WDT_TIMEOUT_SEC);
}

// WDT 에 "살아있음" 신호.
// loop() 내에서 WDT_TIMEOUT_SEC 이내마다 반드시 호출되어야 합니다.
// 호출을 빠뜨리는 순간이 있으면 그 경로에 hang 이 있다는 단서.
void utils_wdt_reset() {
    esp_task_wdt_reset();
}


// ═══════════════════════════════════════════════════════════
//  안전한 재시작
// ═══════════════════════════════════════════════════════════

// 재시작 직전 로그 flush 를 보장하는 래퍼.
//
// [왜 300ms 인가]
//   log_queue 모듈이 비동기 큐를 통해 Serial 로 로그를 내보내므로,
//   ESP.restart() 를 즉시 호출하면 마지막 메시지가 Serial buffer 를
//   빠져나오지 못한 채로 재부팅이 발생할 수 있습니다.
//   300 ms 는 큐에 쌓인 수십 줄이 115200 bps Serial 로 모두 빠져나갈
//   충분한 시간.
//
// [주의]
//   이 함수는 리턴하지 않습니다. 호출 후 코드를 쓰지 마세요.
void utils_reboot(const char* reason) {
    DBG("\n[UTILS] Rebooting... reason: %s\n\n", reason);
    delay(300);     // 비동기 로그 큐의 flush 보장
    ESP.restart();  // 여기서 하드웨어 reset → 다시 setup() 부터 시작
}


// ═══════════════════════════════════════════════════════════
//  CRC32 계산
// ═══════════════════════════════════════════════════════════

// 표준 CRC-32/MPEG-2.
//   초기값    : 0xFFFFFFFF
//   다항식    : 0x04C11DB7 (big-endian, MSB 먼저)
//   최종 XOR  : 0xFFFFFFFF
//
// [왜 이 변종인가]
//   IEEE 802.3 Ethernet FCS (비트-리버스 변종) 와 달리, MPEG-2 계열은
//   단순 MSB-first 시프트 방식이라 코드가 짧고 이해하기 쉽습니다.
//   암호학적 품질이 필요 없는 단순 식별자 생성에 적합.
//
// [성능]
//   6 bytes MAC 해시 정도는 수 마이크로초 안에 끝나 실시간 부담 없음.
uint32_t utils_get_crc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i] << 24;        // 상위 바이트에 data 주입
        for (int j = 0; j < 8; j++) {           // 1바이트 = 8 bit 처리
            if (crc & 0x80000000) crc = (crc << 1) ^ 0x04C11DB7;
            else                  crc <<= 1;
        }
    }
    return crc ^ 0xFFFFFFFF;   // 최종 XOR 로 마무리
}


// ═══════════════════════════════════════════════════════════
//  BLE 장치명 생성
// ═══════════════════════════════════════════════════════════

// ESP32 의 eFuse MAC 기반으로 BLE 장치명을 결정적으로 생성.
//
// [eFuse MAC 이란]
//   Espressif 가 공장에서 각 칩에 구워 넣는 고유 48-bit 식별자.
//   변경 불가능하므로, 이를 기반으로 만든 이름은 하드웨어 일생 동안
//   불변입니다. 펌웨어를 다시 올려도 같은 이름이 나옵니다.
//
// [왜 "-KEY" 접미사인가]
//   iPhone 의 BT 설정 메뉴는 장치 종류별 아이콘으로 표시합니다.
//   우리 프로젝트는 HID Keyboard 서비스 (UUID 0x1812) 를 광고하므로
//   iPhone 에서 "키보드" 아이콘으로 표시됩니다.
//   이름에 "-KEY" 를 붙이면 사용자가 BT 메뉴에서 "아 이게 키보드처럼
//   연결되는 장치구나" 를 직관적으로 인지할 수 있습니다.
//
// [WiFi SSID 와의 공유]
//   wifi_config 모듈의 `wifi_config_make_default_ssid()` 는 이 함수를
//   호출한 뒤 "-KEY" 만 떼어서 WiFi SSID 로 사용합니다.
//   → BLE "FABLE-4189E2E0-KEY" 와 WiFi "FABLE-4189E2E0" 가 같은
//     식별자를 공유 → 사용자가 한눈에 동일 기기 인식.
//
// [인자]
//   buf : 결과 저장 버퍼 (최소 20 bytes 권장; 한계는 snprintf 가 알아서)
//   len : 버퍼 크기 (널 종결자 포함)
void utils_make_device_name(char* buf, size_t len) {
    // eFuse MAC 은 64-bit 로 리턴되지만 실제로는 하위 48-bit (6 bytes) 만 유효.
    uint8_t mac[6];
    uint64_t chipid = ESP.getEfuseMac();
    mac[0] = (chipid >> 0)  & 0xFF;
    mac[1] = (chipid >> 8)  & 0xFF;
    mac[2] = (chipid >> 16) & 0xFF;
    mac[3] = (chipid >> 24) & 0xFF;
    mac[4] = (chipid >> 32) & 0xFF;
    mac[5] = (chipid >> 40) & 0xFF;

    // 6 bytes MAC → 4 bytes CRC → 8 자리 hex 문자열
    uint32_t crc = utils_get_crc32(mac, 6);
    snprintf(buf, len, "%s-%08X-KEY", DEVICE_NAME_PREFIX, crc);
}


// ═══════════════════════════════════════════════════════════
//  시스템 진단 / 부팅 배너
// ═══════════════════════════════════════════════════════════

// 부팅 후 경과 시간 (초 단위).
//
// [wrap-around 논점]
//   millis() 는 uint32_t 이므로 약 49.7 일 후 0 으로 wrap-around.
//   이 프로젝트는 AUTO_REBOOT_SEC (기본 10일) 주기로 자가 재부팅하므로
//   wrap 이 발생하는 시점까지 살아있지 않습니다 → 안전.
uint32_t utils_uptime_sec() {
    return (millis() - s_boot_ms) / 1000UL;
}

// 하드웨어/펌웨어 진단 정보 출력.
// 부팅 직후 한 번 호출되어 로그 첫 페이지에 프로파일이 남도록 하는 것이 관례.
//
// [출력 항목]
//   Chip ID     : eFuse 전체 (상위 16 bit + 하위 32 bit)
//   CPU Freq    : 현재 CPU 주파수 (보통 240 MHz)
//   Flash Size  : Flash 크기 (KB 단위)
//   Free Heap   : 지금 가용한 heap 바이트 수
//   IDF Version : 컴파일 시점의 ESP-IDF 버전 문자열
//   BT MAC      : BLE 인터페이스의 MAC (eFuse 와 동일)
void utils_print_sysinfo() {
    uint64_t chipid = ESP.getEfuseMac();
    DBG("[SYS] Chip ID     : %04X%08X\n",
        (uint16_t)(chipid >> 32), (uint32_t)chipid);
    DBG("[SYS] CPU Freq    : %d MHz\n", ESP.getCpuFreqMHz());
    DBG("[SYS] Flash Size  : %d KB\n", ESP.getFlashChipSize() / 1024);
    DBG("[SYS] Free Heap   : %d bytes\n", ESP.getFreeHeap());
    DBG("[SYS] IDF Version : %s\n", esp_get_idf_version());
    DBG("[SYS] BT MAC      : %02X:%02X:%02X:%02X:%02X:%02X\n",
        (uint8_t)(chipid >> 0),  (uint8_t)(chipid >> 8),
        (uint8_t)(chipid >> 16), (uint8_t)(chipid >> 24),
        (uint8_t)(chipid >> 32), (uint8_t)(chipid >> 40));
}

// 부팅 배너 출력 — 터미널에 시각적으로 구분되는 박스 표시.
//
// [주의] 유니코드 box-drawing 문자를 사용하므로 터미널이 UTF-8 을
//        지원해야 깨지지 않습니다. 대부분의 현대 시리얼 모니터는 OK.
//        문제가 있다면 DEBUG_SERIAL 을 다른 스트림으로 바꾸거나
//        ASCII-only 배너로 교체 가능.
//
// [직접 printf 사용 이유]
//   이 함수는 setup() 극초반에 호출되므로 log_queue 가 아직 초기화되지
//   않았을 수 있습니다. 그래서 DBG 매크로 대신 DEBUG_SERIAL.printf 를
//   직접 써서 blocking 하게 출력합니다.
void utils_print_banner() {
    char dev_name[40];
    utils_make_device_name(dev_name, sizeof(dev_name));

    DEBUG_SERIAL.printf("\n");
    DEBUG_SERIAL.printf("╔══════════════════════════════════════════╗\n");
    DEBUG_SERIAL.printf("║   FABLE Door Proximity v%-17s║\n", FW_VERSION);
    DEBUG_SERIAL.printf("║   BLE IRK-based Auto Door Control        ║\n");
    DEBUG_SERIAL.printf("╠══════════════════════════════════════════╣\n");
    DEBUG_SERIAL.printf("║   Compiled : %-28s║\n", FW_DATE);
    DEBUG_SERIAL.printf("║   Blog     : blog.naver.com/ozsys        ║\n");
    DEBUG_SERIAL.printf("║   Copyright(c) 2026 Woo Hyuk Joon        ║\n");
    DEBUG_SERIAL.printf("╠══════════════════════════════════════════╣\n");
    DEBUG_SERIAL.printf("║   BLE Name : %-28s║\n", dev_name);
    DEBUG_SERIAL.printf("╚══════════════════════════════════════════╝\n");
    DEBUG_SERIAL.printf("\n");
}
