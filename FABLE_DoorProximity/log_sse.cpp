/*
 * ============================================================
 *  FABLE Door Proximity
 *  log_sse.cpp — ring buffer for the web log viewer (Phase 2, step D)
 *
 *  [Ring buffer operation]
 *
 *   write_idx keeps increasing (wrap-around).
 *   On reading, entries are compared with since_seq and only new ones kept.
 *
 *        ┌───────────────────────────┐
 *        │ slot 0  (seq=65)          │ ← oldest (already overwritten)
 *        │ slot 1  (seq=66)          │
 *        │ slot 2  (seq=67)          │
 *        │ ...                       │
 *        │ slot 63 (seq=128)         │ ← newest
 *        └───────────────────────────┘
 *        (write_idx cycles 0..63, s_next_seq grows without limit)
 *
 *  [Seq number design]
 *    uint32_t — does not overflow even with one log every 10 ms for 49 days.
 *    No overflow worries in normal operation.
 *    Guarding against overflow would need wrap-aware comparison, which is
 *    not realistically necessary.
 *
 *  [Thread Safety]
 *    Protected with a portMUX critical section.
 *    - push is called from log_task on Core 1
 *    - fetch is called from the WebServer handler on Core 1
 *    Even on the same core there is task pre-emption, so synchronisation is required.
 * ============================================================
 */
#include "log_sse.h"
#include "config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

// ═══════════════════════════════════════════════════════════
//  Settings
// ═══════════════════════════════════════════════════════════
// 64 slots × 160 B = 10 KB. The same size as the existing log_queue.
// More slots would show a longer history on the web, but also leave less
// free heap. The current setting can buffer several minutes of logs.
#define SSE_MSG_MAX     160
#define SSE_RING_SIZE    64     // a power of two lets modulo be optimised to AND


// ═══════════════════════════════════════════════════════════
//  Internal data structures
// ═══════════════════════════════════════════════════════════
typedef struct {
    uint32_t seq;                 // unique sequence number (0 = empty slot)
    uint32_t ts;                  // millis() timestamp
    char     msg[SSE_MSG_MAX];    // log text (null-terminated)
} SseSlot;

// Statically allocated in BSS → no heap impact, zeroed automatically at boot
static SseSlot  s_ring[SSE_RING_SIZE];
static uint32_t s_write_idx = 0;   // next write position (0..SIZE-1)
static uint32_t s_next_seq  = 1;   // next seq to assign (starts at 1; 0 means "none")

// portMUX (spinlock) for the ESP32 — ideal for short critical sections
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;


// ═══════════════════════════════════════════════════════════
//  Initialisation
// ═══════════════════════════════════════════════════════════
void log_sse_init() {
    // Already 0 as BSS. Initialise once more here to be sure.
    portENTER_CRITICAL(&s_mux);
    for (uint32_t i = 0; i < SSE_RING_SIZE; i++) {
        s_ring[i].seq = 0;
        s_ring[i].ts  = 0;
        s_ring[i].msg[0] = '\0';
    }
    s_write_idx = 0;
    s_next_seq  = 1;
    portEXIT_CRITICAL(&s_mux);
}


// ═══════════════════════════════════════════════════════════
//  Producer — add a log to the ring buffer
// ═══════════════════════════════════════════════════════════
//
// [Calling context]
//   Called from log_task_fn in log_queue.cpp right after Serial.print.
//   Task context on Core 1.
//
// [Line endings]
//   Strings built by fable_log() mostly include "\n", which the web
//   display does not need. The trailing \r\n is cut off before storing.
void log_sse_push(const char* msg) {
    if (!msg || !*msg) return;

    // Compute the length + strip trailing CR/LF
    size_t len = strnlen(msg, SSE_MSG_MAX);
    while (len > 0 && (msg[len-1] == '\n' || msg[len-1] == '\r')) {
        len--;
    }
    if (len == 0) return;  // skip empty messages

    portENTER_CRITICAL(&s_mux);

    SseSlot* slot = &s_ring[s_write_idx];
    slot->seq = s_next_seq++;
    slot->ts  = millis();

    // Copy (guarding against buffer overflow)
    size_t copy_len = (len < SSE_MSG_MAX - 1) ? len : SSE_MSG_MAX - 1;
    memcpy(slot->msg, msg, copy_len);
    slot->msg[copy_len] = '\0';

    // Next write position
    s_write_idx = (s_write_idx + 1) % SSE_RING_SIZE;

    portEXIT_CRITICAL(&s_mux);
}


// ═══════════════════════════════════════════════════════════
//  Consumer — assemble the logs after since_seq into JSON
// ═══════════════════════════════════════════════════════════
//
// [How it works]
//   1. In a critical section, copy a snapshot of the buffer to a local array
//      (holding the lock during I/O would block push)
//   2. Leave the critical section and assemble the JSON at leisure
//
// [JSON escaping]
//   Log messages may contain ", \ or control characters.
//   They must be escaped according to the JSON string rules.
//
// [Return value]
//   The largest seq among the logs sent this time. The client asks with
//   since=<this value> on its next poll to carry on.
//   If there is nothing to return, since_seq is returned unchanged.
uint32_t log_sse_fetch_json(uint32_t since_seq,
                             char* out, size_t out_max,
                             uint8_t max_count) {
    if (!out || out_max < 4) return since_seq;

    // ── Phase 1: copy a snapshot (critical section) ─────────
    // Scan everything first to take only the newest max_count
    struct Picked {
        uint32_t seq;
        uint32_t ts;
        char     msg[SSE_MSG_MAX];
    };
    // Temporary array on the stack — fine as long as max_count is limited to about 20
    if (max_count > 20) max_count = 20;
    Picked picks[20];
    uint8_t n_pick = 0;

    portENTER_CRITICAL(&s_mux);

    // Walk from oldest to newest, collecting entries greater than since_seq
    // Sweeping the whole ring is only 64 entries, no burden
    for (uint32_t i = 0; i < SSE_RING_SIZE && n_pick < max_count; i++) {
        uint32_t idx = (s_write_idx + i) % SSE_RING_SIZE;
        SseSlot* s = &s_ring[idx];
        if (s->seq == 0) continue;              // empty slot
        if (s->seq <= since_seq) continue;      // already sent

        picks[n_pick].seq = s->seq;
        picks[n_pick].ts  = s->ts;
        memcpy(picks[n_pick].msg, s->msg, SSE_MSG_MAX);
        n_pick++;
    }

    portEXIT_CRITICAL(&s_mux);

    // ── Phase 2: assemble the JSON (outside the critical section) ────────
    size_t pos = 0;
    uint32_t max_seq = since_seq;

    // Opening bracket
    if (pos + 1 >= out_max) { out[pos] = '\0'; return max_seq; }
    out[pos++] = '[';

    for (uint8_t i = 0; i < n_pick; i++) {
        Picked* p = &picks[i];

        // Rough check of the space left (conservatively assume 300 bytes per slot)
        if (pos + 300 >= out_max) {
            // The rest will not fit. Stop here and return.
            // (The client carries on from max_seq + 1 on its next request)
            break;
        }

        if (i > 0) out[pos++] = ',';

        // Start of each record
        int written = snprintf(out + pos, out_max - pos,
            "{\"seq\":%u,\"ts\":%u,\"msg\":\"",
            (unsigned)p->seq, (unsigned)p->ts);
        if (written < 0 || (size_t)written >= out_max - pos) break;
        pos += written;

        // Copy the message, escaping it
        for (size_t k = 0; k < SSE_MSG_MAX && p->msg[k]; k++) {
            if (pos + 8 >= out_max) break;  // room for an escape + closing
            char c = p->msg[k];
            if (c == '\\' || c == '"') {
                out[pos++] = '\\';
                out[pos++] = c;
            } else if (c == '\n') {
                out[pos++] = '\\';
                out[pos++] = 'n';
            } else if (c == '\r') {
                // drop (already cut in push, but a safety net)
            } else if (c == '\t') {
                out[pos++] = '\\';
                out[pos++] = 't';
            } else if ((unsigned char)c < 0x20) {
                // other control characters become \uXXXX
                int w = snprintf(out + pos, out_max - pos, "\\u%04x", c);
                if (w < 0 || (size_t)w >= out_max - pos) break;
                pos += w;
            } else {
                out[pos++] = c;  // UTF-8 bytes pass through unchanged
            }
        }

        // Close the record
        if (pos + 3 >= out_max) break;
        out[pos++] = '"';
        out[pos++] = '}';

        if (p->seq > max_seq) max_seq = p->seq;
    }

    // Closing bracket
    if (pos + 1 < out_max) out[pos++] = ']';
    out[pos] = '\0';

    return max_seq;
}


// ═══════════════════════════════════════════════════════════
//  State queries
// ═══════════════════════════════════════════════════════════
uint32_t log_sse_latest_seq() {
    return (s_next_seq > 1) ? (s_next_seq - 1) : 0;
}

uint32_t log_sse_oldest_seq() {
    uint32_t oldest = 0;
    portENTER_CRITICAL(&s_mux);
    for (uint32_t i = 0; i < SSE_RING_SIZE; i++) {
        uint32_t idx = (s_write_idx + i) % SSE_RING_SIZE;
        if (s_ring[idx].seq != 0) {
            oldest = s_ring[idx].seq;
            break;
        }
    }
    portEXIT_CRITICAL(&s_mux);
    return oldest;
}

uint32_t log_sse_count() {
    uint32_t n = 0;
    portENTER_CRITICAL(&s_mux);
    for (uint32_t i = 0; i < SSE_RING_SIZE; i++) {
        if (s_ring[i].seq != 0) n++;
    }
    portEXIT_CRITICAL(&s_mux);
    return n;
}
