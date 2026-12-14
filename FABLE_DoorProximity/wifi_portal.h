#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  wifi_portal.h — Wi-Fi AP + captive portal module
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Role of this module]
 *    Keeps a Wi-Fi AP running at all times while the BLE passive scan
 *    is active, and makes the browser pop up automatically through a
 *    captive portal so the device can be configured from a phone.
 *    A combination of DNS hijacking, HTTP on port 80 and a built-in web UI.
 *
 *  [Design principles]
 *    - Minimal intrusion into other modules: only one init and one loop
 *      call added to the .ino
 *    - Wi-Fi events are asynchronous — HTTP/DNS requests are polled in loop
 *    - The SSID shares the BLE name's CRC32 identifier → "FABLE-XXXXXXXX"
 *
 *  [Network spec]
 *    - Mode      : WIFI_AP (Soft-AP, Station mode OFF)
 *    - SSID      : FABLE-<8-digit MAC CRC32>
 *    - Password  : 1234567890 (WPA2-PSK, 10 digits — changeable, kept in NVS)
 *    - IP        : 192.168.4.1 (ESP32 default AP IP)
 *    - DNS       : DNS server for the captive portal (every domain → 192.168.4.1)
 *    - HTTP Port : 80
 *
 *  [How the captive portal works]
 *    When a phone joins the Wi-Fi network, the OS automatically requests
 *    URLs such as http://captive.apple.com or
 *    http://connectivitycheck.gstatic.com to check for internet access.
 *    By hijacking DNS so that every answer points to 192.168.4.1, the phone
 *    treats the network as having a "login page" and pops up a browser
 *    automatically. iPhone and Android behave the same way.
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>

// ═══════════════════════════════════════════════════════════
//  Public API
// ═══════════════════════════════════════════════════════════

// Initialise the Wi-Fi AP, DNS and HTTP servers. Call once from setup().
// Calling it before BLE initialisation is recommended (so the coex
// scheduler sees Wi-Fi first and BLE yields its duty).
void wifi_portal_init();

// Handle HTTP and DNS requests. Call on every pass of loop().
// Non-blocking (internally polls handleClient() / processNextRequest()).
void wifi_portal_task();

// Number of currently connected clients (0 to a maximum of 4).
uint8_t wifi_portal_client_count();
