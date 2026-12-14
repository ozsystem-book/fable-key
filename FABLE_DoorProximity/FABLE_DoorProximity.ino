/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  FABLE_DoorProximity.ino — main Arduino sketch
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  Blog    : https://blog.naver.com/ozsys/223024987084
 *  License : CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Project overview]
 *    A front-door control system that detects an iPhone / Apple Watch
 *    automatically over BLE. When a registered device comes near, it opens
 *    the door lock automatically so you can walk in without typing a code.
 *
 *  [Main features]
 *    • BLE passive scan + IRK-based automatic iPhone / Apple Watch identification
 *    • Automatic RSSI learning → distance decisions tuned to each installation
 *    • Up to 30 registered devices (persisted in NVS)
 *    • HID keyboard + Heart Rate Service pairing together (iPhone + Watch)
 *    • USB serial CLI (device management / diagnostics)
 *    • Wi-Fi AP + captive-portal web UI (settings / live log / web CLI)
 *    • Two-level factory reset (BLE only / everything)
 *
 *  [Core techniques]
 *    - BLE Passive Scan (NimBLE-Arduino 2.5.0)
 *    - iPhone / Apple Watch RPA → IRK resolution (based on AES-128)
 *    - Distance decisions based on automatic RSSI learning
 *    - Asynchronous logging on a FreeRTOS queue (dedicated task on Core 1)
 *    - NVS persistence (separate fable_dp / fable_wifi namespaces)
 *    - BLE + Wi-Fi coex duty tuning (SCAN_WINDOW = 30%)
 *
 *  [Hardware]
 *    - ESP32-S3 DevKitC-1 (built-in WS2812 on GPIO 48)
 *    - AQY212EH solid-state relay (150 Ω current limit, 5000 Vrms isolation)
 *
 *  [Library dependencies]
 *    - NimBLE-Arduino 2.5.0 (Library Manager)
 *    - Ticker             (built into ESP32 Arduino)
 *    - Preferences        (built into ESP32 Arduino)
 *    - WiFi / WebServer / DNSServer / ESPmDNS (built into ESP32 Arduino)
 *    - mbedtls            (built into ESP-IDF, for AES-128)
 *    - Adafruit NeoPixel  (optional, when using led_ctrl)
 *
 *  [Architecture overview]
 *
 *                  ┌─────────────┐
 *                  │   setup()   │  (once)
 *                  └──────┬──────┘
 *                         │  initialise every module (in dependency order)
 *                         ▼
 *                  ┌─────────────┐
 *                  │   loop()    │  (runs continuously on Core 1)
 *                  └──────┬──────┘
 *                         │
 *         ┌───────────────┼───────────────┬──────────────┐
 *         ▼               ▼               ▼              ▼
 *    do_led_loop    serial_cli_task   server_task   wifi_portal_task
 *    (LED blinking) (USB CLI input)   (BLE follow-up) (HTTP + DNS)
 *
 *    Separate tasks:
 *      - log_task       (Core 1)  dedicated to asynchronous log output
 *      - NimBLE host    (Core 0)  inside the BLE stack
 *      - WiFi driver    (Core 0)  inside the Wi-Fi stack
 *      - Ticker callback         jobs run every second
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include <Ticker.h>
#include <Preferences.h>

#include "config.h"
#include "utils.h"
#include "log_queue.h"
#include "sys_state.h"
#include "do_led.h"
#include "door_ctrl.h"
#include "device_registry.h"
#include "ble_scanner.h"
#include "ble_server.h"
#include "serial_cli.h"
#include "wifi_portal.h"   // WiFi AP + Captive Portal
#include "log_sse.h"       // web log viewer ring buffer


// ═══════════════════════════════════════════════════════════
//  Ticker (timer for jobs run every second)
// ═══════════════════════════════════════════════════════════
// The ESP32 Ticker wraps esp_timer. It is called from the esp_timer task,
// so it is an ordinary task context, not an ISR. Every API except delay() may be used.
Ticker g_tick_1sec;


// ═══════════════════════════════════════════════════════════
//  Main module internal state
// ═══════════════════════════════════════════════════════════
static uint32_t s_pairing_timer = 0;    // time elapsed in pairing mode (s)
static uint32_t s_reboot_timer  = 0;    // accumulated count for the automatic restart
static uint32_t s_longkey_timer = 0;    // learn-key long-press count
static bool     s_key_prev      = HIGH; // previous key state (for edge detection)


// For outside access: the CLI `pair` command uses it to reset the pairing timer
void pairing_timer_reset() { s_pairing_timer = 0; }


// ═══════════════════════════════════════════════════════════
//  1-second Ticker callback
// ═══════════════════════════════════════════════════════════

// [Execution context]
//   The ESP32 Ticker is called from the esp_timer task (not an ISR).
//   So ordinary APIs such as delay() and printf() may be used.
//
// [What is handled here]
//   1. Count down the door cooldown
//   2. The BLE scanner's near/miss timers
//   3. The 60 s pairing-mode timeout
//   4. The automatic reboot count (10 days)
//   5. Learn-key input detection (short/long)
void on_tick_1sec() {
    // ── 1) Count down the door cooldown ──────────────────────────────
    door_ctrl_tick();

    // ── 2) BLE scanner timers ───────────────────────
    // Increase/check miss_timer/loss_timer of slots in the Near state
    scanner_tick();

    // ── 3) Pairing-mode timeout ─────────────────────────
    // If nothing pairs within 60 s, reboot to return to normal
    if (g_pairing_mode) {
        s_pairing_timer++;
        if (s_pairing_timer >= PAIRING_TIMEOUT_SEC) {
            DBG("[MAIN] Pairing timeout → reboot\n");
            utils_reboot("pairing timeout");
        }
    }

    // ── 4) Automatic reboot count ──────────────────────────
    // A voluntary reboot every 10 days (guards against heap fragmentation and small leaks)
    s_reboot_timer++;
    if (s_reboot_timer >= AUTO_REBOOT_SEC) {
        DBG("[MAIN] Auto reboot (interval=%ds)\n", AUTO_REBOOT_SEC);
        utils_reboot("auto reboot");
    }

    // ── 5) Learn key (edge detection) ─────────────────
    bool key_cur = digitalRead(PAIRING_PIN);  // Active LOW

    if (key_cur == LOW) {
        // key held down → increase the count
        s_longkey_timer++;

        // held for 10 s or more → factory reset
        if (s_longkey_timer >= LONGKEY_SEC) {
            DBGE("[MAIN] Long key → factory reset\n");
            sys_event(EVT_FACTORY_RESET);
            registry_delete_all();
            NimBLEDevice::deleteAllBonds();
            utils_reboot("long key factory reset");
        }
    } else {
        // key released → short press detected (previous=LOW, now=HIGH, under 10 s)
        if (s_key_prev == LOW && s_longkey_timer < LONGKEY_SEC) {
            // ignore if already pairing or a BT connection exists
            if (!g_pairing_mode && !g_device_connected) {
                DBGE("[MAIN] Short key → Pairing Mode\n");
                s_pairing_timer = 0;
                g_pairing_mode  = true;
                server_set_pairing_mode(true);
                sys_event(EVT_PAIRING_START);
                DBGE("[MAIN] Pairing Mode ON (timeout=%ds)\n", PAIRING_TIMEOUT_SEC);
            }
        }
        s_longkey_timer = 0;
    }

    // store the current state for edge detection
    s_key_prev = key_cur;
}


// ═══════════════════════════════════════════════════════════
//  setup() — runs once at boot
// ═══════════════════════════════════════════════════════════

// [Why this initialisation order]
//   From least dependent to most dependent. In particular:
//   1. Serial + logging first (later modules use the log)
//   2. NVS (device_registry) before BLE (the BLE server uses the device list)
//   3. Ticker last of all (periodic work starts once every module is ready)
void setup() {
    // ── 0) Serial ─────────────────────────────────
    Serial.begin(DEBUG_BAUD);

    // Wait for USB CDC to reconnect (up to 3 s)
    // Passes at once if a PC serial monitor is open;
    // otherwise carries on after 3 s (no delay when deployed on site)
    uint32_t t = millis();
    while (!Serial && (millis() - t < 3000)) {
        delay(10);
    }
    delay(100);  // time for Serial to settle
  
    utils_print_banner();     // boot banner

    // ── 1) WDT ───────────────────────────────────
    utils_init();

    // ── 2) Start the log system (queue + task) ──────────────
    // From here on the DBG macros can use the asynchronous log
    log_init();

    // [Phase 2, step D] Initialise the web log viewer's ring buffer
    // Called after log_init() — the buffer must be ready before log_task starts pushing
    log_sse_init();

    utils_print_sysinfo();    // system information

    // ── 3) GPIO ──────────────────────────────────
    pinMode(PAIRING_PIN, INPUT_PULLUP);   // learn key (internal pull-up)
    do_led_init();                         // WS2812B LED
    door_ctrl_init();                      // relay GPIO

    // ── 4) Load the device list from NVS ───────────────────────
    registry_init();
    registry_print_all();

    // ── 5) Restore the saved door timeout ─────────────────────
    // Use it if it was changed with the CLI timeout command
    {
        Preferences p;
        p.begin(NVS_NAMESPACE, true);  // true = read-only
        uint32_t saved = p.getUInt(NVS_KEY_TIMEOUT, DOOR_RETRY_TIMEOUT);
        p.end();
        door_ctrl_set_timeout((uint8_t)saved);
    }

    // ── 6) WiFi AP + Captive Portal ─────────────────────
    // [Order matters] Start the Wi-Fi AP before BLE.
    //
    // Why: the ESP32's BLE/Wi-Fi coex scheduler allocates time slots based
    //      on "the stack initialised first". The stack that comes up later
    //      becomes the one that has to yield.
    //
    //      In the opposite order (BLE first → Wi-Fi later), BLE occupies the
    //      channel almost constantly and the iPhone's WPA2 4-way handshake
    //      (which needs tens to hundreds of ms of continuous exchange) is cut
    //      off and fails ("Unable to join" + nothing at all in the Serial log).
    //
    //      Bringing Wi-Fi up first makes coex schedule Wi-Fi events first,
    //      so the WPA2 handshake completes reliably.
    wifi_portal_init();

    // ── 7) Make the BLE device name + initialise the server ────────────────
    // The name has the form "FABLE-XXXXXXXX-KEY" (based on the MAC CRC32)
    char dev_name[40];
    utils_make_device_name(dev_name, sizeof(dev_name));
    DBGE("[MAIN] BLE Name: %s\n", dev_name);

    server_init(dev_name);    // builds the HID service, initialises advertising

    // ── 8) Start the BLE scanner ──────────────────────────────
    scanner_init();           // starts an endless passive scan

    // ── 8-b) USB Serial CLI ─────────────────────────────
    serial_cli_init();

    // ── 9) Start the 1-second Ticker ──────────────────────────────
    g_tick_1sec.attach(1.0f, on_tick_1sec);

    // ── 10) Visual notice that boot is complete ──────────────────────
    // Green LED blinks twice (1.2 s blocking)
    do_led_post("0,15,0,1200,blink,300");
    delay(1200);

    sys_init();  // enter SYS_IDLE (slow green blink)

    DBGE("[MAIN] Setup complete. Scanning...\n");
}


// ═══════════════════════════════════════════════════════════
//  loop() — repeats forever
// ═══════════════════════════════════════════════════════════

// [Role of loop]
//   Only "polling-style" modules are called here. The actual work is done
//   by each module on its own.
//
//   The main activity happens elsewhere:
//   - BLE scan callback → NimBLE internal task
//   - BLE connection events → NimBLE internal task
//   - jobs every second → Ticker callback (esp_timer task)
//   - log output → log_task (Core 1)
//
// [Why the WDT reset matters]
//   Leave out utils_wdt_reset() and the device reboots after 30 s.
//   Make sure the body of loop never blocks for 30 s or more!
void loop() {
    utils_wdt_reset();     // "I'm alive" signal

    // LED blink timing (millis-based, non-blocking)
    do_led_loop();

    // USB serial CLI input (polls Serial.available)
    serial_cli_task();

    // Resume the BLE scan (returns internally while a BT connection exists)
    scanner_start();

    // Disconnects/reboots scheduled by the BLE server callbacks
    server_task();

    // Wi-Fi captive portal — polls HTTP + DNS requests (non-blocking)
    wifi_portal_task();

    delay(100);  // one pass every 100 ms (yields the CPU)
}
