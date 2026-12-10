/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  door_ctrl.cpp — 릴레이 기반 도어락 제어 구현
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [하드웨어 연결도]
 *
 *      ESP32-S3 (DOOR_SW_PIN = GPIO 42)
 *         │
 *         │ HIGH 출력 (3.3V)
 *         ↓
 *       [150 Ω]  ← 전류 제한 저항 (필수, 약 13.7 mA 유도)
 *         │
 *         ↓
 *       ┌─────────────────┐
 *       │   AQY212EH      │  솔리드스테이트 릴레이 (포토 커플러 + MOSFET)
 *       │   (애노드 입력) │
 *       │                 │
 *       │   출력 (접점)   │  ──→ 도어락 오픈 버튼 단자에 병렬 연결
 *       └─────────────────┘
 *
 *    [150 Ω 저항값 계산]
 *      VF (LED 순방향 전압) = 1.25 V
 *      GPIO HIGH (3.3 V) 에서 LED 에 걸리는 전압 = 3.3 - 1.25 = 2.05 V
 *      I = V/R = 2.05 / 150 = 약 13.7 mA
 *      AQY212EH 는 IF = 5 ~ 30 mA 범위에서 정상 동작 → 안전 영역.
 *      (더 큰 저항을 쓰면 LED 가 약하게 점등되어 릴레이 스위칭 실패 가능)
 *
 *    [AQY212EH 선택 이유]
 *      - 절연 전압 5000 Vrms → 도어락 전원과 MCU 전원 완전 격리
 *      - DIP 4핀 패키지 → 브레드보드/PCB 모두 편리
 *      - MOSFET 출력 → 접점 마모 없음, 수명 무제한에 가까움
 *      - 낮은 온 저항 → 도어락 신호 전압 강하 거의 없음
 *
 *  [쿨다운 타이머 흐름]
 *
 *      door_ctrl_open() 호출
 *           │
 *           ├─ s_locked == false 이면 계속 진행
 *           ↓
 *      릴레이 1초 ON → OFF (One-Shot 펄스)
 *           │
 *           ↓
 *      s_locked = true, s_retry_counter = 0
 *           │
 *           │   (매초 Ticker 가 door_ctrl_tick() 호출)
 *           ↓
 *      s_retry_counter++
 *           │
 *           ├─ 카운터 == 1 → EVT_DOOR_LOCKED (LED 청록)
 *           │
 *           └─ 카운터 ≥ s_retry_timeout
 *                  ↓
 *              s_locked = false (쿨다운 해제)
 *              EVT_DOOR_LOCK_RELEASED (LED 녹색 대기)
 *
 *  [Blocking delay 를 그대로 사용하는 이유]
 *
 *    door_ctrl_open_force() 안의 delay(DOOR_PULSE_MS) 는 1초 동안
 *    메인 루프를 블로킹합니다. 비동기/타이머 기반으로 바꿀 수 있지만
 *    현재 설계에서는 blocking 이 더 합리적입니다:
 *
 *      1) BLE 스캔은 Core 0 의 NimBLE Task 에서 돌아감 → 영향 없음
 *      2) 도어 오픈은 하루에 많아야 수십 회 발생하는 드문 이벤트
 *      3) 1초 blocking 은 WDT 30초 타임아웃 대비 충분히 짧음
 *      4) 비동기 구현은 상태 머신 복잡도가 증가하고 버그 여지 커짐
 *
 *    즉 "간단함" 이 이 경우 최고의 설계. 실시간 제어가 아니라 가끔
 *    발생하는 물리 신호 생성이 임무이기 때문.
 * ════════════════════════════════════════════════════════════════
 */
#include "door_ctrl.h"
#include "sys_state.h"       // FSM 이벤트 발행 (EVT_DOOR_OPEN 등)
#include "ble_scanner.h"     // (미래 확장 예비)


// ═══════════════════════════════════════════════════════════
//  모듈 내부 상태
// ═══════════════════════════════════════════════════════════
//
// 세 변수 모두 싱글 스레드 (메인 loop) 에서만 접근하므로 동기화 불필요.
// Ticker 콜백은 타이머 Task 컨텍스트지만 단순 읽기/쓰기이고, 쿨다운
// 카운트 정도의 정밀도는 경쟁이 발생해도 무해한 수준.

static uint8_t  s_retry_timeout  = DOOR_RETRY_TIMEOUT;  // 쿨다운 길이 (초)
static uint8_t  s_retry_counter  = 0;                   // 쿨다운 경과 (초)
static bool     s_locked         = false;               // 쿨다운 중 플래그


// ═══════════════════════════════════════════════════════════
//  초기화
// ═══════════════════════════════════════════════════════════

// GPIO 를 OUTPUT 으로 설정하고 안전한 기본값 (LOW = 릴레이 OFF) 로.
//
// [왜 LOW 에서 시작하는가]
//   부팅 직후 릴레이가 ON 상태라면 의도하지 않은 도어 오픈이 발생할 수
//   있습니다. pinMode 전에 이미 GPIO 는 floating → 외부 풀다운이 없다면
//   알 수 없는 상태. 즉시 LOW 로 구동하여 확실히 끕니다.
void door_ctrl_init() {
    // 릴레이 제어 핀
    pinMode(DOOR_SW_PIN, OUTPUT);
    digitalWrite(DOOR_SW_PIN, LOW);        // LOW = 릴레이 OFF

    // 근접 상태 출력 핀 (외부 LED/부저 연결용, 선택적 사용)
    pinMode(PRESENCE_DET_PIN, OUTPUT);
    digitalWrite(PRESENCE_DET_PIN, LOW);

    DBGE("[DOOR] init OK. pulse=%dms retry_timeout=%ds\n",
         DOOR_PULSE_MS, s_retry_timeout);
}


// ═══════════════════════════════════════════════════════════
//  오픈 API
// ═══════════════════════════════════════════════════════════

// 일반 오픈 요청 — 쿨다운 체크 후 진행.
//
// BLE 근접 감지 루틴이 "이 iPhone 이 충분히 가깝다" 고 판단한 순간
// 호출되는 메인 경로. 쿨다운 중이라면 아무 일도 일어나지 않고 false
// 반환 (로그에 이유만 남김).
bool door_ctrl_open() {
    if (s_locked) {
        DBG("[DOOR] Locked (retry timeout %ds remaining)\n",
            s_retry_timeout - s_retry_counter);
        return false;
    }
    door_ctrl_open_force();
    return true;
}

// 강제 오픈 — 쿨다운 무시.
//
// 호출 경로:
//   - CLI `unlock` 명령
//   - 웹 UI 의 🔓 수동 오픈 버튼
//   - 설치 후 릴레이 배선 테스트
//
// 릴레이를 DOOR_PULSE_MS (기본 1초) 동안 ON 한 뒤 OFF, 그 후 쿨다운 시작.
// 이 함수가 리턴한 시점에는 이미 문이 열린 뒤이고 쿨다운이 걸려 있습니다.
void door_ctrl_open_force() {
    DBGE("[DOOR] OPEN! pulse=%dms\n", DOOR_PULSE_MS);

    // FSM 에 "도어 오픈 발생" 이벤트 통보.
    // led_ctrl 이 이를 받아 파랑 1초 표시로 사용자에게 피드백.
    sys_event(EVT_DOOR_OPEN);

    // ── 실제 릴레이 제어 (One-shot 펄스) ────────────────
    digitalWrite(DOOR_SW_PIN, HIGH);   // 릴레이 ON  → 도어락이 오픈 신호 감지
    delay(DOOR_PULSE_MS);              // 1초 blocking (설계 근거는 파일 헤더 참조)
    digitalWrite(DOOR_SW_PIN, LOW);    // 릴레이 OFF → 신호 종료

    // ── 쿨다운 시작 ───────────────────────────────────
    s_locked        = true;
    s_retry_counter = 0;
    // 이후 door_ctrl_tick() 가 매초 카운트하다가 timeout 도달 시 해제.
}


// ═══════════════════════════════════════════════════════════
//  1초 Ticker 콜백 (쿨다운 카운트다운)
// ═══════════════════════════════════════════════════════════
//
// 이 함수는 sys_state 의 Ticker 에서 1초마다 호출됩니다.
// 쿨다운 상태가 아니면 즉시 리턴 → 오버헤드 거의 0.
void door_ctrl_tick() {
    if (!s_locked) return;   // 평상시 early-return

    s_retry_counter++;

    // 펄스 직후 (카운터 1초) 에 FSM 상태 전이 알림.
    // led_ctrl 이 받아 파랑 → 청록 색으로 쿨다운 중임을 표시.
    if (s_retry_counter == 1) {
        sys_event(EVT_DOOR_LOCKED);
    }

    // 쿨다운 완료 — 락 해제 후 다음 오픈 요청을 받을 준비.
    if (s_retry_counter >= s_retry_timeout) {
        s_locked        = false;
        s_retry_counter = 0;
        DBG("[DOOR] Lock released.\n");
        sys_event(EVT_DOOR_LOCK_RELEASED);   // LED: 청록 → 녹색 대기
    }
}


// ═══════════════════════════════════════════════════════════
//  상태 조회 / 설정
// ═══════════════════════════════════════════════════════════

bool door_ctrl_is_locked() { return s_locked; }

// 쿨다운 시간 런타임 변경.
//
// [경계값 보정]
//   0초를 설정하면 오픈 즉시 락 해제 → 반복 오픈 가능 → 설계 의도 위반.
//   그래서 1초 미만은 1초로 강제 보정.
//   상한은 NVS 슬롯 크기 (uint8_t, 255초) 자체가 정해줌.
//
// [NVS 저장은 별도]
//   이 함수는 메모리 상의 값만 바꿉니다. 영속화하려면 호출자가
//   device_registry::save_door_timeout (또는 해당 유사 API) 를
//   함께 호출해야 합니다.
void door_ctrl_set_timeout(uint8_t sec) {
    if (sec < 1) sec = 1;
    s_retry_timeout = sec;
    DBGE("[DOOR] retry_timeout set to %ds\n", sec);
}

uint8_t door_ctrl_get_timeout() { return s_retry_timeout; }
