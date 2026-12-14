/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  log_queue.cpp — asynchronous logging on a FreeRTOS queue (implementation)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Why asynchronous logging is needed — in numbers]
 *
 *    Serial.print() talks to the UART hardware directly.
 *    115200 baud = a transfer rate of about 14,400 bytes/s.
 *    Assuming an average line of 80 bytes, printing one line takes about 7 ms.
 *
 *    If a BLE callback blocks for 7 ms:
 *      - the next advert packets (every 5-20 ms) pile up in the stack's queue
 *      - when that queue overflows packets are dropped → chances to verify the IRK are lost
 *      - at worst, an internal NimBLE timeout stops the scan
 *
 *    Inside an ISR it is even worse:
 *      - every other interrupt is delayed (nesting constraints)
 *      - a direct threat to the watchdog timer
 *
 *    Solution: only "copy" the log into a queue and return at once (a few μs);
 *              the actual UART transmission is done by a dedicated consumer task on Core 1.
 *
 *  [Core allocation]
 *
 *    The ESP32-S3 is dual-core.
 *      - Core 0 : NimBLE stack, Wi-Fi stack (Espressif's default layout)
 *      - Core 1 : Arduino loop (the main application)
 *
 *    Pinning the log task to Core 1 means:
 *      - it runs fully in parallel with BLE/Wi-Fi on Core 0
 *      - it shares a core with loop but has a lower priority, so it does not disturb loop
 *
 *  [Memory layout]
 *
 *    Queue slots: 64 × 160 bytes = 10,240 bytes (about 10 KB), fixed allocation
 *    - each slot is an independent buffer → no synchronisation overhead
 *    - no heap allocation/free → no fragmentation worries
 *    - drops on overflow (silent fail) → system stability comes first
 *
 *  [Link to the web UI]
 *
 *    After the consumer task prints to Serial, it pushes the same message
 *    into the log_sse module's ring buffer as well. This keeps the web log
 *    viewer and the Serial log always in sync. log_sse_push is very light
 *    (a single memcpy), so the extra load on the consumer is almost nil.
 * ════════════════════════════════════════════════════════════════
 */
#include "log_queue.h"
#include "log_sse.h"     // broadcast to the web log viewer's ring buffer
#include "config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"


// ═══════════════════════════════════════════════════════════
//  Queue/task tuning parameters
// ═══════════════════════════════════════════════════════════
#define LOG_MSG_MAX         160   // maximum line length. The rest is cut off (vsnprintf)
#define LOG_QUEUE_SIZE      64    // number of queue slots. Headroom for log bursts at boot/pairing
#define LOG_TASK_STACK      4096  // consumer stack. Room for vprintf + Serial calls
#define LOG_TASK_PRIO       1     // low priority (so as not to disturb BLE/main)
#define LOG_TASK_CORE       1     // pinned to Core 1 (Core 0 is used by NimBLE)
#define LOG_SEND_WAIT_MS    2     // max wait (ms) on an ordinary call when the queue is full

// The unit of message stored in the queue. Fixed size, so nothing is allocated or freed.
typedef struct {
    char buf[LOG_MSG_MAX];
} LogMsg;


// ═══════════════════════════════════════════════════════════
//  Module-internal state
// ═══════════════════════════════════════════════════════════
static QueueHandle_t s_log_queue = nullptr;   // FreeRTOS queue handle
static TaskHandle_t  s_log_task  = nullptr;   // consumer task handle
static uint32_t      s_dropped   = 0;         // accumulated drop count (diagnostics)


// ═══════════════════════════════════════════════════════════
//  Consumer task (Core 1 only)
// ═══════════════════════════════════════════════════════════
//
// Its only job: take messages from the queue, print them to Serial, and copy them to the SSE buffer.
//
// [How xQueueReceive waits]
//   portMAX_DELAY = wait forever until data arrives in the queue.
//   This wait is blocking at the FreeRTOS level, so it uses no CPU.
//   When a message arrives it wakes at once and handles it.
//
// [Serial.print blocking is no problem here]
//   This task only handles logs. If it blocks, no other task is affected.
//   It can wait at leisure until the UART transmission finishes.
static void log_task_fn(void* arg) {
    LogMsg msg;
    for (;;) {
        if (xQueueReceive(s_log_queue, &msg, portMAX_DELAY) != pdTRUE) continue;

        // 1) Actually send over the UART (blocking OK, this task's job alone)
        DEBUG_SERIAL.print(msg.buf);

        // 2) [Phase 2] Add the same message to the web log viewer's ring buffer
        //    log_sse_push is a portMUX-protected memcpy + counter increment,
        //    negligibly fast compared with Serial (< 10 μs or so).
        log_sse_push(msg.buf);
    }
}


// ═══════════════════════════════════════════════════════════
//  Initialisation
// ═══════════════════════════════════════════════════════════
//
// Until log_init() is called, fable_log() falls back to printing directly
// to Serial (boot banner etc.). Once this function succeeds, every
// subsequent fable_log switches to the asynchronous path.
void log_init() {
    // 1) Create the queue. In practice it cannot fail unless memory is short.
    s_log_queue = xQueueCreate(LOG_QUEUE_SIZE, sizeof(LogMsg));
    if (!s_log_queue) {
        DEBUG_SERIAL.println("[LOG] Queue create FAILED");
        return;
    }

    // 2) Create the consumer task pinned to Core 1.
    BaseType_t ok = xTaskCreatePinnedToCore(
        log_task_fn,         // function to run
        "log_task",          // task name (shown in a debugger / vTaskList)
        LOG_TASK_STACK,      // stack size
        nullptr,             // arg (unused)
        LOG_TASK_PRIO,       // priority (low)
        &s_log_task,         // where to store the handle
        LOG_TASK_CORE);      // core to pin to

    if (ok != pdPASS) {
        DEBUG_SERIAL.println("[LOG] Task create FAILED");
        return;
    }

    DEBUG_SERIAL.printf("[LOG] init OK. queue=%d, msg=%dB\n",
                        LOG_QUEUE_SIZE, LOG_MSG_MAX);
}


// ═══════════════════════════════════════════════════════════
//  Producer API — ordinary contexts
// ═══════════════════════════════════════════════════════════
//
// Calling threads:
//   - Arduino loop()
//   - BLE callbacks (scan results, connection events)
//   - WebServer request handlers
//   - CLI command handling
//
// Flow:
//   1) fallback check: before log_init, print directly to Serial
//   2) format with vsnprintf (length limit applied automatically)
//   3) copy into the queue with xQueueSend. If full, wait 2 ms, then drop.
void fable_log(const char* fmt, ...) {
    // ── Fallback path ────────────────────────────────────
    // Called before log_init() (boot banner etc.).
    if (!s_log_queue) {
        va_list ap;
        va_start(ap, fmt);
        DEBUG_SERIAL.vprintf(fmt, ap);
        va_end(ap);
        return;
    }

    // ── Normal path — copy into the queue and return at once ──────────
    LogMsg msg;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg.buf, sizeof(msg.buf), fmt, ap);   // formats and limits the length in one go
    va_end(ap);

    // xQueueSend stores by value (copies the whole LogMsg struct).
    // Failure = still no room in the queue after a 2 ms wait → drop.
    if (xQueueSend(s_log_queue, &msg, pdMS_TO_TICKS(LOG_SEND_WAIT_MS)) != pdTRUE) {
        s_dropped++;
    }
}


// ═══════════════════════════════════════════════════════════
//  Producer API — ISR only
// ═══════════════════════════════════════════════════════════
//
// A version that may be called inside an ISR.
//
// [Things an ISR must never do]
//   - block (delay, waiting on a mutex etc.)
//   - allocate heap (malloc, new)
//   - wait on hardware such as Serial.print
//
// This function avoids all of them:
//   - wait = 0 (drops at once if the queue is full)
//   - vsnprintf uses only a stack buffer
//   - xQueueSendFromISR is the ISR-safe API
//
// [Why this function does not need IRAM_ATTR]
//   The call is fine even if the function body is in flash.
//   What matters is that the ISR callback that *calls* it (e.g. a Ticker
//   handler) has IRAM_ATTR, because slowdowns from flash-cache misses are
//   solved by the caller's attribute.
void fable_log_isr(const char* fmt, ...) {
    if (!s_log_queue) return;   // no fallback in an ISR (Serial forbidden)

    LogMsg msg;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg.buf, sizeof(msg.buf), fmt, ap);
    va_end(ap);

    // hi_prio_woken: set to true if this send unblocked a higher-priority
    // task → a context switch must be triggered on leaving the ISR.
    BaseType_t hi_prio_woken = pdFALSE;
    if (xQueueSendFromISR(s_log_queue, &msg, &hi_prio_woken) != pdTRUE) {
        s_dropped++;
    }

    // FreeRTOS convention — a yield to prompt the context switch.
    if (hi_prio_woken) portYIELD_FROM_ISR();
}


// ═══════════════════════════════════════════════════════════
//  Monitoring API
// ═══════════════════════════════════════════════════════════
uint32_t log_queue_waiting() {
    if (!s_log_queue) return 0;
    return uxQueueMessagesWaiting(s_log_queue);
}

uint32_t log_queue_dropped() { return s_dropped; }
