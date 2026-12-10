/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  led_ctrl.cpp — WS2812B RGB LED 상태 기반 제어 구현
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [핵심 아이디어 — "틱 기반 점멸"]
 *
 *    일반적인 LED 점멸 코드는 이렇게 씁니다:
 *        digitalWrite(LED, HIGH); delay(500);
 *        digitalWrite(LED, LOW);  delay(500);
 *    → 이 방식은 delay() 가 CPU 를 잡아먹어 다른 일을 못 합니다.
 *       BLE 스캔/Serial 응답 등 실시간 처리와 공존할 수 없습니다.
 *
 *    이 모듈은 외부 Ticker 가 1초마다 led_tick() 을 호출할 때마다
 *    내부 카운터를 한 번씩 전진시켜 "점멸" 을 구현합니다:
 *        tick 1 : LED ON
 *        tick 2 : LED OFF
 *        tick 3 : LED ON
 *        ...
 *    → 이 사이 CPU 는 자유롭게 다른 일을 합니다.
 *    → 점멸 주기 정밀도는 Ticker 의 정밀도 (1초) 로 제한되지만,
 *       UI 용도에는 충분합니다.
 *
 *  [R/G/B 채널 독립 제어]
 *
 *    WS2812B 는 내부적으로 R, G, B 3개 채널이 독립 LED 입니다.
 *    우리도 그에 맞춰 각 채널에 자기 상태 (on/off, 점멸 횟수 등) 를
 *    부여합니다. 그래서 다음 같은 복합 패턴도 자연스럽게 구현됩니다:
 *
 *        LED_DOOR_OPEN 상태
 *        ├─ Green 채널 : 상시 ON    (근접 감지 표시 유지)
 *        └─ Blue 채널  : 3회 점멸   (오픈 이벤트 알림)
 *        → 시각적으로 "녹색 바탕에 청색 깜빡임" = "근처에 있고,
 *          방금 문이 열렸다" 는 이중 메시지
 *
 *    만약 채널별 독립 상태가 아니라 "단일 현재 상태" 만 가졌다면
 *    이런 복합 표현은 불가능했습니다.
 * ════════════════════════════════════════════════════════════════
 */
#include "led_ctrl.h"


// ═══════════════════════════════════════════════════════════
//  채널별 상태 구조체 (R, G, B 각각 1개씩)
// ═══════════════════════════════════════════════════════════
//
// 세 플래그 (steady/infinite/blink_rem>0) 중 하나라도 true 이면
// 이 채널은 "활동 중" 으로 간주됩니다. 활동 중인 채널이 전혀 없으면
// LED 는 OFF 로 수렴합니다.
struct LedCh {
    bool    on;         // 현재 물리적으로 켜진 상태인가 (직접 하드웨어 반영)
    uint8_t blink_rem;  // 유한 점멸 시 남은 횟수 (0 이면 점멸 없음)
    bool    infinite;   // true 면 무한 점멸 (매 틱 토글)
    bool    steady;     // true 면 상시 ON 고정
};


// 전역 상태 — 단일 스레드 접근 전제 (메인 루프 + Ticker 둘 다 동기적 호출).
static LedCh    s_ch[3];                    // [0]=R [1]=G [2]=B
static LedState s_state = LED_SCAN_IDLE;    // 현재 LED 상태 (진단 용)
static uint8_t  s_tick  = 0;                // 누적 틱 (디버그)


// ═══════════════════════════════════════════════════════════
//  하드웨어 출력 헬퍼
// ═══════════════════════════════════════════════════════════

// 현재 채널 상태를 WS2812B 에 반영.
// Arduino-ESP32 의 `neopixelWrite()` 는 빠르고 blocking 도 짧아 loop 나
// Ticker 에서 직접 호출해도 무방합니다.
static inline void ws_apply() {
    uint8_t r = s_ch[0].on ? RGB_BRIGHTNESS : 0;
    uint8_t g = s_ch[1].on ? RGB_BRIGHTNESS : 0;
    uint8_t b = s_ch[2].on ? RGB_BRIGHTNESS : 0;
    neopixelWrite(RGB_LED_PIN, r, g, b);
}

// 모든 채널 OFF.
static inline void ws_off() {
    neopixelWrite(RGB_LED_PIN, 0, 0, 0);
}

// 한 채널의 상태를 구성. blink_n > 0 이거나 infinite 이면 점멸 모드,
// steady 이면 상시 ON, 그 외는 OFF.
static void ch_set(uint8_t idx, bool steady, uint8_t blink_n, bool infinite) {
    s_ch[idx].on        = steady || (blink_n > 0) || infinite;
    s_ch[idx].steady    = steady;
    s_ch[idx].blink_rem = blink_n;
    s_ch[idx].infinite  = infinite;
}

// 채널을 완전히 꺼진 상태로 초기화.
static void ch_clear(uint8_t idx) {
    s_ch[idx].on        = false;
    s_ch[idx].steady    = false;
    s_ch[idx].blink_rem = 0;
    s_ch[idx].infinite  = false;
}


// ═══════════════════════════════════════════════════════════
//  초기화
// ═══════════════════════════════════════════════════════════
void led_init() {
    memset(s_ch, 0, sizeof(s_ch));
    ws_off();
    DBG("[LED] init OK. pin=%d brightness=%d\n",
        RGB_LED_PIN, RGB_BRIGHTNESS);
}


// ═══════════════════════════════════════════════════════════
//  상태 설정 (LED 패턴 변경)
// ═══════════════════════════════════════════════════════════
//
// 각 상태별로 R / G / B 채널을 어떻게 구성할지 선언적으로 정의.
// 먼저 모든 채널을 0 으로 리셋 후 필요한 것만 설정하여 이전 상태의
// 잔재가 남지 않도록 보장합니다.
void led_set_state(LedState state) {
    s_state = state;
    s_tick  = 0;
    memset(s_ch, 0, sizeof(s_ch));   // 이전 상태 완전 초기화

    switch (state) {
        case LED_SCAN_IDLE:
            // Green 무한 점멸 — "시스템 살아있음" 의 기본 신호
            ch_set(1, false, 0, true);
            s_ch[1].on = false;      // 첫 틱은 OFF 로 시작 (대비 명확)
            break;

        case LED_NEAR_DETECTED:
            // Green 상시 ON — 등록 iPhone 감지 중
            ch_set(1, true, 0, false);
            break;

        case LED_DOOR_OPEN:
            // Green 상시 + Blue 3회 점멸 — 근접 유지 + 오픈 이벤트
            ch_set(1, true,  0, false);  // Green 상시
            ch_set(2, false, 3, false);  // Blue 3회
            s_ch[2].on = true;           // 첫 틱은 ON 으로 시작
            break;

        case LED_DOOR_LOCKED:
            // Green + Blue 둘 다 상시 ON → 가산 혼색 = Cyan (청록)
            ch_set(1, true, 0, false);
            ch_set(2, true, 0, false);
            break;

        case LED_PAIRING:
            // Blue 무한 점멸 — 페어링 모드 진행 중
            ch_set(2, false, 0, true);
            s_ch[2].on = true;
            break;

        case LED_PAIRING_OK:
            // Green 3회 점멸 — 페어링 성공, 재부팅 대기
            ch_set(1, false, 3, false);
            s_ch[1].on = true;
            break;

        case LED_FACTORY_RESET:
            // Red 5회 점멸 — 파괴적 동작 직전 경고
            ch_set(0, false, 5, false);
            s_ch[0].on = true;
            break;

        case LED_ERROR:
            // Red 상시 ON — 치명적 문제, 수리 필요
            ch_set(0, true, 0, false);
            break;
    }
    ws_apply();   // 즉시 첫 반영 → 사용자가 1초 대기 없이 변화 인지
}


// ═══════════════════════════════════════════════════════════
//  1초 Ticker 콜백
// ═══════════════════════════════════════════════════════════
//
// sys_state 의 Ticker 가 1초마다 호출.
// 각 채널의 상태에 따라 ON/OFF 토글 또는 점멸 카운트를 진행.
//
// [호출 주기를 바꾸면]
//   Ticker 주기가 500 ms 가 되면 점멸이 두 배 빨라지고, 2초가 되면
//   두 배 느려집니다. 즉 "점멸 시계" 의 속도는 외부 Ticker 가 결정.
void led_tick() {
    s_tick++;

    for (uint8_t i = 0; i < 3; i++) {
        LedCh& c = s_ch[i];

        // ── 상시 ON : 변경 없음 (항상 ON 유지) ───────────
        if (c.steady) {
            c.on = true;
            continue;
        }

        // ── 무한 점멸 : 매 틱마다 토글 ──────────────────
        if (c.infinite) {
            c.on = !c.on;
            continue;
        }

        // ── 유한 점멸 : 횟수 감소하면서 토글 ────────────
        if (c.blink_rem > 0) {
            if (c.on) {
                // 반 사이클 완료 → OFF 로
                c.on = false;
            } else {
                // OFF 였으면 다음 점멸 시작 (ON 으로)
                c.blink_rem--;
                if (c.blink_rem > 0) c.on = true;
                // blink_rem 이 0 이 된 뒤에는 OFF 유지 → 점멸 종료
            }
        }
    }

    ws_apply();   // 이번 틱의 결과를 하드웨어에 반영

    // ── 유한 점멸 완료 시 자동 꺼짐 ─────────────────────
    //
    // DOOR_OPEN, PAIRING_OK, FACTORY_RESET 같은 일회성 알림 상태는
    // 점멸이 끝나면 LED 를 꺼두는 것이 자연스럽습니다. 다음 상태가
    // led_set_state() 로 들어올 때까지 OFF 로 대기.
    bool all_done = true;
    for (uint8_t i = 0; i < 3; i++) {
        if (s_ch[i].blink_rem > 0 || s_ch[i].infinite || s_ch[i].steady)
            all_done = false;
    }
    if (all_done && (s_state == LED_DOOR_OPEN ||
                     s_state == LED_PAIRING_OK ||
                     s_state == LED_FACTORY_RESET)) {
        ws_off();
    }
}


// ═══════════════════════════════════════════════════════════
//  동기 점멸 (특수 용도)
// ═══════════════════════════════════════════════════════════

// delay() 를 쓰는 blocking 버전.
//
// [용도]
//   - 부팅 직후 "살아났다" 축하 표시 (아직 Ticker 가 시작되지 않은 시점)
//   - 테스트용 LED 동작 확인
//
// [주의]
//   n × 600 ms 동안 blocking 합니다. 시스템이 다른 일을 못 하므로
//   운영 중인 동작에서는 쓰지 마세요.
//   함수 종료 후에는 이전 비동기 상태로 자동 복원됩니다 (ws_apply 호출).
void led_blink_n(uint8_t n, uint32_t color_rgb) {
    uint8_t r = (color_rgb >> 16) & 0xFF;
    uint8_t g = (color_rgb >>  8) & 0xFF;
    uint8_t b = (color_rgb >>  0) & 0xFF;
    for (uint8_t i = 0; i < n; i++) {
        neopixelWrite(RGB_LED_PIN, r, g, b);
        delay(300);
        ws_off();
        delay(300);
    }
    ws_apply();   // 기존 비동기 상태 복원
}
