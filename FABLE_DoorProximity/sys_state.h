#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  sys_state.h — 이벤트 기반 시스템 상태머신 (FSM)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 모듈의 역할]
 *    시스템 전체의 "현재 상태" 를 한 곳에서 관리하는 유한 상태 머신 (FSM).
 *    BLE 스캔, 도어 제어, 페어링 등 여러 서브시스템이 각자 이벤트를
 *    발생시키면 이 FSM 이 받아서 상태 전환과 시각적 피드백 (LED) 을
 *    일으킵니다.
 *
 *  [FSM 의 개념]
 *    - State (상태)     : 지금 시스템이 있는 위치 (IDLE, NEAR, DOOR_OPEN, ...)
 *    - Event (이벤트)   : 상태 전환을 유발하는 외부 자극 (SCAN_NEAR, DOOR_OPEN, ...)
 *    - Transition (전이): 현재 상태 + 이벤트 조합 → 다음 상태 매핑
 *
 *  [설계 원칙]
 *    - 외부에서는 sys_event() 로 이벤트만 전달. 상태 직접 변경 불가.
 *    - 상태 전환 시 LED 명령은 이 모듈 내부에서 자동 발행 (책임 분리)
 *    - 모든 상태 전환은 로그에 남김 (디버깅 용이)
 *
 *  [상태 다이어그램]
 *
 *    [IDLE]  ←─ SCAN_FAR / SCAN_ABSENT ──┐
 *      │                                   │
 *      │ SCAN_NEAR                         │
 *      ↓                                   │
 *    [NEAR]  ─── DOOR_OPEN ─────┬─────→ [DOOR_OPEN]
 *                                │           │
 *                                │           │ DOOR_LOCKED
 *                                │           ↓
 *                                │      [DOOR_LOCKED]
 *                                │           │
 *                                └───────────┘  DOOR_LOCK_RELEASED
 *
 *    학습키 짧게 누름 ── PAIRING_START ─→ [PAIRING] ── OK ─→ [PAIRING_OK]
 *    학습키 10초 길게 ─ FACTORY_RESET ──→ [FACTORY_RESET]
 *
 *  [웹 UI 와의 연결]
 *    웹 Captive Portal 의 "페어링 시작" 버튼도 EVT_PAIRING_START 를
 *    발생시켜 이 FSM 을 통과합니다. 물리 학습키와 웹 버튼이 동일한
 *    경로를 공유 → 동작 일관성 보장.
 *
 *  [의존성]
 *    - do_led.h      : LED 명령 발행
 *    - ble_scanner.h : 근접 기기 유무 질의 (scanner_any_near 등)
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include "config.h"

// ═══════════════════════════════════════════════════════════
//  시스템 상태
// ═══════════════════════════════════════════════════════════
// 각 상태는 고유한 LED 패턴을 가짐 (sys_state.cpp _transition 참조).
typedef enum {
    SYS_IDLE,           // 스캔 중, 근접 기기 없음              (녹색 점멸)
    SYS_NEAR,           // 등록 기기 근접 감지                  (녹색 상시)
    SYS_DOOR_OPEN,      // 도어 오픈 중 (릴레이 ON)             (파랑 1초)
    SYS_DOOR_LOCKED,    // 재동작 억제 중 (쿨다운)              (청록 상시)
    SYS_PAIRING,        // 페어링 모드 (광고 ON, 60초 제한)     (파랑 빠른 점멸)
    SYS_PAIRING_OK,     // 페어링 완료 (재부팅 대기)            (녹색 3회 점멸)
    SYS_FACTORY_RESET,  // 공장 초기화 (NVS 지우고 재부팅)      (빨강 점멸)
    SYS_ERROR,          // 치명적 에러 (현재 미사용)            (빨강 상시)
} SysState;


// ═══════════════════════════════════════════════════════════
//  이벤트
// ═══════════════════════════════════════════════════════════
// 외부 모듈이 이 이벤트들을 sys_event()로 FSM에 전달.
typedef enum {
    // 스캔 관련
    EVT_SCAN_NEAR,           // 등록 기기 근접 진입
    EVT_SCAN_FAR,            // 멀어짐 (히스테리시스)
    EVT_SCAN_ABSENT,         // 오랫동안 미감지 (BT 꺼짐 추정)

    // 도어 제어
    EVT_DOOR_OPEN,           // 도어 오픈 요청
    EVT_DOOR_LOCKED,         // 릴레이 ON 완료 → 쿨다운 시작
    EVT_DOOR_LOCK_RELEASED,  // 쿨다운 해제

    // 페어링
    EVT_PAIRING_START,       // 페어링 모드 진입 (학습키 짧게)
    EVT_PAIRING_OK,          // 페어링 성공

    // 시스템
    EVT_FACTORY_RESET,       // 공장 초기화 (학습키 길게)
    EVT_ERROR,               // 치명적 에러 발생
} SysEvent;


// ═══════════════════════════════════════════════════════════
//  API
// ═══════════════════════════════════════════════════════════
// setup()에서 한 번 호출 (초기 IDLE 상태 진입)
void     sys_init();

// 외부 모듈이 이벤트를 전달하는 유일한 경로
// 현재 상태 + 이벤트 조합에 따라 상태 전환 발생
void     sys_event(SysEvent evt);

// 현재 상태 조회 (CLI status 등 디버깅용)
SysState sys_get_state();
