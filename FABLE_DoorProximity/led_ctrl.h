#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  led_ctrl.h — state-based WS2812B RGB LED control (asynchronous, tick-driven)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Where this module sits]
 *    If do_led is the "low-level driver — processes colour/duration/
 *    blink commands", this led_ctrl module is the "high-level state
 *    machine — maps system states to LED patterns".
 *
 *    In the current project the path mainly used is sys_state receiving
 *    FSM events and calling do_led_post() directly; led_ctrl is kept as
 *    a reusable, self-contained state machine. Readers can take this
 *    module as is into their own derived projects.
 *
 *  [Design features]
 *    1. Never uses delay() — all blinking is driven by the 1-second Ticker.
 *    2. Independent R / G / B channel states — compound patterns such as
 *       "steady green + blinking blue" come naturally.
 *    3. A minimum display time of 1 second — so the user never misses a
 *       flash that is too short.
 *
 *  [LED colour language (user's view)]
 *    Green  : system normal / proximity detected (the most basic "alive" signal)
 *    Blue   : door open / pairing mode (the moment something is happening)
 *    Cyan   : cooldown (the result of green and blue lit together)
 *    Red    : error / factory-reset warning (calls for attention)
 *
 *    The colour-to-meaning mapping is an important contract of the
 *    interface design. Once decided it should not be changed lightly,
 *    or the user's learning is thrown away.
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include "config.h"


// ── LED state enum (system state ↔ LED pattern mapping) ───────
//
// Each state is made concrete in led_set_state() as a combination of
// per-channel "steady / blink / infinite".
typedef enum {
    LED_SCAN_IDLE,       // green, 1 s blink   — scanning, nothing detected
    LED_NEAR_DETECTED,   // green, steady on   — registered iPhone nearby
    LED_DOOR_OPEN,       // blue, 3 blinks     — door-open notice (at least 3 s)
    LED_DOOR_LOCKED,     // cyan, steady on    — re-trigger suppression (cooldown)
    LED_PAIRING,         // blue, endless blink — pairing mode active
    LED_PAIRING_OK,      // green, 3 blinks    — pairing done, waiting to reboot
    LED_FACTORY_RESET,   // red, 5 blinks      — factory-reset warning
    LED_ERROR,           // red, steady on     — fatal error
} LedState;


// ── Public API ─────────────────────────────────────────────

// Initialise. Call once from setup(). Sets every channel off.
void led_init();

// Change state. The previous pattern is replaced at once (no fade).
void led_set_state(LedState state);

// Called from the 1-second Ticker. Advances each channel's blink/toggle.
// Calling it more or less often than once a second changes the blink period.
void led_tick();

// Synchronous (blocking) N blinks. Uses delay().
// Use only for short, certain one-off notices (e.g. a "boot complete" flourish).
// The previous asynchronous state is restored automatically afterwards.
void led_blink_n(uint8_t n, uint32_t color_rgb);
