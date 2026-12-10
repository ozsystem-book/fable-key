#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  serial_cli.h — USB Serial 기반 Command Line Interface
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 모듈의 역할]
 *    USB 케이블로 PC 와 연결된 상태에서 시리얼 터미널을 통해 기기를
 *    조작할 수 있게 합니다. 등록 기기 목록 조회, 수동 도어 오픈,
 *    페어링 모드 진입, Factory Reset, WiFi AP 설정 관리 등.
 *
 *  [왜 USB Serial 만 쓰는가 — BLE NUS 를 뺀 이유]
 *    초기 버전 (v1.x) 은 BLE NUS (Nordic UART Service) 로 스마트폰
 *    앱에서 명령을 보내는 방식도 지원했습니다. 하지만:
 *      - 현관에 설치된 기기는 PC 연결이 유지되지 않음
 *      - 평상시 광고 OFF 정책으로 NUS 가 접근 불가
 *      - 설정/유지보수는 설치자/개발자가 PC 들고 방문할 때만
 *    → USB 전용으로 단순화. 물리 접근이 필요한 인터페이스이므로
 *      별도 패스워드도 두지 않습니다 (물리 보안에 의존).
 *
 *  [명령 목록]
 *    기기 관리   : list, irk, del, rename, rssi
 *    시스템 상태 : status, timeout, ver, loglevel
 *    동작 제어   : unlock, pair, factory, reboot
 *    WiFi 설정   : wifi
 *    도움말      : help
 *
 *  [약어 매핑]
 *    ll = loglevel     ls = list
 *    rb = reboot       ul = unlock       pr = pair
 *
 *  [웹 UI 와 명령 로직 공유]
 *    Captive Portal 의 CLI 탭에서 입력된 명령은 serial_cli_exec_from_web()
 *    으로 진입하여 기존 dispatcher 를 그대로 재사용합니다. 즉 USB CLI 와
 *    웹 CLI 는 100% 같은 명령셋을 공유하므로 유지보수가 한 곳에서 끝납니다
 *    — "한 번 구현, 두 인터페이스" 설계의 모범 사례.
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>


// ── 공개 API ─────────────────────────────────────────────

// 초기화 (setup 에서 1회 호출).
// Serial 이 이미 열려있다는 전제 하에 입력 버퍼만 준비.
void serial_cli_init();

// loop() 에서 주기적으로 호출 (Serial 입력 polling).
// 한 글자씩 읽어 버퍼링하다가 엔터 만나면 명령 실행.
void serial_cli_task();


// ═══════════════════════════════════════════════════════════
//  [Phase 2] 웹 CLI 반향 진입점
// ═══════════════════════════════════════════════════════════
//
// Captive Portal 의 CLI 탭에서 입력된 명령을 처리하는 공개 API.
// 내부 dispatcher 를 재사용하되, 응답 출력을 fable_log() 로 리디렉션
// 하여 SSE 로그 스트림에 자연스럽게 섞여 나오도록 합니다.
//
// [동작 순서]
//   1. 출력 함수 포인터를 "web mode" 로 전환
//   2. 기존 dispatch 로직 그대로 실행
//   3. 명령 종료 시 출력 함수 포인터 원복
//
// [Thread Safety]
//   호출 컨텍스트 : wifi_portal 의 HTTP 핸들러 (Core 1 loop Task)
//   기존 serial_cli_task() 도 같은 Core 1 에서 동작 → 동시 실행 없음.
//
// [반환]
//   없음. 응답은 로그 스트림을 통해 비동기로 전달되며, 웹 UI 의 로그
//   탭에서 실시간으로 확인 가능.
void serial_cli_exec_from_web(const char* line);
