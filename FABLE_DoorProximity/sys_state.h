#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  sys_state.h — event-driven system state machine (FSM)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Role of this module]
 *    A finite state machine (FSM) that manages the "current state" of the
 *    whole system in one place. Subsystems such as the BLE scan, door
 *    control and pairing each raise events; this FSM receives them and
 *    triggers state transitions and visual feedback (LED).
 *
 *  [FSM concepts]
 *    - State      : where the system is now (IDLE, NEAR, DOOR_OPEN, ...)
 *    - Event      : an external stimulus that causes a transition (SCAN_NEAR, DOOR_OPEN, ...)
 *    - Transition : mapping of current state + event → next state
 *
 *  [Design principles]
 *    - Outside code only passes events via sys_event(); it cannot change
 *      the state directly.
 *    - LED commands on a transition are issued automatically inside this
 *      module (separation of responsibilities)
 *    - Every transition is logged (easy debugging)
 *
 *  [State diagram]
 *
 *    [IDLE]  ←─ SCAN_FAR / SCAN_ABSENT ──┐
 *      │                                   │
 *      │ SCAN_NEAR                         │
 *      ↓                                   │
 *    [NEAR]  ─── DOOR_OPEN ─────┬─────→ [DOOR_OPEN]
 *                                │           │
 *                                │           │ DOOR_LOCKED
 *                                │           ↓
 *                                │      [DOOR_LOCKED]
 *                                │           │
 *                                └───────────┘  DOOR_LOCK_RELEASED
 *
 *    learn key short press ── PAIRING_START ─→ [PAIRING] ── OK ─→ [PAIRING_OK]
 *    learn key held 10 s ──── FACTORY_RESET ─→ [FACTORY_RESET]
 *
 *  [Link to the web UI]
 *    The captive portal's "start pairing" button also raises
 *    EVT_PAIRING_START and passes through this FSM. The physical learn key
 *    and the web button share the same path → consistent behaviour.
 *
 *  [Dependencies]
 *    - do_led.h      : issuing LED commands
 *    - ble_scanner.h : asking whether any device is near (scanner_any_near etc.)
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include "config.h"

// ═══════════════════════════════════════════════════════════
//  System states
// ═══════════════════════════════════════════════════════════
// Each state has its own LED pattern (see _transition in sys_state.cpp).
typedef enum {
    SYS_IDLE,           // scanning, no device near                 (green blink)
    SYS_NEAR,           // registered device detected nearby        (green steady)
    SYS_DOOR_OPEN,      // door opening (relay ON)                  (blue 1 s)
    SYS_DOOR_LOCKED,    // re-trigger suppression (cooldown)        (cyan steady)
    SYS_PAIRING,        // pairing mode (advertising ON, 60 s max)  (fast blue blink)
    SYS_PAIRING_OK,     // pairing complete (waiting to reboot)     (3 green blinks)
    SYS_FACTORY_RESET,  // factory reset (erase NVS and reboot)     (red blink)
    SYS_ERROR,          // fatal error (currently unused)           (red steady)
} SysState;


// ═══════════════════════════════════════════════════════════
//  Events
// ═══════════════════════════════════════════════════════════
// Outside modules pass these events to the FSM through sys_event().
typedef enum {
    // Scanning
    EVT_SCAN_NEAR,           // registered device came near
    EVT_SCAN_FAR,            // moved away (hysteresis)
    EVT_SCAN_ABSENT,         // not seen for a long time (BT presumably off)

    // Door control
    EVT_DOOR_OPEN,           // door open request
    EVT_DOOR_LOCKED,         // relay pulse done → cooldown starts
    EVT_DOOR_LOCK_RELEASED,  // cooldown released

    // Pairing
    EVT_PAIRING_START,       // enter pairing mode (learn key, short press)
    EVT_PAIRING_OK,          // pairing succeeded

    // System
    EVT_FACTORY_RESET,       // factory reset (learn key, long press)
    EVT_ERROR,               // fatal error occurred
} SysEvent;


// ═══════════════════════════════════════════════════════════
//  API
// ═══════════════════════════════════════════════════════════
// Call once from setup() (enters the initial IDLE state)
void     sys_init();

// The only path by which outside modules pass events
// A transition happens according to the current state + event
void     sys_event(SysEvent evt);

// Current state (for CLI status and other debugging)
SysState sys_get_state();
