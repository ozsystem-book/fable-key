/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  sys_state.cpp — 이벤트 기반 시스템 FSM 구현
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [왜 FSM 패턴인가]
 *    시스템에 여러 상태와 복잡한 전환 규칙이 있을 때, if-else 분기로
 *    처리하면 코드가 순식간에 스파게티가 됩니다. FSM 패턴은 "현재
 *    상태" 와 "들어온 이벤트" 의 조합을 테이블처럼 정리해 유지보수를
 *    쉽게 합니다. 상태가 많을수록 이 패턴의 가치가 커집니다.
 *
 *  [캡슐화 전략]
 *    - 외부 : sys_event() 로 이벤트만 전달
 *    - 내부 : transition() 에서만 실제 상태 전환 + LED 명령 발행
 *    → 외부 호출자는 "뭐가 일어났는지" 알리기만 하고, "어떻게 반응할지"
 *      는 FSM 혼자 결정. 책임이 명확히 분리됩니다.
 *
 *  [색상 문자열 캐싱]
 *    RGB_BRIGHTNESS 는 런타임에 변하지 않으므로, 초기화 시 한 번
 *    snprintf 로 완성된 LED 명령 문자열 (예: "0,15,0,0,on") 을 만들어
 *    두고 이후 재사용합니다. 매 전이마다 포매팅하는 비용을 절약.
 * ════════════════════════════════════════════════════════════════
 */
#include "sys_state.h"
#include "do_led.h"
#include "ble_scanner.h"


// ═══════════════════════════════════════════════════════════
//  모듈 내부 상태
// ═══════════════════════════════════════════════════════════
static SysState s_state = SYS_IDLE;   // 현재 시스템 상태

// 색상 "R,G,B" 문자열 캐시 (RGB_BRIGHTNESS 반영)
#define BRT RGB_BRIGHTNESS
static char s_green[12], s_blue[12], s_red[12], s_cyan[12];


// ═══════════════════════════════════════════════════════════
//  LED 명령 헬퍼
// ═══════════════════════════════════════════════════════════

// "R,G,B,duration,mode[,period]" 문자열을 조립하여 do_led_post 호출
// period == 0 이면 "on" 모드로 간주 (period 생략)
static void post(const char* rgb, uint32_t dur,
                 const char* mode, uint32_t period) {
    char buf[64];
    if (period > 0)
        snprintf(buf, sizeof(buf), "%s,%lu,%s,%lu",
                 rgb, dur, mode, period);
    else
        snprintf(buf, sizeof(buf), "%s,%lu,%s",
                 rgb, dur, mode);
    do_led_post(buf);
}


// ═══════════════════════════════════════════════════════════
//  상태 전환 (내부 전용, 외부 호출 금지)
// ═══════════════════════════════════════════════════════════

// 새 상태로 전환 + 해당 상태의 LED 패턴 적용
// 같은 상태로의 전환은 무시 (LED 재실행 방지).
static void _transition(SysState next) {
    if (s_state == next) return;

    DBGE("[SYS] %d → %d\n", (int)s_state, (int)next);
    s_state = next;

    // ── 각 상태별 LED 패턴 ──────────────────────────────
    switch (next) {
        case SYS_IDLE:
            // 녹색 1초 주기 점멸 (살아있음 표시)
            post(s_green, 0,    "blink", 1000);
            break;

        case SYS_NEAR:
            // 녹색 상시 점등 (등록 기기 근접)
            post(s_green, 0,    "on",    0);
            break;

        case SYS_DOOR_OPEN:
            // 파랑 1초 (도어 오픈 시 시각 알림)
            post(s_blue,  1000, "on",    0);
            break;

        case SYS_DOOR_LOCKED:
            // 청록 상시 (쿨다운 중 - 재동작 불가)
            post(s_cyan,  0,    "on",    0);
            break;

        case SYS_PAIRING:
            // 페어링 모드 진입 시 기존 Near 상태 초기화
            // (페어링 중 도어 오픈 막기 위해)
            scanner_clear_near();
            post(s_blue,  0,    "blink", 300);   // 파랑 빠른 점멸
            break;

        case SYS_PAIRING_OK:
            // 녹색 3회 점멸 (1.8초간) - 성공 알림 후 재부팅 대기
            post(s_green, 1800, "blink", 300);
            break;

        case SYS_FACTORY_RESET:
            // 빨강 점멸 3초 - 초기화 경고 후 재부팅
            post(s_red,   3000, "blink", 300);
            break;

        case SYS_ERROR:
            // 빨강 상시 (치명적 에러 - 리셋 필요)
            post(s_red,   0,    "on",    0);
            break;
    }
}


// ═══════════════════════════════════════════════════════════
//  초기화
// ═══════════════════════════════════════════════════════════
void sys_init() {
    // 색상 문자열 캐시 생성
    snprintf(s_green, sizeof(s_green), "0,%d,0",  BRT);
    snprintf(s_blue,  sizeof(s_blue),  "0,0,%d",  BRT);
    snprintf(s_red,   sizeof(s_red),   "%d,0,0",  BRT);
    snprintf(s_cyan,  sizeof(s_cyan),  "0,%d,%d", BRT, BRT);

    s_state = SYS_IDLE;
    post(s_green, 0, "blink", 1000);   // 부팅 직후 IDLE 표시
}


// ═══════════════════════════════════════════════════════════
//  이벤트 처리 (FSM 전환 테이블)
// ═══════════════════════════════════════════════════════════

// 현재 상태에 따라 이벤트를 해석.
// 모든 이벤트를 모든 상태에서 처리할 필요는 없음
// (현재 상태에서 의미 없는 이벤트는 무시).
void sys_event(SysEvent evt) {
    switch (s_state) {

        // ── IDLE: 기본 대기 상태 ─────────────────────────
        case SYS_IDLE:
            if (evt == EVT_SCAN_NEAR)     _transition(SYS_NEAR);
            if (evt == EVT_DOOR_OPEN)     _transition(SYS_DOOR_OPEN);
            if (evt == EVT_PAIRING_START) _transition(SYS_PAIRING);
            if (evt == EVT_FACTORY_RESET) _transition(SYS_FACTORY_RESET);
            break;

        // ── NEAR: 등록 기기 근접 ─────────────────────────
        case SYS_NEAR:
            if (evt == EVT_SCAN_FAR ||
                evt == EVT_SCAN_ABSENT)   _transition(SYS_IDLE);
            if (evt == EVT_DOOR_OPEN)     _transition(SYS_DOOR_OPEN);
            if (evt == EVT_PAIRING_START) _transition(SYS_PAIRING);
            if (evt == EVT_FACTORY_RESET) _transition(SYS_FACTORY_RESET);
            break;

        // ── DOOR_OPEN: 릴레이 ON 중 ──────────────────────
        case SYS_DOOR_OPEN:
            // 릴레이 OFF 후 LOCKED로 전환 (도어 컨트롤러가 이벤트 발생)
            if (evt == EVT_DOOR_LOCKED)
                _transition(SYS_DOOR_LOCKED);
            // 드물지만 쿨다운 바로 해제되는 경우
            if (evt == EVT_DOOR_LOCK_RELEASED)
                _transition(scanner_any_near() ? SYS_NEAR : SYS_IDLE);
            // 나머지 이벤트 무시 (1초 오픈 동안은 간섭 차단)
            break;

        // ── DOOR_LOCKED: 쿨다운 중 (재동작 억제) ─────────
        case SYS_DOOR_LOCKED:
            if (evt == EVT_DOOR_LOCK_RELEASED) {
                // 쿨다운 해제 → 근접 기기 있으면 NEAR, 없으면 IDLE
                _transition(scanner_any_near() ? SYS_NEAR : SYS_IDLE);
            }
            if (evt == EVT_DOOR_OPEN)     _transition(SYS_DOOR_OPEN);
            if (evt == EVT_FACTORY_RESET) _transition(SYS_FACTORY_RESET);
            break;

        // ── PAIRING: 60초 제한 페어링 모드 ──────────────
        case SYS_PAIRING:
            if (evt == EVT_PAIRING_OK)    _transition(SYS_PAIRING_OK);
            if (evt == EVT_FACTORY_RESET) _transition(SYS_FACTORY_RESET);
            // 다른 이벤트(NEAR, DOOR 등) 무시 - 페어링 전용 모드
            break;

        // ── PAIRING_OK: 재부팅 대기 ─────────────────────
        case SYS_PAIRING_OK:
            // 이 상태는 짧게 존재 (LED 3회 점멸 후 재부팅)
            // 이벤트 전부 무시
            break;

        // ── FACTORY_RESET: 재부팅 대기 ──────────────────
        case SYS_FACTORY_RESET:
            // 이벤트 전부 무시 (곧 재부팅됨)
            break;

        // ── ERROR: 치명적 에러 ──────────────────────────
        case SYS_ERROR:
            if (evt == EVT_FACTORY_RESET) _transition(SYS_FACTORY_RESET);
            break;
    }
}


// ═══════════════════════════════════════════════════════════
//  조회
// ═══════════════════════════════════════════════════════════
SysState sys_get_state() { return s_state; }
