#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  log_queue.h — asynchronous logging built on a FreeRTOS queue
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Why this module exists]
 *
 *    Calling Serial.print() directly in the caller's context causes these
 *    problems:
 *
 *      - At 115200 baud the UART takes about 7 ms to send 80 bytes
 *      - The calling thread is completely blocked for those 7 ms
 *      - Blocking like this inside a BLE callback delays the NimBLE event
 *        loop, so advertising packets can be missed or the WDT can fire
 *      - Calling it from an ISR context makes the whole system unstable
 *
 *    Solution: the producer-consumer pattern
 *
 *        [many producers]              [shared queue]        [single consumer]
 *        BLE callbacks, ISR, loop,
 *        CLI handlers, WebServer      FreeRTOS queue          log_task
 *        → fable_log(...)       →   (64 slots, fixed size) →  (Core 1 only)
 *                                                              └─ Serial.print
 *                                                              └─ log_sse_push
 *
 *    The producer side does a single memcpy and returns at once (a few μs).
 *    The slowness of the actual UART transmission is taken on by the
 *    dedicated consumer, which works through it on Core 1.
 *
 *  [Link to the web UI]
 *
 *    After the consumer task prints to Serial, it also pushes the same
 *    message into the log_sse module's ring buffer. As a result the same
 *    logs can be watched live in the captive portal's Log tab. A neat case
 *    of extending the existing design by adding a single line.
 *
 *  [The "fable_" name prefix]
 *    ESP-IDF already has a global function called log_printf(), so the
 *    names would clash. A project-specific prefix separates the namespace.
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>


// ── Initialisation ────────────────────────────────────────────────
//
// Call from setup() right after Serial.begin().
// Creates the queue and the dedicated task, switching to asynchronous mode.
//
// If fable_log() is used before this function is called, it falls back to
// printing directly to Serial. A safety net so that the very earliest boot
// logs (banner etc.) still appear.
void log_init();


// ── Producer API — for ordinary contexts ───────────────────────
//
// Use in ordinary contexts where "a brief wait is OK": tasks, loop,
// BLE callbacks, WebServer handlers and so on.
//
// When the queue is full:
//   waits up to 2 ms; if there is still no room, the message is dropped.
//   (counted by log_queue_dropped())
//
// Limits:
//   at most 160 bytes per line (vsnprintf cuts off the rest)
//   printf-style formatting supported
void fable_log(const char* fmt, ...);


// ── Producer API — ISR only ──────────────────────────────
//
// A version that may be called inside an interrupt service routine (ISR).
// For Ticker callbacks marked IRAM_ATTR, hardware interrupt handlers etc.
//
// An ISR must never block, so the wait time is 0.
// If the queue is full the message is dropped at once. Uses
// xQueueSendFromISR() (the ISR-safe API).
void fable_log_isr(const char* fmt, ...);


// ── Monitoring ──────────────────────────────────────────────
//
// For checking the health of the log system, e.g. from the CLI `status` command.
uint32_t log_queue_waiting();   // messages currently waiting in the queue
uint32_t log_queue_dropped();   // drops accumulated since boot
