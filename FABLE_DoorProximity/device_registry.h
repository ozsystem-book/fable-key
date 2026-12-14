#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  device_registry.h — NVS-based device registry
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Role of this module]
 *    Manages up to MAX_DEVICE_NUM (default 30) iPhones / Apple Watches as
 *    an array of slots. Each slot stores the IRK, identity address, RSSI
 *    threshold and user label, and survives power loss.
 *
 *  [NVS vs EEPROM]
 *    The ESP32 family has no dedicated EEPROM; it uses NVS (Non-Volatile
 *    Storage) instead. NVS is a key-value store built on a flash partition:
 *      - Wear levelling (flash cell lifetime managed automatically)
 *      - Key-based access (no address arithmetic)
 *      - Atomic writes (consistent even if power is cut)
 *    This module wraps NVS with Arduino's Preferences API.
 *
 *  [Separate NVS namespaces]
 *    This module uses only the "fable_dp" namespace (NVS_NAMESPACE in config.h).
 *    Wi-Fi settings live in a separate "fable_wifi" namespace (wifi_config
 *    module), so BLE and Wi-Fi can be reset independently —
 *    the core design of the two-level factory reset.
 *      - BLE only reset : delete only fable_dp, keep Wi-Fi
 *      - Full reset     : delete both fable_dp and fable_wifi
 *
 *  [Two parallel data structures]
 *    Two arrays are kept side by side:
 *      g_devices[] : data persisted in NVS (IRK, label, threshold, ...)
 *      g_states[]  : run-time RAM state (near flag, weak counter, ...)
 *    On reboot the states are zeroed, so everything starts again from
 *    "not detected".
 *
 *  [Slot allocation strategy]
 *    1. If the same IRK already exists, return that slot (no duplicate registration)
 *    2. Use empty slots (valid != 0xFF) first, lowest number first
 *    3. When all are full, overwrite the g_rpos position as a ring buffer
 *    → a natural turnover where frequently used devices stay and long-unused
 *      ones are pushed out
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include <Preferences.h>
#include "config.h"


// ═══════════════════════════════════════════════════════════
//  Device slot struct — data persisted in NVS
// ═══════════════════════════════════════════════════════════
//
// Measured sizeof(DeviceEntry) ≈ 64-80 bytes (including compiler padding).
// MAX_DEVICE_NUM (30) × DeviceEntry ≈ 2 KB → plenty of room in the NVS
// partition (24 KB).
//
// [Why the valid field is a uint8_t]
//   Right after NVS is formatted, every byte of flash is 0xFF.
//   Defining "valid == 0xFF = in use" lets empty slots be recognised
//   automatically without manual initialisation.
//   Conversely, valid=0x00 means a slot that was deliberately deleted.
struct DeviceEntry {
    uint8_t  valid;                 // 0xFF = in use, 0x00 = deleted (empty slot)
    uint8_t  irk[16];               // BLE Identity Resolving Key (received from the iPhone at pairing)
    uint8_t  id_addr[6];            // identity address (the real MAC resolved with the IRK)
    int8_t   rssi_threshold;        // Near threshold (dBm, usually -50 to -80)
                                    //   0 = not learned yet → learned automatically on the next scan
    uint32_t last_trigger_ts;       // uptime (s) of the last opening — currently unused, for future expansion
    char     label[LABEL_MAX];      // user-friendly name (e.g. "Aaron's iPhone")
};


// ═══════════════════════════════════════════════════════════
//  Run-time state — RAM only (not stored in NVS)
// ═══════════════════════════════════════════════════════════
//
// All zero on reboot. So at power-on every device is "not detected", and
// state starts to form from the next advert received.
struct DeviceState {
    bool     near;          // current proximity state (Near/Far)
    uint8_t  weak_cnt;      // consecutive weak-signal count (Far on reaching WEAK_SIGNAL_CNT_MAX)
    uint32_t miss_timer;    // time not seen in the scan (s) — forced Far beyond MISS_TIMEOUT_SEC
    uint32_t loss_timer;    // long-stay timer — allows a reopen every LOSS_TIMEOUT_SEC
    bool     scan_seen;     // whether an advert was received this scan period (resets miss_timer)
};


// ═══════════════════════════════════════════════════════════
//  Global arrays — accessed directly by other modules
// ═══════════════════════════════════════════════════════════
//
// [Why expose them directly]
//   ble_scanner must sweep g_devices / g_states quickly every scan period.
//   Going through getter functions would pile up pointless call overhead.
//   Instead, NVS sync is guaranteed by the rule "changes only through this
//   module's functions".
//
// [Caution when modifying]
//   Change g_devices[i] directly and forget the putBytes() call, and the
//   change disappears on reboot. Use the dedicated functions such as
//   registry_update_rssi / set_label / delete.
extern DeviceEntry g_devices[MAX_DEVICE_NUM];
extern DeviceState g_states[MAX_DEVICE_NUM];
extern uint8_t     g_rpos;          // next position the ring buffer will overwrite
extern uint8_t     g_valid_count;   // cached count of valid slots (not recounted each time)


// ═══════════════════════════════════════════════════════════
//  Public API
// ═══════════════════════════════════════════════════════════

// Initialise — load every slot from NVS + check the magic.
// Call once from setup(); afterwards other modules read g_devices[] as is.
// If the magic does not match (first boot/version change), NVS is
// formatted and only the magic is written anew.
void     registry_init();

// Save a new device or update an existing one.
//   - If the same IRK already exists, return that slot number (re-learning allowed)
//   - Otherwise save into an empty slot or via the ring buffer
//   - Written to NVS immediately after saving → kept even if power is cut at once
// Returns: the slot number saved (0 to MAX_DEVICE_NUM-1)
uint8_t  registry_save_device(const uint8_t* irk, const uint8_t* id_addr);

// Update the RSSI threshold (applied to NVS immediately).
//   - rssi 0 marks the slot "waiting to re-learn" (average samples are
//     collected again on the next scan)
//   - avoid frequent calls, for the sake of flash lifetime
bool     registry_update_rssi(uint8_t idx, int8_t rssi);

// Update the user label (UTF-8-safe truncation).
//   Beyond LABEL_MAX - 1 bytes it is cut, but corrected automatically so it
//   never cuts in the middle of a UTF-8 sequence (prevents broken Hangul).
bool     registry_set_label(uint8_t idx, const char* label);

// Return one slot to the "empty" state. Also writes valid=0 to NVS.
bool     registry_delete(uint8_t idx);

// Full reset — format all of NVS + delete NimBLE bonds + reboot at once.
// Difference from an ordinary delete: even the magic number disappears, and
// leftover bond information on the iPhone side's "My Devices" is removed too.
//
// [Caution] This function does not return (calls utils_reboot).
void     registry_delete_all();

// Find the slot registered with an IRK. Linear search (a hash is overkill for 30).
// Used for: preventing duplicate registration, identifying a device on connection.
bool     registry_find_irk(const uint8_t* irk, uint8_t& idx);

// Debug print of the whole list. The CLI `list` is formatted separately in
// serial_cli, so this function is for direct diagnostics.
void     registry_print_all();

// Number of valid devices (returns the cached g_valid_count).
uint8_t  registry_valid_count();

// Set every slot's scan_seen flag to false.
// Called right at the start of each scan period to track "devices seen this period".
void     registry_clear_scan_flags();
