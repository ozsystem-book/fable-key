#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  log_queue.h — FreeRTOS Queue 기반 비동기 로그 시스템
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 모듈의 존재 이유]
 *
 *    Serial.print() 를 호출자 컨텍스트에서 직접 부르면 다음 문제가 생깁니다:
 *
 *      - UART 하드웨어는 115200 baud 기준 80 bytes 전송에 약 7 ms 소요
 *      - 이 7 ms 동안 호출한 스레드가 완전히 블로킹됨
 *      - BLE 콜백 안에서 이런 블로킹이 발생하면 NimBLE 이벤트 루프가
 *        지연되어 광고 패킷을 놓치거나 WDT 가 발동할 수 있음
 *      - ISR 컨텍스트에서 호출하면 시스템 전체가 불안정해짐
 *
 *    해결책 : Producer-Consumer 패턴
 *
 *        [여러 Producer]               [공유 Queue]         [단일 Consumer]
 *        BLE 콜백, ISR, loop,
 *        CLI 핸들러, WebServer       FreeRTOS Queue          log_task
 *        → fable_log(...)       →   (64 슬롯, 고정 크기)  →  (Core 1 전용)
 *                                                              └─ Serial.print
 *                                                              └─ log_sse_push
 *
 *    Producer 측은 memcpy 한 번만 하고 즉시 리턴 (수 μs).
 *    실제 UART 송신의 느림은 전용 Consumer 가 떠안아 Core 1 에서 천천히 처리.
 *
 *  [웹 UI 와의 연동]
 *
 *    Consumer Task 가 Serial 로 출력한 뒤, 같은 메시지를 log_sse 모듈의
 *    링 버퍼에도 push 합니다. 그 결과 Captive Portal 의 로그 탭에서
 *    실시간으로 동일한 로그를 볼 수 있습니다. 기존 설계를 한 줄 추가로
 *    확장한 깔끔한 사례.
 *
 *  [이름 접두어 "fable_"]
 *    ESP-IDF 에 이미 log_printf() 라는 전역 함수가 있어서 이름 충돌이
 *    일어납니다. 프로젝트 고유 접두어를 붙여 네임스페이스 분리.
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>


// ── 초기화 ────────────────────────────────────────────────
//
// setup() 에서 Serial.begin() 직후에 호출합니다.
// Queue 와 전용 Task 를 생성하여 비동기 모드로 전환.
//
// 이 함수가 호출되기 전에 fable_log() 를 쓰면 Serial 로 직접 출력되는
// 폴백 경로로 동작합니다. 부팅 극초반 로그 (배너 등) 가 정상적으로
// 보이도록 하는 안전장치.
void log_init();


// ── Producer API — 일반 컨텍스트용 ───────────────────────
//
// Task, loop, BLE 콜백, WebServer 핸들러 등 "잠깐 대기해도 OK" 인
// 일반 컨텍스트에서 사용.
//
// 큐가 가득 찬 경우:
//   최대 2 ms 동안 대기 후에도 공간이 안 나면 이 메시지를 드롭.
//   (카운터 log_queue_dropped() 에 반영됨)
//
// 제한:
//   한 줄 최대 160 bytes (초과분은 vsnprintf 가 자름)
//   printf 스타일 포맷 지원
void fable_log(const char* fmt, ...);


// ── Producer API — ISR 전용 ──────────────────────────────
//
// 인터럽트 서비스 루틴 (ISR) 안에서 호출할 수 있는 버전.
// IRAM_ATTR 가 붙은 Ticker 콜백, 하드웨어 인터럽트 핸들러 등에서 사용.
//
// ISR 은 절대 블로킹되면 안 되므로 대기 시간 = 0.
// 큐가 가득 차면 즉시 드롭. xQueueSendFromISR() (ISR 안전 API) 사용.
void fable_log_isr(const char* fmt, ...);


// ── 모니터링 ──────────────────────────────────────────────
//
// CLI `status` 명령 등에서 로그 시스템 건강 상태를 점검하는 용도.
uint32_t log_queue_waiting();   // 현재 큐에 대기 중인 메시지 수
uint32_t log_queue_dropped();   // 부팅 이후 누적 드롭 카운트
