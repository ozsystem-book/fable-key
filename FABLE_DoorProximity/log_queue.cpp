/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  log_queue.cpp — FreeRTOS Queue 기반 비동기 로그 구현
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [왜 비동기 로그가 필요한가 — 수치로 보는 이유]
 *
 *    Serial.print() 는 UART 하드웨어와 직접 통신합니다.
 *    115200 baud = 약 14400 bytes/초 전송 속도.
 *    한 줄 평균 80 bytes 로 가정하면 한 줄 출력에 약 7 ms 소요.
 *
 *    BLE 콜백에서 7 ms 블로킹이 발생하면:
 *      - 그 시간 동안 다음 광고 패킷 (5~20 ms 주기) 이 스택 큐에 쌓임
 *      - 큐가 넘치면 패킷 드롭 → IRK 검증 기회 상실
 *      - 최악의 경우 NimBLE 내부 타임아웃으로 스캔 중단
 *
 *    ISR 안이라면 더 심각:
 *      - 다른 인터럽트가 모두 지연됨 (네스팅 제약)
 *      - Watchdog Timer 에 직접적 위협
 *
 *    해결 : 로그를 큐에 "복사만" 하고 즉시 리턴 (수 μs 소요),
 *           실제 UART 전송은 전용 Consumer Task 가 Core 1 에서 담당.
 *
 *  [Core 배분 설계]
 *
 *    ESP32-S3 는 듀얼 코어입니다.
 *      - Core 0 : NimBLE 스택, WiFi 스택 (Espressif 기본 설계)
 *      - Core 1 : Arduino loop (메인 어플리케이션)
 *
 *    로그 Task 를 Core 1 고정하면:
 *      - Core 0 의 BLE/WiFi 와 완전 병렬 처리
 *      - loop 와는 같은 코어지만 우선순위가 낮아 loop 방해 안 함
 *
 *  [메모리 구조]
 *
 *    Queue 슬롯 : 64 개 × 160 bytes = 10240 bytes (약 10 KB) 고정 할당
 *    - 각 슬롯이 독립된 버퍼 → 동기화 오버헤드 없음
 *    - heap 할당/해제 없음 → 단편화 걱정 없음
 *    - 넘치면 드롭 (silent fail) → 시스템 안정성 우선
 *
 *  [웹 UI 와의 연동]
 *
 *    Consumer Task 가 Serial 로 출력한 뒤 같은 메시지를 log_sse 모듈의
 *    링 버퍼에도 push 합니다. 이것으로 웹 로그 뷰어와 Serial 로그가
 *    항상 동기화됩니다. log_sse_push 는 매우 가볍기 때문 (memcpy 한 번) 에
 *    Consumer 측 부담은 거의 0.
 * ════════════════════════════════════════════════════════════════
 */
#include "log_queue.h"
#include "log_sse.h"     // 웹 로그 뷰어 링 버퍼로 브로드캐스트
#include "config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"


// ═══════════════════════════════════════════════════════════
//  큐/Task 튜닝 파라미터
// ═══════════════════════════════════════════════════════════
#define LOG_MSG_MAX         160   // 한 줄 최대 길이. 초과분은 잘림 (vsnprintf)
#define LOG_QUEUE_SIZE      64    // 큐 슬롯 개수. 부팅/페어링 같은 로그 폭발에 여유
#define LOG_TASK_STACK      4096  // Consumer 스택. vprintf + Serial 호출 포함 여유
#define LOG_TASK_PRIO       1     // 낮은 우선순위 (BLE/메인에 방해 안 되게)
#define LOG_TASK_CORE       1     // Core 1 고정 (Core 0 은 NimBLE 이 사용)
#define LOG_SEND_WAIT_MS    2     // 일반 호출 시 큐 가득 차면 최대 대기 (ms)

// 큐에 저장되는 메시지 단위. 고정 크기라 할당/해제가 일어나지 않음.
typedef struct {
    char buf[LOG_MSG_MAX];
} LogMsg;


// ═══════════════════════════════════════════════════════════
//  모듈 내부 상태
// ═══════════════════════════════════════════════════════════
static QueueHandle_t s_log_queue = nullptr;   // FreeRTOS Queue 핸들
static TaskHandle_t  s_log_task  = nullptr;   // Consumer Task 핸들
static uint32_t      s_dropped   = 0;         // 누적 드롭 카운트 (진단)


// ═══════════════════════════════════════════════════════════
//  Consumer Task (Core 1 전용)
// ═══════════════════════════════════════════════════════════
//
// 유일한 일 : 큐에서 메시지를 꺼내 Serial 로 출력, 그리고 SSE 버퍼로 복제.
//
// [xQueueReceive 의 대기 동작]
//   portMAX_DELAY = 큐에 데이터가 들어올 때까지 무한 대기.
//   이 대기는 FreeRTOS 레벨의 blocking 이므로 CPU 소모 0.
//   큐에 메시지가 오면 즉시 깨어나서 처리.
//
// [Serial.print 의 블로킹은 여기서는 문제 없음]
//   이 Task 는 로그만 담당. 블로킹돼도 다른 Task 는 영향 없음.
//   UART 송신이 끝날 때까지 느긋하게 기다리면 됨.
static void log_task_fn(void* arg) {
    LogMsg msg;
    for (;;) {
        if (xQueueReceive(s_log_queue, &msg, portMAX_DELAY) != pdTRUE) continue;

        // 1) UART 로 실제 송신 (blocking OK, 이 Task 만의 일)
        DEBUG_SERIAL.print(msg.buf);

        // 2) [Phase 2] 웹 로그 뷰어용 링 버퍼에도 동일 메시지 추가
        //    log_sse_push 는 portMUX 보호된 memcpy + 카운터 증가로
        //    Serial 대비 무시해도 될 만큼 빠름 (< 10 μs 수준).
        log_sse_push(msg.buf);
    }
}


// ═══════════════════════════════════════════════════════════
//  초기화
// ═══════════════════════════════════════════════════════════
//
// log_init() 호출 전까지 fable_log() 는 Serial 로 직접 출력하는 폴백
// 경로로 동작합니다 (부팅 배너 등). 이 함수가 성공하면 이후의 모든
// fable_log 는 비동기 경로로 전환됩니다.
void log_init() {
    // 1) Queue 생성. 메모리 부족이 아니면 사실상 실패하지 않음.
    s_log_queue = xQueueCreate(LOG_QUEUE_SIZE, sizeof(LogMsg));
    if (!s_log_queue) {
        DEBUG_SERIAL.println("[LOG] Queue create FAILED");
        return;
    }

    // 2) Consumer Task 를 Core 1 에 고정하여 생성.
    BaseType_t ok = xTaskCreatePinnedToCore(
        log_task_fn,         // 실행 함수
        "log_task",          // Task 이름 (디버거/vTaskList 에서 보임)
        LOG_TASK_STACK,      // 스택 크기
        nullptr,             // arg (사용 안 함)
        LOG_TASK_PRIO,       // 우선순위 (낮음)
        &s_log_task,         // 핸들 저장
        LOG_TASK_CORE);      // 고정할 Core

    if (ok != pdPASS) {
        DEBUG_SERIAL.println("[LOG] Task create FAILED");
        return;
    }

    DEBUG_SERIAL.printf("[LOG] init OK. queue=%d, msg=%dB\n",
                        LOG_QUEUE_SIZE, LOG_MSG_MAX);
}


// ═══════════════════════════════════════════════════════════
//  Producer API — 일반 컨텍스트
// ═══════════════════════════════════════════════════════════
//
// 호출 스레드 :
//   - Arduino loop()
//   - BLE 콜백 (스캔 결과, 연결 이벤트)
//   - WebServer 요청 핸들러
//   - CLI 명령 처리
//
// 처리 흐름 :
//   1) 폴백 체크 : log_init 전이면 Serial 로 직접 출력
//   2) vsnprintf 로 포맷팅 (길이 제한 자동 적용)
//   3) xQueueSend 로 큐에 복사. 가득 차면 2 ms 대기 후 드롭.
void fable_log(const char* fmt, ...) {
    // ── 폴백 경로 ────────────────────────────────────
    // log_init() 전에 호출된 경우 (부팅 배너 등).
    if (!s_log_queue) {
        va_list ap;
        va_start(ap, fmt);
        DEBUG_SERIAL.vprintf(fmt, ap);
        va_end(ap);
        return;
    }

    // ── 정상 경로 — 큐에 복사 후 즉시 리턴 ──────────
    LogMsg msg;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg.buf, sizeof(msg.buf), fmt, ap);   // 포맷 + 길이 제한 동시 처리
    va_end(ap);

    // xQueueSend 는 값 복사 저장 (LogMsg 구조체 전체 복사).
    // 실패 = 2 ms 대기 후에도 큐 공간 확보 불가 → 드롭.
    if (xQueueSend(s_log_queue, &msg, pdMS_TO_TICKS(LOG_SEND_WAIT_MS)) != pdTRUE) {
        s_dropped++;
    }
}


// ═══════════════════════════════════════════════════════════
//  Producer API — ISR 전용
// ═══════════════════════════════════════════════════════════
//
// ISR 안에서 호출할 수 있는 버전.
//
// [ISR 에서 절대 하면 안 되는 것들]
//   - 블로킹 (delay, 뮤텍스 대기 등)
//   - 힙 할당 (malloc, new)
//   - Serial.print 같은 하드웨어 대기
//
// 이 함수는 모두 피합니다:
//   - 대기 = 0 (큐 가득 차면 즉시 드롭)
//   - vsnprintf 는 스택 버퍼만 사용
//   - xQueueSendFromISR 은 ISR 안전 API
//
// [IRAM_ATTR 이 이 함수에 왜 필요 없나]
//   함수 본체가 Flash 에 있어도 호출 자체는 OK.
//   이 함수를 *호출하는* ISR 콜백 (예: Ticker 핸들러) 에 IRAM_ATTR 가
//   붙어 있으면 됩니다. Flash 캐시 미스로 느려지는 문제는 호출 주체 쪽
//   속성으로 해결되기 때문.
void fable_log_isr(const char* fmt, ...) {
    if (!s_log_queue) return;   // ISR 에서는 폴백 없음 (Serial 금지)

    LogMsg msg;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg.buf, sizeof(msg.buf), fmt, ap);
    va_end(ap);

    // hi_prio_woken : 이 송신으로 더 높은 우선순위 Task 가 대기 해제된 경우
    // true 로 세팅됨 → ISR 탈출 시 즉시 context switch 를 트리거해야 함.
    BaseType_t hi_prio_woken = pdFALSE;
    if (xQueueSendFromISR(s_log_queue, &msg, &hi_prio_woken) != pdTRUE) {
        s_dropped++;
    }

    // FreeRTOS 관례 — yield 호출로 context switch 촉진.
    if (hi_prio_woken) portYIELD_FROM_ISR();
}


// ═══════════════════════════════════════════════════════════
//  모니터링 API
// ═══════════════════════════════════════════════════════════
uint32_t log_queue_waiting() {
    if (!s_log_queue) return 0;
    return uxQueueMessagesWaiting(s_log_queue);
}

uint32_t log_queue_dropped() { return s_dropped; }
