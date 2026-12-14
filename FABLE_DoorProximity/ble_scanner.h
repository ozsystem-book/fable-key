#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  ble_scanner.h — passive BLE scanner + IRK-based identity resolution
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [This module is the heart of the book]
 *    The most important feature of the project lives here —
 *    "identifying a device by resolving the iPhone's ever-changing MAC
 *    address with its IRK".
 *
 *  [Background — the iPhone's RPA]
 *    To protect privacy, the iPhone changes its BLE advertising address
 *    (MAC) about every 15 minutes. This address is called an RPA
 *    (Resolvable Private Address) and has the following form:
 *
 *        [ prand (3 bytes) | hash (3 bytes) ]
 *
 *      - prand : a 24-bit random value whose top 2 bits are "01"
 *      - hash  : the low 24 bits of AES-128(IRK, prand)
 *
 *    So "if you know this iPhone's IRK", you can recompute the hash and
 *    check whether an RPA belongs to that iPhone. To an attacker who does
 *    not know the IRK, any RPA looks like just a random number.
 *
 *  [Our strategy — passive scan]
 *    1. Receive the address (RPA) of every advert coming in from the scan
 *    2. For each RPA, recompute it with the IRKs of the registered devices
 *    3. On a match, identify it as "this RPA belongs to the device in slot N"
 *    4. If that device's RSSI is at or above its threshold → Near → open the door
 *
 *  [Passive vs active scan]
 *    - Passive scan : only receives adverts (observes quietly)
 *    - Active scan  : sends a Scan Request asking for a Scan Response
 *
 *    Why we chose passive:
 *      - A Scan Request transmits our MAC, exposing us
 *      - The iPhone's advert RSSI is measured as is (no request round trip)
 *      - It places no burden at all on the iPhone's battery
 *
 *  [Role split]
 *    ble_scanner : BLE Central (observes nearby adverts)
 *    ble_server  : BLE Peripheral (accepts connections)
 *    The ESP32-S3 performs both roles at once (dual role).
 *
 *  [Relation to Wi-Fi coex]
 *    This project keeps a Wi-Fi AP running at all times, so the scan duty
 *    is limited to 30% (SCAN_WINDOW=30ms / INTERVAL=100ms). This makes BLE
 *    yield airtime to the iPhone's WPA2 handshake; see the SCAN_WINDOW
 *    comment in config.h for the full rationale. The iPhone advertises
 *    densely enough that no detection delay is noticeable.
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include <NimBLEDevice.h>
#include "config.h"
#include "device_registry.h"


// ═══════════════════════════════════════════════════════════
//  Scanner control API
// ═══════════════════════════════════════════════════════════
void scanner_init();      // initialise (start the NimBLE scan)
void scanner_start();     // restart the scan (after a disconnect etc.)
void scanner_tick();      // called every second (timers, logging)


// ═══════════════════════════════════════════════════════════
//  State query / control
// ═══════════════════════════════════════════════════════════
bool scanner_any_near();           // is any device in the Near state
void scanner_clear_near();         // clear every Near (on entering pairing mode)
void scanner_rssi_learn_reset();   // reset all RSSI learning buffers


// ═══════════════════════════════════════════════════════════
//  RSSI query (referenced by ble_server)
// ═══════════════════════════════════════════════════════════
int8_t scanner_get_last_rssi();           // RSSI of the last RPA seen (for reference)
int8_t scanner_get_slot_rssi(uint8_t slot); // recent RSSI of a given slot


// ═══════════════════════════════════════════════════════════
//  RPA / IRK verification (used by ble_server)
// ═══════════════════════════════════════════════════════════
// Check whether a given RPA was generated from the given IRK
// Used for: verifying the OTA address during pairing
bool scanner_rpa_check(const uint8_t* addr_le, const uint8_t* irk);

// How many of the recently cached RPAs match this IRK
// Used for: checking right after pairing that "this IRK really came from
// a recent iPhone advert"
int scanner_verify_irk_with_recent(const uint8_t* irk);


// ═══════════════════════════════════════════════════════════
//  Advanced settings
// ═══════════════════════════════════════════════════════════
void scanner_set_duplicates(bool enable);  // allow duplicate adverts on/off
bool scanner_get_duplicates();


// ═══════════════════════════════════════════════════════════
//  Hooks into the NimBLE stack
// ═══════════════════════════════════════════════════════════
// The peer's IRK, filled in automatically during pairing by the ble_sm.c patch.
// This project applies a small patch to ble_sm.c in the NimBLE library so
// that peer_keys.irk is copied into this global the moment it is created.
// (Stock NimBLE keeps peer_keys internal and does not expose them)
extern uint8_t g_nimble_peer_irk[16];
