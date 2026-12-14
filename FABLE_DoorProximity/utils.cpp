/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  utils.cpp — utility functions (implementation)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 *
 *  Target : ESP-IDF 5.x compatible (Arduino-ESP32 3.3.x)
 * ════════════════════════════════════════════════════════════════
 *
 *  [How the WDT (watchdog timer) works]
 *    The WDT is a hardware timer independent of the CPU. If
 *    `esp_task_wdt_reset()` is not called before the set time passes, the
 *    WDT raises a panic and forces the system to reboot.
 *
 *    As an analogy: an hourglass whose alarm you must keep switching off to
 *    say "still awake". When the alarm goes off, the hardware concludes "you have stopped".
 *
 *    This project's main loop runs every 100 ms and the WDT timeout is 30 s.
 *    So if a single pass of loop() does not finish within 30 s, the device reboots.
 *    A safety net that recovers automatically from most hang/deadlock situations.
 *
 *  [Why use CRC32 to shorten the MAC]
 *    The ESP32's eFuse MAC is 48 bits (6 bytes), too long to put as is into
 *    a name meant for users.
 *    Shortened with CRC32 it becomes 32 bits (4 bytes, 8 hex digits) —
 *    short, yet the chance of two different MACs sharing a CRC is very low,
 *    so it stays practically unique (collisions only matter at the scale of
 *    billions of units).
 *
 *    Example result:
 *      MAC  = 60:57:C8:43:53:92
 *      CRC  = 0x4189E2E0
 *      name = "FABLE-4189E2E0-KEY" (BLE)
 *             "FABLE-4189E2E0"     (Wi-Fi SSID, "-KEY" removed)
 * ════════════════════════════════════════════════════════════════
 */
#include "utils.h"
#include <esp_task_wdt.h>
#include <esp_system.h>
#include <esp_efuse.h>        // esp_efuse_mac_get_default

// Boot time (reference point for uptime).
// Recorded in utils_init(); uptime is then the difference from millis().
static uint32_t s_boot_ms = 0;


// ═══════════════════════════════════════════════════════════
//  WDT management
// ═══════════════════════════════════════════════════════════

// Initialise the WDT.
//
// [API differences between ESP-IDF versions]
//   Arduino-ESP32 3.x is based on ESP-IDF 5.x, whose signature differs from
//   the old 4.x API. Branch at compile time for compatibility with old versions:
//     - 5.x : options passed in a struct (esp_task_wdt_config_t)
//     - 4.x : a simple two-argument function (timeout, panic flag)
//
// [Avoiding a clash with the Arduino runtime]
//   Arduino-ESP32 has already initialised a default WDT on entering setup().
//   Calling esp_task_wdt_init() again gives an "already initialized" error.
//   Instead, reconfigure changes only the existing WDT's timeout to our value.
void utils_init() {
    s_boot_ms = millis();

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    // ESP-IDF 5.x style: settings passed in a struct
    esp_task_wdt_config_t wdt_cfg = {
        .timeout_ms     = WDT_TIMEOUT_SEC * 1000,
        .idle_core_mask = 0,       // no particular core excluded (watch every core)
        .trigger_panic  = true,    // panic on expiry → triggers an automatic reboot
    };
    esp_task_wdt_reconfigure(&wdt_cfg);
#else
    // ESP-IDF 4.x style
    esp_task_wdt_init(WDT_TIMEOUT_SEC, true);
#endif

    // Add the current task (the Arduino task running the main loop) to the WDT watch list.
    // NULL = "myself".
    esp_task_wdt_add(NULL);
    DBG("[UTILS] WDT enabled (%ds)\n", WDT_TIMEOUT_SEC);
}

// Tell the WDT "still alive".
// Must be called from loop() at least every WDT_TIMEOUT_SEC.
// Any moment it is missed is a clue that the path has a hang.
void utils_wdt_reset() {
    esp_task_wdt_reset();
}


// ═══════════════════════════════════════════════════════════
//  Safe restart
// ═══════════════════════════════════════════════════════════

// A wrapper that guarantees the log is flushed just before restarting.
//
// [Why 300 ms]
//   The log_queue module sends logs to Serial through an asynchronous
//   queue, so calling ESP.restart() at once could reboot before the last
//   message has left the Serial buffer.
//   300 ms is enough time for the few dozen lines in the queue to drain
//   over 115200 bps Serial.
//
// [Caution]
//   This function does not return. Do not write code after the call.
void utils_reboot(const char* reason) {
    DBG("\n[UTILS] Rebooting... reason: %s\n\n", reason);
    delay(300);     // guarantees the asynchronous log queue is flushed
    ESP.restart();  // hardware reset here → starts again from setup()
}


// ═══════════════════════════════════════════════════════════
//  CRC32
// ═══════════════════════════════════════════════════════════

// Standard CRC-32/MPEG-2.
//   initial value : 0xFFFFFFFF
//   polynomial    : 0x04C11DB7 (big-endian, MSB first)
//   final XOR     : 0xFFFFFFFF
//
// [Why this variant]
//   Unlike the IEEE 802.3 Ethernet FCS (a bit-reversed variant), the MPEG-2
//   family is a plain MSB-first shift, so the code is short and easy to follow.
//   Suits simple identifiers that need no cryptographic quality.
//
// [Performance]
//   Hashing a 6-byte MAC takes a few microseconds; no real-time burden.
uint32_t utils_get_crc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFF;
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint32_t)data[i] << 24;        // feed the data into the top byte
        for (int j = 0; j < 8; j++) {           // 1 byte = 8 bits
            if (crc & 0x80000000) crc = (crc << 1) ^ 0x04C11DB7;
            else                  crc <<= 1;
        }
    }
    return crc ^ 0xFFFFFFFF;   // finish with the final XOR
}


// ═══════════════════════════════════════════════════════════
//  BLE device name
// ═══════════════════════════════════════════════════════════

// Deterministically generates the BLE device name from the ESP32's eFuse MAC.
//
// [What the eFuse MAC is]
//   A unique 48-bit identifier Espressif burns into each chip at the factory.
//   It cannot change, so a name built from it stays the same for the
//   hardware's whole life. Re-flashing the firmware gives the same name.
//
// [Why the "-KEY" suffix]
//   The iPhone's Bluetooth settings show each device with an icon for its kind.
//   This project advertises the HID keyboard service (UUID 0x1812), so the
//   iPhone shows it with a "keyboard" icon.
//   Adding "-KEY" to the name lets the user see intuitively in the BT menu
//   that "this is a device that connects like a keyboard".
//
// [Shared with the Wi-Fi SSID]
//   wifi_config's `wifi_config_make_default_ssid()` calls this function and
//   strips just "-KEY" to use as the Wi-Fi SSID.
//   → BLE "FABLE-4189E2E0-KEY" and Wi-Fi "FABLE-4189E2E0" share the same
//     identifier → the user recognises the same device at a glance.
//
// [Arguments]
//   buf : buffer for the result (at least 20 bytes recommended; snprintf handles the limit)
//   len : buffer size (including the null terminator)
void utils_make_device_name(char* buf, size_t len) {
    // The eFuse MAC is returned as 64 bits, but only the low 48 bits (6 bytes) are valid.
    uint8_t mac[6];
    uint64_t chipid = ESP.getEfuseMac();
    mac[0] = (chipid >> 0)  & 0xFF;
    mac[1] = (chipid >> 8)  & 0xFF;
    mac[2] = (chipid >> 16) & 0xFF;
    mac[3] = (chipid >> 24) & 0xFF;
    mac[4] = (chipid >> 32) & 0xFF;
    mac[5] = (chipid >> 40) & 0xFF;

    // 6-byte MAC → 4-byte CRC → 8-digit hex string
    uint32_t crc = utils_get_crc32(mac, 6);
    snprintf(buf, len, "%s-%08X-KEY", DEVICE_NAME_PREFIX, crc);
}


// ═══════════════════════════════════════════════════════════
//  System diagnostics / boot banner
// ═══════════════════════════════════════════════════════════

// Time elapsed since boot (in seconds).
//
// [About wrap-around]
//   millis() is a uint32_t, so it wraps to 0 after about 49.7 days.
//   This project reboots itself every AUTO_REBOOT_SEC (default 10 days),
//   so it never lives long enough to wrap → safe.
uint32_t utils_uptime_sec() {
    return (millis() - s_boot_ms) / 1000UL;
}

// Print hardware/firmware diagnostics.
// By convention it is called once right after boot so the profile stays on the log's first page.
//
// [Items printed]
//   Chip ID     : the whole eFuse (top 16 bits + low 32 bits)
//   CPU Freq    : current CPU frequency (usually 240 MHz)
//   Flash Size  : flash size (in KB)
//   Free Heap   : bytes of heap available right now
//   IDF Version : the ESP-IDF version string at compile time
//   BT MAC      : MAC of the BLE interface (same as the eFuse)
void utils_print_sysinfo() {
    uint64_t chipid = ESP.getEfuseMac();
    DBG("[SYS] Chip ID     : %04X%08X\n",
        (uint16_t)(chipid >> 32), (uint32_t)chipid);
    DBG("[SYS] CPU Freq    : %d MHz\n", ESP.getCpuFreqMHz());
    DBG("[SYS] Flash Size  : %d KB\n", ESP.getFlashChipSize() / 1024);
    DBG("[SYS] Free Heap   : %d bytes\n", ESP.getFreeHeap());
    DBG("[SYS] IDF Version : %s\n", esp_get_idf_version());
    DBG("[SYS] BT MAC      : %02X:%02X:%02X:%02X:%02X:%02X\n",
        (uint8_t)(chipid >> 0),  (uint8_t)(chipid >> 8),
        (uint8_t)(chipid >> 16), (uint8_t)(chipid >> 24),
        (uint8_t)(chipid >> 32), (uint8_t)(chipid >> 40));
}

// Print the boot banner — a visually distinct box in the terminal.
//
// [Caution] Uses Unicode box-drawing characters, so the terminal must
//        support UTF-8 or it will be garbled. Most modern serial monitors are fine.
//        If there is a problem, redirect DEBUG_SERIAL to another stream or
//        replace it with an ASCII-only banner.
//
// [Why printf directly]
//   This function is called at the very start of setup(), when log_queue may
//   not be initialised yet. So it writes with DEBUG_SERIAL.printf directly,
//   blocking, instead of the DBG macros.
void utils_print_banner() {
    char dev_name[40];
    utils_make_device_name(dev_name, sizeof(dev_name));

    DEBUG_SERIAL.printf("\n");
    DEBUG_SERIAL.printf("╔══════════════════════════════════════════╗\n");
    DEBUG_SERIAL.printf("║   FABLE Door Proximity v%-17s║\n", FW_VERSION);
    DEBUG_SERIAL.printf("║   BLE IRK-based Auto Door Control        ║\n");
    DEBUG_SERIAL.printf("╠══════════════════════════════════════════╣\n");
    DEBUG_SERIAL.printf("║   Compiled : %-28s║\n", FW_DATE);
    DEBUG_SERIAL.printf("║   Blog     : blog.naver.com/ozsys        ║\n");
    DEBUG_SERIAL.printf("║   Copyright(c) 2026 Woo Hyuk Joon        ║\n");
    DEBUG_SERIAL.printf("╠══════════════════════════════════════════╣\n");
    DEBUG_SERIAL.printf("║   BLE Name : %-28s║\n", dev_name);
    DEBUG_SERIAL.printf("╚══════════════════════════════════════════╝\n");
    DEBUG_SERIAL.printf("\n");
}
