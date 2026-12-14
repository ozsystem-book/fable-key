#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  serial_cli.h — command-line interface over USB serial
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Role of this module]
 *    Lets you operate the device from a serial terminal while it is
 *    connected to a PC by USB cable: list registered devices, open the
 *    door manually, enter pairing mode, factory reset, manage the Wi-Fi
 *    AP settings and so on.
 *
 *  [Why USB serial only — why BLE NUS was dropped]
 *    The early version (v1.x) also accepted commands from a phone app
 *    over BLE NUS (Nordic UART Service). But:
 *      - A device installed at the front door is not kept connected to a PC
 *      - With advertising normally off, NUS cannot be reached
 *      - Setup and maintenance only happen when an installer/developer
 *        visits with a PC
 *    → Simplified to USB only. Since the interface needs physical access,
 *      there is no separate password either (it relies on physical security).
 *
 *  [Commands]
 *    Devices      : list, irk, del, rename, rssi
 *    System state : status, timeout, ver, loglevel
 *    Actions      : unlock, pair, factory, reboot
 *    Wi-Fi        : wifi
 *    Help         : help
 *
 *  [Abbreviations]
 *    ll = loglevel     ls = list
 *    rb = reboot       ul = unlock       pr = pair
 *
 *  [Command logic shared with the web UI]
 *    Commands typed in the captive portal's CLI tab enter through
 *    serial_cli_exec_from_web() and reuse the existing dispatcher as is.
 *    The USB CLI and the web CLI share exactly the same command set, so
 *    maintenance happens in one place — a model case of
 *    "implement once, two interfaces".
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>


// ── Public API ─────────────────────────────────────────────

// Initialise (call once from setup).
// Assumes Serial is already open; only prepares the input buffer.
void serial_cli_init();

// Call periodically from loop() (polls Serial input).
// Reads and buffers one character at a time, running the command on Enter.
void serial_cli_task();


// ═══════════════════════════════════════════════════════════
//  [Phase 2] Web CLI echo entry point
// ═══════════════════════════════════════════════════════════
//
// Public API that handles commands typed in the captive portal's CLI tab.
// It reuses the internal dispatcher but redirects the response output to
// fable_log(), so it mixes naturally into the SSE log stream.
//
// [Sequence]
//   1. Switch the output function pointer to "web mode"
//   2. Run the existing dispatch logic unchanged
//   3. Restore the output function pointer when the command ends
//
// [Thread safety]
//   Calling context: wifi_portal's HTTP handler (Core 1 loop task)
//   serial_cli_task() also runs on Core 1 → never runs concurrently.
//
// [Returns]
//   Nothing. The response is delivered asynchronously through the log
//   stream and can be watched live in the web UI's Log tab.
void serial_cli_exec_from_web(const char* line);
