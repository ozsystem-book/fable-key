#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  door_ctrl.h — relay-based door-lock control
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Role of this module]
 *    Drives a solid-state relay (AQY212EH) from a single GPIO pin to put
 *    the door lock briefly into the "open" state. It is wired in parallel
 *    with the external open-button terminals of a digital door lock, and
 *    the firmware imitates a button press.
 *
 *  [How it works — a one-shot pulse]
 *    Most digital door locks only react once the open signal has been
 *    "seen for a certain time". Too short and it is ignored; too long and
 *    a special "long press" function may trigger. This project turns the
 *    relay on for DOOR_PULSE_MS (default 1000 ms) and then off, producing
 *    "the effect of one short press".
 *
 *  [Re-trigger suppression (lockout / cooldown)]
 *    After one opening, the door cannot reopen for DOOR_RETRY_TIMEOUT
 *    seconds (default 5 s). Reason: to stop the door opening and closing
 *    repeatedly while an iPhone stays nearby.
 *    The cooldown is counted by the 1-second Ticker and released
 *    automatically when the timeout is reached.
 *
 *    The cooldown value can be changed at run time (CLI `timeout` / web UI).
 *    NVS persistence is handled by device_registry.
 *
 *  [Related GPIOs (see config.h)]
 *    DOOR_SW_PIN       : relay control output (HIGH = relay ON)
 *    PRESENCE_DET_PIN  : proximity status output (for an external LED/buzzer, optional)
 *
 *  [Dependencies]
 *    This module depends on config.h and sys_state (to raise FSM events).
 *    One-way structure: ble_scanner calls door_ctrl_open().
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include "config.h"


// ── Initialisation ────────────────────────────────────────────────
// Set the GPIO pin as OUTPUT and leave the relay off.
// Call once from setup(). It must finish before the BLE scan starts so
// that the very first detection event is handled reliably.
void    door_ctrl_init();


// ── Open API ─────────────────────────────────────────────

// Normal open request. During cooldown it is ignored and returns false.
// This is the function mainly called in response to proximity events.
//
// Returns:
//   true  = the relay was actually driven and the door opened
//   false = ignored because of the cooldown ("Locked" is logged)
bool    door_ctrl_open();

// Forced open. Ignores the cooldown and always drives the relay.
// Used for:
//   - the CLI `unlock` command (manual test by an administrator)
//   - the web UI's 🔓 manual open button
//   - verifying operation after installation
// The cooldown starts again right after the call.
void    door_ctrl_open_force();


// ── Ticker callback ──────────────────────────────────────────

// Called from the 1-second Ticker to count the cooldown.
// Returns at once when not locked → almost zero overhead.
//
// Raises FSM events inside this function:
//   - after 1 second      : EVT_DOOR_LOCKED         (blue → cyan)
//   - cooldown finished   : EVT_DOOR_LOCK_RELEASED  (back to green standby)
void    door_ctrl_tick();


// ── State query / settings ─────────────────────────────────────

// Whether the cooldown (lockout) is currently active.
bool    door_ctrl_is_locked();

// Change the cooldown time at run time. The range limit (minimum 1 s) is
// enforced internally.
// NVS persistence is up to the caller (device_registry::save_door_timeout etc.).
void    door_ctrl_set_timeout(uint8_t sec);

// Current cooldown time.
uint8_t door_ctrl_get_timeout();
