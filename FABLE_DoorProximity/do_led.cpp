/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  do_led.cpp — low-level RGB LED driver (implementation)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [WS2812B hardware overview]
 *
 *    The WS2812B is a "smart LED" that receives RGB as 3 channels × 8 bits
 *    (24 bits in all) serially over a single GPIO data pin and drives its
 *    own colour.
 *      - Shift register + PWM driver built in
 *      - Many can be daisy-chained, each individually addressable
 *        (this project uses only the single one on the ESP32-S3 DevKitC)
 *      - The Arduino-ESP32 core's neopixelWrite() handles the bit timing
 *        (bit encoding such as 0.35 μs HIGH / 0.8 μs LOW) internally
 *
 *  [Why a string command interface]
 *
 *    A function signature could do much the same, but the string command
 *    format was chosen for these reasons:
 *      1. sys_state's event table reads declaratively
 *         e.g. EVT_DOOR_OPEN → do_led_post("0,0,15,0,blink,200")
 *      2. It can be tested straight from the CLI (as long as parsing matches)
 *      3. Commands appear verbatim in the log, easy to reproduce when debugging
 *
 *  [Blinking — polling]
 *
 *    No hardware timer or interrupt: loop() checks millis() on every pass.
 *      Pro: simple, no interrupt-safety concerns
 *      Con: blink jitter if loop() slows down
 *    This project's loop period is < 10 ms, so even a 250 ms blink is fine.
 * ════════════════════════════════════════════════════════════════
 */
#include "do_led.h"


// ═══════════════════════════════════════════════════════════
//  Module-internal state — the single command currently running
// ═══════════════════════════════════════════════════════════
//
// Only one command is active at a time. A new command overwrites the
// previous one at once (no queue — matching the upper layer's intent).
static struct {
    uint8_t  r, g, b;           // current colour (used in the ON phase)
    uint32_t duration_ms;       // total duration (0 = forever)
    uint32_t period_ms;         // length of one blink cycle (0 = steady on)
    uint32_t start_ms;          // when the command started (for duration expiry)
    uint32_t last_toggle_ms;    // last blink toggle (for timing the next one)
    bool     active;            // is this command currently in effect
    bool     blink;             // blink mode?
    bool     led_on;            // current physical LED state (tracks the blink phase)
} s_cmd;


// ═══════════════════════════════════════════════════════════
//  Hardware output
// ═══════════════════════════════════════════════════════════
//
// A thin wrapper around neopixelWrite().
// Abstracted so that switching to another LED library (FastLED etc.)
// later only means changing this function.
static void ws_write(uint8_t r, uint8_t g, uint8_t b) {
    neopixelWrite(RGB_LED_PIN, r, g, b);
}


// ═══════════════════════════════════════════════════════════
//  Initialisation
// ═══════════════════════════════════════════════════════════
void do_led_init() {
    memset(&s_cmd, 0, sizeof(s_cmd));  // all fields 0 (active=false)
    ws_write(0, 0, 0);                 // always OFF right after boot → no stale colour
    DBG("[DO_LED] init OK. pin=%d\n", RGB_LED_PIN);
}


// ═══════════════════════════════════════════════════════════
//  Receiving and parsing a command
// ═══════════════════════════════════════════════════════════

// Parse the string → update internal state → apply the first frame at once.
//
// [Caution with strtok()]
//   strtok() modifies its input in place (inserting null characters).
//   Copy into a local buffer so the original cmd is not damaged.
//   It is thread-unsafe, but this function is only called from the main loop, so it is safe.
//
// [Parse-failure policy]
//   If a token is missing at any step, return at once. Avoids ambiguous
//   partial states (e.g. applying R but keeping the old G and B).
void do_led_post(const char* cmd) {
    if (!cmd) return;

    // Copy to protect the original.
    char buf[64];
    strncpy(buf, cmd, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';   // explicit null termination (avoids the strncpy trap)

    // ── Parse: R, G, B, duration, mode, [period] ──────────
    char* tok = strtok(buf, ",");
    if (!tok) return;
    uint8_t r = (uint8_t)atoi(tok);

    tok = strtok(NULL, ",");
    if (!tok) return;
    uint8_t g = (uint8_t)atoi(tok);

    tok = strtok(NULL, ",");
    if (!tok) return;
    uint8_t b = (uint8_t)atoi(tok);

    tok = strtok(NULL, ",");
    if (!tok) return;
    uint32_t duration_ms = (uint32_t)atol(tok);

    tok = strtok(NULL, ",");
    if (!tok) return;
    bool blink = (strncmp(tok, "blink", 5) == 0);

    uint32_t period_ms = 0;
    if (blink) {
        tok = strtok(NULL, ",");
        if (tok) period_ms = (uint32_t)atol(tok);
        if (period_ms == 0) period_ms = 500;   // default 500 ms
    }

    // ── Update the state in one go ──────────────────────────────
    s_cmd.r              = r;
    s_cmd.g              = g;
    s_cmd.b              = b;
    s_cmd.duration_ms    = duration_ms;
    s_cmd.period_ms      = period_ms;
    s_cmd.start_ms       = millis();
    s_cmd.last_toggle_ms = millis();
    s_cmd.active         = true;
    s_cmd.blink          = blink;
    s_cmd.led_on         = true;

    // Apply the first frame at once — so the user sees the change
    // immediately instead of waiting for the next pass of loop().
    ws_write(r, g, b);

    DBG("[DO_LED] post: R=%d G=%d B=%d dur=%lums %s period=%lums\n",
        r, g, b, duration_ms, blink ? "blink" : "on", period_ms);
}


// ═══════════════════════════════════════════════════════════
//  Called periodically from the main loop
// ═══════════════════════════════════════════════════════════
//
// Does two things:
//   1) when duration_ms expires, turn the LED off and clear active
//   2) in blink mode, toggle ON/OFF each time period_ms passes
// Every decision is made by comparing millis() only; non-blocking.
void do_led_loop() {
    if (!s_cmd.active) return;   // no command running — early return

    uint32_t now = millis();

    // ── Duration expiry ───────────────────────────
    // duration_ms == 0 means forever (stays active for good).
    if (s_cmd.duration_ms > 0 &&
        (now - s_cmd.start_ms) >= s_cmd.duration_ms) {
        s_cmd.active = false;
        ws_write(0, 0, 0);   // natural end → OFF
        return;
    }

    // ── Blinking ─────────────────────────────────────
    if (s_cmd.blink && s_cmd.period_ms > 0) {
        if ((now - s_cmd.last_toggle_ms) >= s_cmd.period_ms) {
            s_cmd.last_toggle_ms = now;
            s_cmd.led_on = !s_cmd.led_on;

            if (s_cmd.led_on) ws_write(s_cmd.r, s_cmd.g, s_cmd.b);
            else              ws_write(0, 0, 0);
        }
    }
}


// ═══════════════════════════════════════════════════════════
//  Off immediately (cancel the current command)
// ═══════════════════════════════════════════════════════════
//
// Called by the upper layer on a state change to cut off the previous
// command's leftover blinking. After this the LED stays off until the
// next do_led_post().
void do_led_off() {
    s_cmd.active = false;
    ws_write(0, 0, 0);
}
