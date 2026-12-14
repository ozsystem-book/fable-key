#pragma once
/*
 * ============================================================
 *  FABLE Door Proximity
 *  log_sse.h — ring buffer for the web log viewer (Phase 2, step D)
 *
 *  [Role of this module]
 *    The existing log_queue system prints logs to Serial only.
 *    To show live logs in a web browser as well, a "copy" of each
 *    log must stay in memory for a while.
 *
 *    → Keep the most recent N logs in a ring buffer.
 *    → The client fetches them by long-polling.
 *
 *  [Long-polling]
 *    - Client: GET /api/logs/tail?since=<seq> every 300 ms
 *    - Server: returns only logs after seq (an empty array if none)
 *    - Each log gets a unique seq number → the client uses it as a cursor
 *
 *  [Why not true SSE]
 *    The Arduino WebServer is a synchronous request-response model and
 *    does not suit SSE, which keeps the connection open. Long-polling is
 *    far more stable with no real difference in UX.
 *    (See §5.4 of the design document for the full rationale)
 *
 *  [Memory]
 *    64 slots × 160 bytes = 10,240 bytes (10 KB), fixed in BSS
 *    No heap allocation → predictable memory use
 *
 *  [Thread safety]
 *    producer: log_task (runs on Core 1)
 *    consumer: wifi_portal's HTTP handler (loop, runs on Core 1)
 *    Even on the same core, tasks are pre-empted, so a portMUX/critical
 *    section is needed.
 * ============================================================
 */
#include <Arduino.h>

// ═══════════════════════════════════════════════════════════
//  Public API
// ═══════════════════════════════════════════════════════════

// Initialise (call right after log_init())
// In practice it only initialises the mutex. The buffer is static BSS,
// so it is zeroed automatically.
void log_sse_init();

// [Producer] Append one log line to the ring buffer.
// Called from log_queue's log_task_fn right after Serial.print.
// When the buffer is full, the oldest log is overwritten (ring behaviour).
void log_sse_push(const char* msg);

// [Consumer] Assemble the logs whose seq is greater than since_seq
// into a JSON array string written to out.
// Returns: the largest seq among the logs returned (use as the next
// request's since)
//
// If out_max is small the output may be cut short → limit the log count.
// This function returns at most max_count logs, so the caller controls it.
//
// Example output JSON:
//   [
//     {"seq":15,"ts":12345,"msg":"[MAIN] Setup complete"},
//     {"seq":16,"ts":12346,"msg":"[PORTAL] HTTP started"}
//   ]
uint32_t log_sse_fetch_json(uint32_t since_seq,
                             char* out, size_t out_max,
                             uint8_t max_count);

// Current buffer state (for debugging/status display)
uint32_t log_sse_latest_seq();   // seq of the most recently added log (0 if none)
uint32_t log_sse_oldest_seq();   // seq of the oldest log kept (0 if none)
uint32_t log_sse_count();        // number of logs currently kept
