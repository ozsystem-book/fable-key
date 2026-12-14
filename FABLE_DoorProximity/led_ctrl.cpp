/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  led_ctrl.cpp — state-based WS2812B RGB LED control (implementation)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Key idea — "tick-driven blinking"]
 *
 *    Typical LED blinking code is written like this:
 *        digitalWrite(LED, HIGH); delay(500);
 *        digitalWrite(LED, LOW);  delay(500);
 *    → Here delay() hogs the CPU so nothing else can run.
 *       It cannot coexist with real-time work such as the BLE scan or Serial replies.
 *
 *    This module implements "blinking" by advancing an internal counter one
 *    step each time an external Ticker calls led_tick() once a second:
 *        tick 1 : LED ON
 *        tick 2 : LED OFF
 *        tick 3 : LED ON
 *        ...
 *    → Meanwhile the CPU is free to do other work.
 *    → Blink precision is limited to the Ticker's (1 second), which is
 *       enough for a UI.
 *
 *  [Independent R/G/B channels]
 *
 *    Inside, the WS2812B's R, G and B channels are independent LEDs.
 *    We match that by giving each channel its own state (on/off, blink
 *    count etc.). So compound patterns like this come naturally:
 *
 *        LED_DOOR_OPEN state
 *        ├─ Green channel : steady ON   (keeps showing proximity)
 *        └─ Blue channel  : 3 blinks    (door-open notice)
 *        → visually "blue flashes over green" = the double message
 *          "you are near, and the door just opened"
 *
 *    With only a "single current state" instead of independent per-channel
 *    states, compound expressions like this would be impossible.
 * ════════════════════════════════════════════════════════════════
 */
#include "led_ctrl.h"


// ═══════════════════════════════════════════════════════════
//  Per-channel state struct (one each for R, G, B)
// ═══════════════════════════════════════════════════════════
//
// If any of the three flags (steady/infinite/blink_rem>0) is true, the
// channel counts as "active". When no channel is active at all, the LED
// settles to OFF.
struct LedCh {
    bool    on;         // currently physically lit (reflected straight to the hardware)
    uint8_t blink_rem;  // blinks remaining for a finite blink (0 = no blinking)
    bool    infinite;   // true = endless blinking (toggle every tick)
    bool    steady;     // true = fixed steady ON
};


// Global state — assumes single-threaded access (main loop + Ticker both call synchronously).
static LedCh    s_ch[3];                    // [0]=R [1]=G [2]=B
static LedState s_state = LED_SCAN_IDLE;    // current LED state (for diagnostics)
static uint8_t  s_tick  = 0;                // accumulated ticks (debug)


// ═══════════════════════════════════════════════════════════
//  Hardware output helpers
// ═══════════════════════════════════════════════════════════

// Apply the current channel state to the WS2812B.
// Arduino-ESP32's `neopixelWrite()` is fast and blocks only briefly, so it
// is fine to call directly from loop or the Ticker.
static inline void ws_apply() {
    uint8_t r = s_ch[0].on ? RGB_BRIGHTNESS : 0;
    uint8_t g = s_ch[1].on ? RGB_BRIGHTNESS : 0;
    uint8_t b = s_ch[2].on ? RGB_BRIGHTNESS : 0;
    neopixelWrite(RGB_LED_PIN, r, g, b);
}

// All channels OFF.
static inline void ws_off() {
    neopixelWrite(RGB_LED_PIN, 0, 0, 0);
}

// Configure one channel. blink_n > 0 or infinite means blink mode,
// steady means steady ON, anything else OFF.
static void ch_set(uint8_t idx, bool steady, uint8_t blink_n, bool infinite) {
    s_ch[idx].on        = steady || (blink_n > 0) || infinite;
    s_ch[idx].steady    = steady;
    s_ch[idx].blink_rem = blink_n;
    s_ch[idx].infinite  = infinite;
}

// Reset a channel to fully off.
static void ch_clear(uint8_t idx) {
    s_ch[idx].on        = false;
    s_ch[idx].steady    = false;
    s_ch[idx].blink_rem = 0;
    s_ch[idx].infinite  = false;
}


// ═══════════════════════════════════════════════════════════
//  Initialisation
// ═══════════════════════════════════════════════════════════
void led_init() {
    memset(s_ch, 0, sizeof(s_ch));
    ws_off();
    DBG("[LED] init OK. pin=%d brightness=%d\n",
        RGB_LED_PIN, RGB_BRIGHTNESS);
}


// ═══════════════════════════════════════════════════════════
//  Set the state (change the LED pattern)
// ═══════════════════════════════════════════════════════════
//
// Declares for each state how the R / G / B channels are configured.
// Every channel is reset to 0 first and only the needed ones are set,
// guaranteeing that nothing of the previous state is left behind.
void led_set_state(LedState state) {
    s_state = state;
    s_tick  = 0;
    memset(s_ch, 0, sizeof(s_ch));   // fully clear the previous state

    switch (state) {
        case LED_SCAN_IDLE:
            // Green, endless blink — the basic "system alive" signal
            ch_set(1, false, 0, true);
            s_ch[1].on = false;      // first tick starts OFF (clear contrast)
            break;

        case LED_NEAR_DETECTED:
            // Green steady ON — registered iPhone detected
            ch_set(1, true, 0, false);
            break;

        case LED_DOOR_OPEN:
            // Green steady + 3 blue blinks — proximity kept + door-open event
            ch_set(1, true,  0, false);  // green steady
            ch_set(2, false, 3, false);  // blue, 3 times
            s_ch[2].on = true;           // first tick starts ON
            break;

        case LED_DOOR_LOCKED:
            // Green + blue both steady ON → additive mix = cyan
            ch_set(1, true, 0, false);
            ch_set(2, true, 0, false);
            break;

        case LED_PAIRING:
            // Blue, endless blink — pairing mode in progress
            ch_set(2, false, 0, true);
            s_ch[2].on = true;
            break;

        case LED_PAIRING_OK:
            // 3 green blinks — pairing succeeded, waiting to reboot
            ch_set(1, false, 3, false);
            s_ch[1].on = true;
            break;

        case LED_FACTORY_RESET:
            // 5 red blinks — warning just before a destructive action
            ch_set(0, false, 5, false);
            s_ch[0].on = true;
            break;

        case LED_ERROR:
            // Red steady ON — fatal problem, needs repair
            ch_set(0, true, 0, false);
            break;
    }
    ws_apply();   // apply the first frame at once → the user sees the change without a 1 s wait
}


// ═══════════════════════════════════════════════════════════
//  1-second Ticker callback
// ═══════════════════════════════════════════════════════════
//
// Called every second by sys_state's Ticker.
// Toggles ON/OFF or advances the blink count according to each channel's state.
//
// [If the call period changes]
//   With a 500 ms Ticker the blinking doubles in speed; with 2 s it halves.
//   In other words, the external Ticker sets the speed of the "blink clock".
void led_tick() {
    s_tick++;

    for (uint8_t i = 0; i < 3; i++) {
        LedCh& c = s_ch[i];

        // ── Steady ON: no change (always stays ON) ───────────
        if (c.steady) {
            c.on = true;
            continue;
        }

        // ── Endless blink: toggle on every tick ──────────────────
        if (c.infinite) {
            c.on = !c.on;
            continue;
        }

        // ── Finite blink: toggle while counting down ────────────
        if (c.blink_rem > 0) {
            if (c.on) {
                // half cycle done → OFF
                c.on = false;
            } else {
                // if it was OFF, start the next blink (ON)
                c.blink_rem--;
                if (c.blink_rem > 0) c.on = true;
                // once blink_rem reaches 0, stay OFF → blinking over
            }
        }
    }

    ws_apply();   // apply this tick's result to the hardware

    // ── Turn off automatically when finite blinking ends ─────────────────────
    //
    // For one-off notice states such as DOOR_OPEN, PAIRING_OK and
    // FACTORY_RESET it is natural to switch the LED off once blinking ends.
    // Waits OFF until the next state arrives through led_set_state().
    bool all_done = true;
    for (uint8_t i = 0; i < 3; i++) {
        if (s_ch[i].blink_rem > 0 || s_ch[i].infinite || s_ch[i].steady)
            all_done = false;
    }
    if (all_done && (s_state == LED_DOOR_OPEN ||
                     s_state == LED_PAIRING_OK ||
                     s_state == LED_FACTORY_RESET)) {
        ws_off();
    }
}


// ═══════════════════════════════════════════════════════════
//  Synchronous blinking (special use)
// ═══════════════════════════════════════════════════════════

// Blocking version that uses delay().
//
// [Uses]
//   - a "back to life" flourish right after boot (before the Ticker has started)
//   - checking LED operation for testing
//
// [Caution]
//   Blocks for n × 600 ms. The system can do nothing else meanwhile, so do
//   not use it during normal operation.
//   After the function ends, the previous asynchronous state is restored
//   automatically (ws_apply is called).
void led_blink_n(uint8_t n, uint32_t color_rgb) {
    uint8_t r = (color_rgb >> 16) & 0xFF;
    uint8_t g = (color_rgb >>  8) & 0xFF;
    uint8_t b = (color_rgb >>  0) & 0xFF;
    for (uint8_t i = 0; i < n; i++) {
        neopixelWrite(RGB_LED_PIN, r, g, b);
        delay(300);
        ws_off();
        delay(300);
    }
    ws_apply();   // restore the previous asynchronous state
}
