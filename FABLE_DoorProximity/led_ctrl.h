#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  led_ctrl.h — WS2812B RGB LED 상태 기반 제어 (비동기, 틱 기반)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 모듈의 위치]
 *    do_led 모듈이 "저수준 드라이버 — 색상/지속시간/점멸 명령을 큐로
 *    처리" 라면, 이 led_ctrl 모듈은 "고수준 상태 머신 — 시스템 상태를
 *    LED 패턴으로 매핑" 하는 역할입니다.
 *
 *    실제 현재 프로젝트에서는 sys_state 가 FSM 이벤트를 받아 직접
 *    do_led_post() 를 호출하는 경로가 주로 쓰이고, led_ctrl 은 독립
 *    상태 머신 구조로 재사용 가능하도록 보존되어 있습니다. 독자의
 *    파생 프로젝트에서 이 모듈을 그대로 가져가 쓸 수 있습니다.
 *
 *  [설계 특징]
 *    1. delay() 를 절대 사용하지 않음 — 모든 점멸은 1초 Ticker 가 주도.
 *    2. R / G / B 채널 독립 상태 — "Green 상시 + Blue 점멸" 같은 복합
 *       패턴도 자연스럽게 구현.
 *    3. 최소 표시 시간 1초 보장 — 너무 짧은 깜빡임으로 사용자가 놓치는
 *       일이 없도록.
 *
 *  [LED 색상 언어 (사용자 관점)]
 *    Green  : 시스템 정상 / 근접 감지 (살아있다는 가장 기본의 신호)
 *    Blue   : 도어 오픈 / 페어링 모드 (동작 중인 순간)
 *    Cyan   : 쿨다운 중 (Green + Blue 가 동시 켜진 결과)
 *    Red    : 에러 / 공장 초기화 경고 (주의 환기)
 *
 *    색상-의미 매핑은 인터페이스 디자인의 중요한 계약입니다. 한 번
 *    정하면 함부로 바꾸지 않아야 사용자의 학습 비용이 버려지지 않습니다.
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include "config.h"


// ── LED 상태 열거형 (시스템 상태 ↔ LED 패턴 매핑) ───────
//
// 각 상태는 led_set_state() 에서 "채널별 steady / blink / infinite"
// 조합으로 구체화됩니다.
typedef enum {
    LED_SCAN_IDLE,       // Green 1초 점멸   — 스캔 중, 미감지
    LED_NEAR_DETECTED,   // Green 상시 ON    — 등록된 iPhone 근접
    LED_DOOR_OPEN,       // Blue 3회 점멸    — 도어 오픈 알림 (최소 3초)
    LED_DOOR_LOCKED,     // Cyan 상시 ON     — 재동작 억제 (쿨다운) 중
    LED_PAIRING,         // Blue 무한 점멸   — 페어링 모드 활성
    LED_PAIRING_OK,      // Green 3회 점멸   — 페어링 완료, 재부팅 대기
    LED_FACTORY_RESET,   // Red 5회 점멸     — 공장 초기화 경고
    LED_ERROR,           // Red 상시 ON      — 치명적 에러
} LedState;


// ── 공개 API ─────────────────────────────────────────────

// 초기화. setup() 에서 한 번 호출. 모든 채널 OFF 로 세팅.
void led_init();

// 상태 변경. 전환 시 이전 패턴은 즉시 교체됩니다 (페이드 없음).
void led_set_state(LedState state);

// 1초 Ticker 에서 호출. 각 채널의 점멸/토글을 진행시킴.
// 이 함수를 1초보다 자주 또는 드물게 호출하면 점멸 주기가 바뀝니다.
void led_tick();

// 동기(blocking) N회 점멸. delay() 사용.
// 짧고 확실한 1회성 알림 (예: 부팅 완료 축하 표시) 에만 쓰세요.
// 호출 후에는 이전 비동기 상태로 자동 복원됩니다.
void led_blink_n(uint8_t n, uint32_t color_rgb);
