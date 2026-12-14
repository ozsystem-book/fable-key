#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  utils.h — utility functions (the lowest layer)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Role of this module]
 *    Collects common functions of the "lowest layer", which depends on no
 *    other project module. To avoid circular dependencies, utils refers
 *    only to config.h and the standard Arduino/ESP-IDF headers.
 *
 *    Provides:
 *      - Watchdog timer (WDT) management
 *      - Safe restart (guarantees the log is flushed)
 *      - CRC32 calculation (shared by the BLE device name and Wi-Fi SSID)
 *      - A unique device name based on the eFuse MAC
 *      - System diagnostics output (boot banner)
 *      - Time elapsed since boot
 *
 *  [Shared with the Wi-Fi SSID]
 *    The wifi_config module also calls `utils_make_device_name()` from
 *    this file when making the default SSID. That way the BLE name and the
 *    Wi-Fi SSID share the same 8-character identifier, and the user can
 *    tell at a glance that they are "the same device".
 *
 *  [Dependencies]
 *    - Arduino.h : basic APIs such as millis(), delay()
 *    - config.h  : WDT_TIMEOUT_SEC, DEVICE_NAME_PREFIX, FW_VERSION etc.
 *    - esp_task_wdt.h, esp_system.h, esp_efuse.h : ESP-IDF system APIs
 *    - No dependency on other project modules (one-way dependency)
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include "config.h"


// ── WDT (watchdog timer) ──────────────────────────────────
//
// [Basic idea]
//   The WDT is an independent hardware timer that forces a reboot if it
//   does not receive a reset signal periodically. A heartbeat proving
//   "the code is alive".
//
// [Usage rules]
//   - Call utils_init() early in setup() → enables the WDT + records boot time
//   - In loop(), call utils_wdt_reset() at least every WDT_TIMEOUT_SEC
//   - Miss it and the device reboots after config.h's WDT_TIMEOUT_SEC
//     (default 30 s)
//
// [What it guards against]
//   "Invisible" failures: code hangs, infinite loops, deadlocks, a BLE
//   stack that stops responding, interrupt storms and so on.
void     utils_init();        // initialise WDT + record boot time (once, in setup())
void     utils_wdt_reset();   // tell the WDT "still alive" (periodically, in loop())


// ── Safe restart ─────────────────────────────────────────
//
// [Do not call ESP.restart() directly]
//   If the hardware resets before the last log messages have fully left
//   over Serial, the cause becomes hard to trace.
//   This function guarantees the asynchronous log queue is flushed with a
//   300 ms delay.
//
// [reason argument]
//   Records in the log which path caused the reboot.
//   e.g. "api factory all", "cli reboot", "long key press"
//
// This function never returns (the device reboots).
void     utils_reboot(const char* reason);


// ── CRC32 ────────────────────────────────────────────
//
// [Algorithm]
//   Standard CRC-32/MPEG-2. Polynomial 0x04C11DB7, initial value
//   0xFFFFFFFF, final XOR 0xFFFFFFFF. A variant whose bit order differs
//   from the FCS of IEEE 802.3 Ethernet.
//
// [Purpose]
//   Shortens a MAC address (6 bytes) into 8 hex digits that are pleasant
//   to show a user. Not for cryptographic use — just a hash/identifier.
//
//   In this project both the BLE name ("FABLE-XXXXXXXX-KEY") and the
//   Wi-Fi SSID ("FABLE-XXXXXXXX") use this function to get the same CRC32.
uint32_t utils_get_crc32(const uint8_t* data, size_t len);


// ── BLE device name ──────────────────────────────────────
//
// [Result format]
//   "FABLE-XXXXXXXX-KEY"   (e.g. "FABLE-4189E2E0-KEY")
//
//     "FABLE-"    : project prefix
//     "XXXXXXXX"  : CRC32 of the eFuse MAC (BT MAC) → unique per device
//     "-KEY"      : marks the HID keyboard service (icon in the iPhone BT menu)
//
// [Deterministic]
//   The same ESP32-S3 chip always gets the same name, whenever it boots,
//   because the eFuse cannot be changed after factory programming.
//
// [Link to Phase 2]
//   wifi_config also calls this function when making the default SSID
//   and just strips the "-KEY" suffix. As a result BLE and Wi-Fi share
//   the same identifier.
//
// [Arguments]
//   buf : buffer receiving the result string (at least 20 bytes recommended)
//   len : buffer size (passed straight to snprintf)
void     utils_make_device_name(char* buf, size_t len);


// ── Diagnostics / logging ───────────────────────────────────────────

// Prints chip ID, CPU frequency, flash size, free heap, IDF version, BT MAC.
// Called from setup() right after boot, it leaves the device's hardware
// profile on the first page of the log, which helps when debugging.
void     utils_print_sysinfo();

// Boot banner — shows project name/version/device name in Unicode box
// characters. The terminal must support UTF-8 or it will be garbled.
// Call at the very start of setup().
void     utils_print_banner();

// Time elapsed since boot (seconds).
// Based on millis(); the uint32_t wrap-around (about 49 days) is covered
// by config.h's AUTO_REBOOT_SEC (10 days), so it is never a problem.
uint32_t utils_uptime_sec();
