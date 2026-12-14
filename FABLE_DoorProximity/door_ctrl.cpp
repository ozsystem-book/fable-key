/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  door_ctrl.cpp — relay-based door-lock control (implementation)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Hardware connection]
 *
 *      ESP32-S3 (DOOR_SW_PIN = GPIO 42)
 *         │
 *         │ HIGH output (3.3V)
 *         ↓
 *       [150 Ω]  ← current-limiting resistor (required, gives about 13.7 mA)
 *         │
 *         ↓
 *       ┌─────────────────┐
 *       │   AQY212EH      │  solid-state relay (photocoupler + MOSFET)
 *       │   (anode input) │
 *       │                 │
 *       │   output (contact) ──→ wired in parallel with the door-lock open-button terminals
 *       └─────────────────┘
 *
 *    [Calculating the 150 Ω resistor]
 *      VF (LED forward voltage) = 1.25 V
 *      Voltage across the resistor with GPIO HIGH (3.3 V) = 3.3 - 1.25 = 2.05 V
 *      I = V/R = 2.05 / 150 = about 13.7 mA
 *      The AQY212EH works normally at IF = 5 to 30 mA → safe region.
 *      (A larger resistor lights the LED weakly and the relay may fail to switch)
 *
 *    [Why the AQY212EH]
 *      - 5000 Vrms isolation → door-lock and MCU supplies fully isolated
 *      - 4-pin DIP package → easy on breadboard and PCB alike
 *      - MOSFET output → no contact wear, practically unlimited life
 *      - Low on-resistance → almost no voltage drop on the door-lock signal
 *
 *  [Cooldown timer flow]
 *
 *      door_ctrl_open() called
 *           │
 *           ├─ continue only if s_locked == false
 *           ↓
 *      relay ON for 1 s → OFF (one-shot pulse)
 *           │
 *           ↓
 *      s_locked = true, s_retry_counter = 0
 *           │
 *           │   (the Ticker calls door_ctrl_tick() every second)
 *           ↓
 *      s_retry_counter++
 *           │
 *           ├─ counter == 1 → EVT_DOOR_LOCKED (LED cyan)
 *           │
 *           └─ counter ≥ s_retry_timeout
 *                  ↓
 *              s_locked = false (cooldown released)
 *              EVT_DOOR_LOCK_RELEASED (LED green standby)
 *
 *  [Why a blocking delay is kept]
 *
 *    The delay(DOOR_PULSE_MS) inside door_ctrl_open_force() blocks the
 *    main loop for 1 second. It could be made asynchronous or timer-based,
 *    but in the current design blocking is more sensible:
 *
 *      1) The BLE scan runs in the NimBLE task on Core 0 → unaffected
 *      2) Door openings are rare events, a few dozen a day at most
 *      3) 1 s of blocking is short enough next to the 30 s WDT timeout
 *      4) An asynchronous version complicates the state machine and invites bugs
 *
 *    In other words, "simple" is the best design here, because the job is
 *    generating an occasional physical signal, not real-time control.
 * ════════════════════════════════════════════════════════════════
 */
#include "door_ctrl.h"
#include "sys_state.h"       // raises FSM events (EVT_DOOR_OPEN etc.)
#include "ble_scanner.h"     // (reserved for future expansion)


// ═══════════════════════════════════════════════════════════
//  Module-internal state
// ═══════════════════════════════════════════════════════════
//
// All three variables are accessed only from a single thread (the main
// loop), so no synchronisation is needed. The Ticker callback runs in the
// timer task context but only does simple reads/writes, and for something as
// coarse as a cooldown count a race is harmless.

static uint8_t  s_retry_timeout  = DOOR_RETRY_TIMEOUT;  // cooldown length (s)
static uint8_t  s_retry_counter  = 0;                   // cooldown elapsed (s)
static bool     s_locked         = false;               // in-cooldown flag


// ═══════════════════════════════════════════════════════════
//  Initialisation
// ═══════════════════════════════════════════════════════════

// Set the GPIOs as OUTPUT with a safe default (LOW = relay OFF).
//
// [Why start LOW]
//   If the relay were ON right after boot, the door could open unintentionally.
//   Before pinMode the GPIO is floating → without an external pull-down its
//   state is unknown. Drive it LOW at once to switch it off for certain.
void door_ctrl_init() {
    // Relay control pin
    pinMode(DOOR_SW_PIN, OUTPUT);
    digitalWrite(DOOR_SW_PIN, LOW);        // LOW = relay OFF

    // Proximity status output pin (for an external LED/buzzer, optional)
    pinMode(PRESENCE_DET_PIN, OUTPUT);
    digitalWrite(PRESENCE_DET_PIN, LOW);

    DBGE("[DOOR] init OK. pulse=%dms retry_timeout=%ds\n",
         DOOR_PULSE_MS, s_retry_timeout);
}


// ═══════════════════════════════════════════════════════════
//  Open API
// ═══════════════════════════════════════════════════════════

// Normal open request — proceeds after checking the cooldown.
//
// The main path, called the moment the BLE proximity routine decides
// "this iPhone is close enough". During cooldown nothing happens and it
// returns false (only the reason is logged).
bool door_ctrl_open() {
    if (s_locked) {
        DBG("[DOOR] Locked (retry timeout %ds remaining)\n",
            s_retry_timeout - s_retry_counter);
        return false;
    }
    door_ctrl_open_force();
    return true;
}

// Forced open — ignores the cooldown.
//
// Called from:
//   - the CLI `unlock` command
//   - the web UI's 🔓 manual open button
//   - relay wiring tests after installation
//
// Turns the relay ON for DOOR_PULSE_MS (default 1 s), then OFF, then starts
// the cooldown. By the time this function returns the door has already
// opened and the cooldown is in place.
void door_ctrl_open_force() {
    DBGE("[DOOR] OPEN! pulse=%dms\n", DOOR_PULSE_MS);

    // Notify the FSM of a "door open" event.
    // led_ctrl picks it up and shows blue for 1 s as feedback to the user.
    sys_event(EVT_DOOR_OPEN);

    // ── Actual relay control (one-shot pulse) ────────────────
    digitalWrite(DOOR_SW_PIN, HIGH);   // relay ON  → the door lock sees an open signal
    delay(DOOR_PULSE_MS);              // 1 s blocking (rationale in the file header)
    digitalWrite(DOOR_SW_PIN, LOW);    // relay OFF → signal ends

    // ── Start the cooldown ───────────────────────────────────
    s_locked        = true;
    s_retry_counter = 0;
    // door_ctrl_tick() then counts every second and releases it at the timeout.
}


// ═══════════════════════════════════════════════════════════
//  1-second Ticker callback (cooldown countdown)
// ═══════════════════════════════════════════════════════════
//
// Called every second from sys_state's Ticker.
// Returns at once outside a cooldown → almost zero overhead.
void door_ctrl_tick() {
    if (!s_locked) return;   // normal early return

    s_retry_counter++;

    // Right after the pulse (counter at 1 s), tell the FSM to transition.
    // led_ctrl picks it up and shows cyan instead of blue for the cooldown.
    if (s_retry_counter == 1) {
        sys_event(EVT_DOOR_LOCKED);
    }

    // Cooldown finished — release the lock, ready for the next open request.
    if (s_retry_counter >= s_retry_timeout) {
        s_locked        = false;
        s_retry_counter = 0;
        DBG("[DOOR] Lock released.\n");
        sys_event(EVT_DOOR_LOCK_RELEASED);   // LED: cyan → green standby
    }
}


// ═══════════════════════════════════════════════════════════
//  State query / settings
// ═══════════════════════════════════════════════════════════

bool door_ctrl_is_locked() { return s_locked; }

// Change the cooldown time at run time.
//
// [Bounds correction]
//   Setting 0 s would release the lock right after opening → repeated
//   openings → against the design intent. So anything below 1 s is forced to 1 s.
//   The upper limit is set by the NVS slot size itself (uint8_t, 255 s).
//
// [Saving to NVS is separate]
//   This function only changes the in-memory value. To persist it, the
//   caller must also call device_registry::save_door_timeout (or a similar API).
void door_ctrl_set_timeout(uint8_t sec) {
    if (sec < 1) sec = 1;
    s_retry_timeout = sec;
    DBGE("[DOOR] retry_timeout set to %ds\n", sec);
}

uint8_t door_ctrl_get_timeout() { return s_retry_timeout; }
