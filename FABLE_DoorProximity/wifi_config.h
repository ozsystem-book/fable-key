#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  wifi_config.h — Wi-Fi AP settings management
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Role of this module]
 *    Persists the Wi-Fi AP's SSID, password, channel and stealth flag
 *    in NVS and lets them be read and changed at run time. Its job is to
 *    keep values the user changed in the web UI or USB CLI across reboots.
 *
 *  [Why separate NVS namespaces]
 *    "fable_dp"   — BLE device list, door settings
 *    "fable_wifi" — Wi-Fi AP settings (managed by this module)
 *
 *    The split makes a two-level factory reset possible:
 *      - BLE only reset : delete fable_dp + NimBLE bonds, keep Wi-Fi
 *      - Full reset     : delete every namespace
 *    The "router model" philosophy — network settings the user has set
 *    once are expected to stay until a factory reset.
 *
 *  [Defaults]
 *    SSID     = "FABLE-<8-digit MAC CRC32>" (e.g. FABLE-4189E2E0)
 *    Password = "1234567890"
 *    Channel  = 6
 *    Hidden   = false
 *
 *    On first boot, if NVS is empty, these defaults are applied and saved.
 *    Once the user changes them, the new values are kept (router model).
 *
 *  [Bounds checks]
 *    - SSID     : 1-32 bytes (Wi-Fi standard), valid UTF-8, no control characters
 *    - Password : 8-63 bytes (WPA2-PSK standard)
 *    - Channel  : 1-13 (Korea)
 *    - Hidden   : 0 or 1
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>

// NVS keys
#define NVS_NS_WIFI         "fable_wifi"
#define NVS_KEY_WIFI_SSID   "ssid"
#define NVS_KEY_WIFI_PW     "password"
#define NVS_KEY_WIFI_CH     "channel"
#define NVS_KEY_WIFI_HIDE   "hidden"

// Bounds
#define WIFI_SSID_MIN        1
#define WIFI_SSID_MAX        32
#define WIFI_PW_MIN          8
#define WIFI_PW_MAX          63
#define WIFI_CH_MIN          1
#define WIFI_CH_MAX          13


// ═══════════════════════════════════════════════════════════
//  Wi-Fi settings struct
// ═══════════════════════════════════════════════════════════
// Each field is loaded from NVS and written back to NVS immediately when
// changed from the web or CLI. A reboot is needed for the change to reach
// the running AP (some WiFi.softAP parameters cannot change at run time).
struct WifiConfig {
    char     ssid[WIFI_SSID_MAX + 1];   // includes the null terminator
    char     password[WIFI_PW_MAX + 1]; // includes the null terminator
    uint8_t  channel;                    // 1-13
    uint8_t  hidden;                     // 0=visible, 1=stealth
};


// ═══════════════════════════════════════════════════════════
//  Public API
// ═══════════════════════════════════════════════════════════

// Initialise: load settings from NVS; on first boot save the defaults.
// Must be called just before Wi-Fi starts in setup().
// wifi_portal_init() already calls this function internally, so no
// separate call is needed in the .ino.
void wifi_config_init();

// Return (a copy of) the settings currently loaded in memory.
// Served from RAM without re-reading NVS → fast.
WifiConfig wifi_config_get();

// Save the whole configuration (with validation).
// Returns: true = saved, false = validation failed
//   (checking each field with wifi_config_validate_* first is recommended)
bool wifi_config_save(const WifiConfig& cfg);

// Delete NVS → defaults are restored on reboot
void wifi_config_reset();

// ── Per-field validation (for web API error messages) ─────────
bool wifi_config_validate_ssid(const char* s, const char** err_msg);
bool wifi_config_validate_password(const char* s, const char** err_msg);
bool wifi_config_validate_channel(int ch, const char** err_msg);

// ── Default generation (based on the MAC CRC32) ───────────────────────────
// The same hardware always generates the same default SSID → predictable.
void wifi_config_make_default_ssid(char* out, size_t out_size);
