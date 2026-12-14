/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  sys_state.cpp — event-driven system FSM (implementation)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Why the FSM pattern]
 *    When a system has many states and complex transition rules, handling
 *    them with if-else branches quickly turns the code into spaghetti. The
 *    FSM pattern lays out the combinations of "current state" and "incoming
 *    event" like a table, which makes maintenance easy. The more states
 *    there are, the more the pattern is worth.
 *
 *  [Encapsulation]
 *    - Outside : only passes events via sys_event()
 *    - Inside  : only transition() changes the state and issues LED commands
 *    → Callers just report "what happened"; the FSM alone decides "how to
 *      react". Responsibilities are cleanly separated.
 *
 *  [Cached colour strings]
 *    RGB_BRIGHTNESS does not change at run time, so the finished LED command
 *    strings (e.g. "0,15,0,0,on") are built once with snprintf at
 *    initialisation and reused afterwards. Saves formatting on every transition.
 * ════════════════════════════════════════════════════════════════
 */
#include "sys_state.h"
#include "do_led.h"
#include "ble_scanner.h"


// ═══════════════════════════════════════════════════════════
//  Module-internal state
// ═══════════════════════════════════════════════════════════
static SysState s_state = SYS_IDLE;   // current system state

// Cached "R,G,B" colour strings (with RGB_BRIGHTNESS applied)
#define BRT RGB_BRIGHTNESS
static char s_green[12], s_blue[12], s_red[12], s_cyan[12];


// ═══════════════════════════════════════════════════════════
//  LED command helper
// ═══════════════════════════════════════════════════════════

// Assemble the "R,G,B,duration,mode[,period]" string and call do_led_post
// If period == 0, "on" mode is assumed (period omitted)
static void post(const char* rgb, uint32_t dur,
                 const char* mode, uint32_t period) {
    char buf[64];
    if (period > 0)
        snprintf(buf, sizeof(buf), "%s,%lu,%s,%lu",
                 rgb, dur, mode, period);
    else
        snprintf(buf, sizeof(buf), "%s,%lu,%s",
                 rgb, dur, mode);
    do_led_post(buf);
}


// ═══════════════════════════════════════════════════════════
//  State transition (internal only, never call from outside)
// ═══════════════════════════════════════════════════════════

// Switch to the new state + apply that state's LED pattern
// A transition to the same state is ignored (avoids restarting the LED).
static void _transition(SysState next) {
    if (s_state == next) return;

    DBGE("[SYS] %d → %d\n", (int)s_state, (int)next);
    s_state = next;

    // ── LED pattern for each state ──────────────────────────────
    switch (next) {
        case SYS_IDLE:
            // green, 1 s blink (shows it is alive)
            post(s_green, 0,    "blink", 1000);
            break;

        case SYS_NEAR:
            // green, steady (registered device nearby)
            post(s_green, 0,    "on",    0);
            break;

        case SYS_DOOR_OPEN:
            // blue for 1 s (visual notice that the door is opening)
            post(s_blue,  1000, "on",    0);
            break;

        case SYS_DOOR_LOCKED:
            // cyan, steady (cooldown - cannot trigger again)
            post(s_cyan,  0,    "on",    0);
            break;

        case SYS_PAIRING:
            // Clear existing Near states on entering pairing mode
            // (so the door cannot open during pairing)
            scanner_clear_near();
            post(s_blue,  0,    "blink", 300);   // fast blue blink
            break;

        case SYS_PAIRING_OK:
            // 3 green blinks (over 1.8 s) - success notice, then wait for reboot
            post(s_green, 1800, "blink", 300);
            break;

        case SYS_FACTORY_RESET:
            // red blink for 3 s - reset warning, then reboot
            post(s_red,   3000, "blink", 300);
            break;

        case SYS_ERROR:
            // red, steady (fatal error - reset needed)
            post(s_red,   0,    "on",    0);
            break;
    }
}


// ═══════════════════════════════════════════════════════════
//  Initialisation
// ═══════════════════════════════════════════════════════════
void sys_init() {
    // Build the cached colour strings
    snprintf(s_green, sizeof(s_green), "0,%d,0",  BRT);
    snprintf(s_blue,  sizeof(s_blue),  "0,0,%d",  BRT);
    snprintf(s_red,   sizeof(s_red),   "%d,0,0",  BRT);
    snprintf(s_cyan,  sizeof(s_cyan),  "0,%d,%d", BRT, BRT);

    s_state = SYS_IDLE;
    post(s_green, 0, "blink", 1000);   // show IDLE right after boot
}


// ═══════════════════════════════════════════════════════════
//  Event handling (FSM transition table)
// ═══════════════════════════════════════════════════════════

// Interpret the event according to the current state.
// Not every event has to be handled in every state
// (events meaningless in the current state are ignored).
void sys_event(SysEvent evt) {
    switch (s_state) {

        // ── IDLE: default standby ─────────────────────────
        case SYS_IDLE:
            if (evt == EVT_SCAN_NEAR)     _transition(SYS_NEAR);
            if (evt == EVT_DOOR_OPEN)     _transition(SYS_DOOR_OPEN);
            if (evt == EVT_PAIRING_START) _transition(SYS_PAIRING);
            if (evt == EVT_FACTORY_RESET) _transition(SYS_FACTORY_RESET);
            break;

        // ── NEAR: registered device nearby ─────────────────────────
        case SYS_NEAR:
            if (evt == EVT_SCAN_FAR ||
                evt == EVT_SCAN_ABSENT)   _transition(SYS_IDLE);
            if (evt == EVT_DOOR_OPEN)     _transition(SYS_DOOR_OPEN);
            if (evt == EVT_PAIRING_START) _transition(SYS_PAIRING);
            if (evt == EVT_FACTORY_RESET) _transition(SYS_FACTORY_RESET);
            break;

        // ── DOOR_OPEN: relay ON ──────────────────────
        case SYS_DOOR_OPEN:
            // relay OFF, then switch to LOCKED (the door controller raises the event)
            if (evt == EVT_DOOR_LOCKED)
                _transition(SYS_DOOR_LOCKED);
            // rare, but the cooldown may be released straight away
            if (evt == EVT_DOOR_LOCK_RELEASED)
                _transition(scanner_any_near() ? SYS_NEAR : SYS_IDLE);
            // ignore other events (no interference during the 1 s opening)
            break;

        // ── DOOR_LOCKED: cooldown (re-trigger suppression) ─────────
        case SYS_DOOR_LOCKED:
            if (evt == EVT_DOOR_LOCK_RELEASED) {
                // cooldown released → NEAR if a device is near, otherwise IDLE
                _transition(scanner_any_near() ? SYS_NEAR : SYS_IDLE);
            }
            if (evt == EVT_DOOR_OPEN)     _transition(SYS_DOOR_OPEN);
            if (evt == EVT_FACTORY_RESET) _transition(SYS_FACTORY_RESET);
            break;

        // ── PAIRING: pairing mode, 60 s limit ──────────────
        case SYS_PAIRING:
            if (evt == EVT_PAIRING_OK)    _transition(SYS_PAIRING_OK);
            if (evt == EVT_FACTORY_RESET) _transition(SYS_FACTORY_RESET);
            // ignore other events (NEAR, DOOR etc.) - pairing-only mode
            break;

        // ── PAIRING_OK: waiting to reboot ─────────────────────
        case SYS_PAIRING_OK:
            // this state is short-lived (reboot after 3 LED blinks)
            // ignore all events
            break;

        // ── FACTORY_RESET: waiting to reboot ──────────────────
        case SYS_FACTORY_RESET:
            // ignore all events (reboot is imminent)
            break;

        // ── ERROR: fatal error ──────────────────────────
        case SYS_ERROR:
            if (evt == EVT_FACTORY_RESET) _transition(SYS_FACTORY_RESET);
            break;
    }
}


// ═══════════════════════════════════════════════════════════
//  Query
// ═══════════════════════════════════════════════════════════
SysState sys_get_state() { return s_state; }
