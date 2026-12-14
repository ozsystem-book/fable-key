#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  do_led.h — low-level RGB LED driver (WS2812B)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Where this module sits]
 *    It is the "low-level driver" of a two-layer LED architecture.
 *
 *        ┌──────────────────────────────┐
 *        │   sys_state (FSM events)     │
 *        └──────────────┬───────────────┘
 *                       ↓  do_led_post("R,G,B,dur,mode[,period]")
 *        ┌──────────────────────────────┐
 *        │   do_led  ← this file        │   "execute what it is told"
 *        │   (timing + state)           │
 *        └──────────────┬───────────────┘
 *                       ↓ neopixelWrite()
 *        ┌──────────────────────────────┐
 *        │   WS2812B physical LED       │
 *        └──────────────────────────────┘
 *
 *    The upper layer (sys_state / led_ctrl) decides "which colour to
 *    show, when, and for how long"; this module receives that command
 *    and carries it out exactly.
 *
 *  [Command format string]
 *    "R,G,B,duration_ms,mode[,period_ms]"
 *      R, G, B       : brightness of each channel, 0-255
 *      duration_ms   : total duration (ms), 0 = forever
 *      mode          : "on" or "blink"
 *      period_ms     : length of one blink cycle (blink mode only)
 *
 *  [Examples]
 *    do_led_post("0,15,0,0,blink,1000");   // green, blink every 1 s, forever
 *    do_led_post("0,0,15,1000,on");        // blue on for 1 s, then off
 *    do_led_post("0,15,15,0,on");          // cyan, steady on
 *    do_led_post("15,0,0,3000,blink,250"); // red, 250 ms blink for 3 s
 *
 *  [Design principle]
 *    This module only "executes what it is told".
 *    "Which colour to show in which state" is decided by the upper
 *    layer (sys_state or led_ctrl). Keeping the roles apart lets the
 *    driver be reused unchanged in other projects.
 *
 *  [Dependencies]
 *    - Arduino.h : neopixelWrite(), millis()
 *    - config.h  : RGB_LED_PIN
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include "config.h"


// ── API ───────────────────────────────────────────────────

// Initialise the module. Starts with the LED off. Call once from setup().
void do_led_init();

// Receive and execute a command string.
// See the format above. A parse failure is silently ignored (safe policy).
// The first colour is applied immediately; do_led_loop() then handles
// blinking and the expiry of the duration.
void do_led_post(const char* cmd);

// Call on every pass of the main loop().
// Handles blink toggling and duration expiry. Non-blocking (returns at once).
// The call interval must be well below the blink period for accurate
// blinking. (In this project the loop period is < 10 ms → clean down to
// a 250 ms blink)
void do_led_loop();

// Off immediately. Cancels the running command and turns the LED off.
// Mainly used to cut off the previous state's leftover blinking on a
// state change.
void do_led_off();
