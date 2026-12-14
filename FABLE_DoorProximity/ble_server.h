#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  ble_server.h — BLE GATT server (posing as HID keyboard + HRS)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Role of this module]
 *    If ble_scanner plays the BLE Central (observer), this module plays
 *    the BLE Peripheral (the one connected to). It advertises so that the
 *    device can be tapped and connected from the iPhone / Apple Watch
 *    "Bluetooth settings", and when a connection arrives it performs
 *    Just Works pairing to exchange the IRK.
 *
 *  [Why HID keyboard and Heart Rate Service together?]
 *    iPhone Bluetooth settings show only profiles a user might want, such
 *    as HID or audio. An HID keyboard (UUID 0x1812) is a sure choice that
 *    the iPhone recognises as "a device you can tap to connect".
 *
 *    The Apple Watch settings menu, on the other hand, does not show
 *    ordinary HID and exposes only a "Health Devices" section. To appear
 *    there the device must advertise the Heart Rate Service (UUID 0x180D).
 *
 *    → In pairing mode both services are advertised together and the
 *      Appearance toggles HID ⇄ HRS every 500 ms. This "flip advertising"
 *      technique makes the device appear in both the iPhone and the Apple
 *      Watch menus.
 *
 *  [Advertising policy]
 *    - Normal          : advertising OFF → the device stays hidden
 *    - Pairing         : 20-30 ms fast adv + Appearance alternating every 500 ms
 *    - Pairing timeout : 60 s → automatic reboot
 *
 *  [Device name]
 *    Always "FABLE-XXXXXXXX-KEY" (XXXXXXXX = CRC32 of the BT MAC, 8 digits).
 *    The "-KEY" suffix marks it as an HID keyboard.
 *    The name is only in the Scan Response (the 31 bytes of adv data are
 *    left for the UUIDs).
 *
 *  [Ways into pairing — all three converge on one function]
 *    Physical learn key / USB CLI / web UI "start pairing" button — all
 *    three converge on ble_server_start_pairing(). So every entry path
 *    causes the same FSM transition and the log messages are unified.
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include <NimBLEDevice.h>
#include "config.h"


// ═══════════════════════════════════════════════════════════
//  HID UUIDs (Bluetooth SIG standard UUIDs)
// ═══════════════════════════════════════════════════════════
// Human Interface Device service and characteristic UUIDs.
// These are fixed 16-bit UUIDs assigned by the Bluetooth SIG.
#define HID_SVC_UUID        ((uint16_t)0x1812)   // HID Service
#define HID_INFO_UUID       ((uint16_t)0x2A4A)   // HID Information
#define HID_CTRL_UUID       ((uint16_t)0x2A4C)   // HID Control Point
#define HID_REPORT_MAP_UUID ((uint16_t)0x2A4B)   // Report Map (Descriptor)
#define HID_REPORT_UUID     ((uint16_t)0x2A4D)   // Report (the actual input data)


// ═══════════════════════════════════════════════════════════
//  HRS UUIDs (to appear in the Apple Watch "Health Devices" category)
// ═══════════════════════════════════════════════════════════
// Heart Rate Service — included in the adverts only during pairing mode so
// the device appears in the "Health Devices" section of the Apple Watch's
// Bluetooth settings.
// The GATT service itself stays resident, but no notify is ever sent
// → the Watch's Health app sees only "a device with no data" and records nothing.
#define HRS_SVC_UUID        ((uint16_t)0x180D)   // Heart Rate Service
#define HRS_MEAS_UUID       ((uint16_t)0x2A37)   // Heart Rate Measurement


// ═══════════════════════════════════════════════════════════
//  Appearance (for alternating adverts in pairing mode)
// ═══════════════════════════════════════════════════════════
// Only one Appearance fits in an advert packet.
// In pairing mode it toggles every 500 ms so the iPhone and the Apple
// Watch each find this device in the category they prefer.
//   - iPhone      : 0x03C1 → shown under "Keyboards & Pointers"
//   - Apple Watch : 0x0340 → shown under "Health Devices"
#define APPEARANCE_HID_KBD  0x03C1               // HID Keyboard
#define APPEARANCE_HRS_GEN  0x0340               // Generic Heart Rate Sensor


// ═══════════════════════════════════════════════════════════
//  State referenced from outside
// ═══════════════════════════════════════════════════════════
extern bool g_device_connected;   // whether a BT connection is active (read by ble_scanner, serial_cli)
extern bool g_pairing_mode;       // pairing mode in progress (60 s limit)
extern int  g_connected_rssi;     // RSSI of the connected device (unused, for future expansion)


// ═══════════════════════════════════════════════════════════
//  API
// ═══════════════════════════════════════════════════════════

// Initialise (call once from setup)
// dev_name: "FABLE-XXXXXXXX-KEY" (made by utils_make_device_name)
void server_init(const char* dev_name);

// Start/stop advertising (used when entering a mode)
void server_start_advertising();
void server_stop_advertising();

// Enter pairing mode
// With true: start fast adv + g_pairing_mode = true
// (called on a short learn-key press or the CLI `pr` command)
void server_set_pairing_mode(bool enable);

// Switch advertising parameters
// fast_adv=true  → Pairing Mode (20-30 ms, fast discovery)
// fast_adv=false → Normal Mode   (100-200 ms, low power)
void server_set_pairing_adv(bool fast_adv);

// Call every time from the main loop (performs work scheduled by callbacks)
// Implementation: handles scheduled disconnects/reboots
void server_task();

// Force the current connection to drop (CLI or internal use)
void server_disconnect();
