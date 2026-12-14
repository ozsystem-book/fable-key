/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  serial_cli.cpp — CLI over USB serial (implementation)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [Design pattern — command table + dispatcher]
 *    Each command has its own function, and a command table stores the
 *    "string → function pointer" mapping. New commands are easy to add and it reads well.
 *
 *  [Input handling — line editor]
 *    Polls Serial.available() and accumulates one character at a time in s_buf[].
 *    Backspace deletes a character. On Enter the completed line is dispatched.
 *
 *  [Output strategy — CLI replies respond immediately]
 *    Ordinary logs go out asynchronously through the FreeRTOS queue, but CLI
 *    replies must react to user input at once, so they call Serial.print
 *    directly (cli_send / cli_sendf).
 *
 *  [Detecting the first input]
 *    Rather than dumping a banner right after USB connects, the banner and
 *    prompt appear when the user first presses a key, so the normal log stream is not disturbed.
 *
 *  [Output redirection for the web CLI]
 *    When serial_cli_exec_from_web() is called, the module's internal output
 *    function pointer switches to "web mode". In this state cli_send /
 *    cli_sendf go to fable_log() instead of Serial and are echoed to the
 *    web UI through the SSE log stream. It is restored when the command ends,
 *    so USB CLI behaviour is unaffected.
 *
 *  [The wifi command group]
 *    Subcommands sit under the single `wifi` command so the Wi-Fi AP
 *    settings can be fully controlled from the CLI. Calls the wifi_config
 *    module's API directly. See the cmd_wifi() comment for the full syntax.
 * ════════════════════════════════════════════════════════════════
 */
#include "serial_cli.h"
#include "config.h"
#include "device_registry.h"
#include "ble_server.h"
#include "door_ctrl.h"
#include "utils.h"
#include "sys_state.h"
#include "wifi_config.h"   // for the wifi command
#include <NimBLEDevice.h>
#include <Preferences.h>


// ═══════════════════════════════════════════════════════════
//  Global log level (declared extern in config.h, defined here)
// ═══════════════════════════════════════════════════════════
uint8_t g_fable_log_level = LOG_LEVEL_DEFAULT;


// ═══════════════════════════════════════════════════════════
//  Command table
// ═══════════════════════════════════════════════════════════

// Signature of each command handler. args is the rest of the string after the command name.
// e.g. "rename 0 MyiPhone" → args = "0 MyiPhone"
typedef void (*CliFunc)(const char* args);

struct CliCommand {
    const char* cmd;   // command string
    CliFunc     func;  // handler function
    const char* help;  // help text (shown by the help command)
};


// Forward declarations of the command functions (implemented below)
static void cmd_list    (const char* args);
static void cmd_irk     (const char* args);
static void cmd_del     (const char* args);
static void cmd_rename  (const char* args);
static void cmd_rssi    (const char* args);
static void cmd_status  (const char* args);
static void cmd_timeout (const char* args);
static void cmd_unlock  (const char* args);
static void cmd_pair    (const char* args);
static void cmd_factory (const char* args);
static void cmd_reboot  (const char* args);
static void cmd_ver     (const char* args);
static void cmd_help    (const char* args);
static void cmd_loglevel(const char* args);
static void cmd_wifi    (const char* args);  // [Phase 2, step F]


// The command table itself
// Ends with {nullptr, nullptr, nullptr}
static const CliCommand s_commands[] = {
    { "list",     cmd_list,     "list registered devices" },
    { "irk",      cmd_irk,      "irk <idx> — print the whole IRK (debug)" },
    { "del",      cmd_del,      "del <idx> | del all" },
    { "rename",   cmd_rename,   "rename <idx> <new_name> — rename a device" },
    { "rssi",     cmd_rssi,     "rssi <idx> [value]" },
    { "status",   cmd_status,   "system status" },
    { "timeout",  cmd_timeout,  "timeout <sec>" },
    { "unlock",   cmd_unlock,   "open the door manually" },
    { "pair",     cmd_pair,     "enter pairing mode (short: pr)" },
    { "factory",  cmd_factory,  "factory confirm — full reset" },
    { "reboot",   cmd_reboot,   "restart the device (short: rb)" },
    { "loglevel", cmd_loglevel, "loglevel [0-5] (short: ll)" },
    { "wifi",     cmd_wifi,     "wifi [show pw|ssid <s>|pw <s>|channel <N>|stealth on|off|reset]" },
    { "ver",      cmd_ver,      "firmware version" },
    { "help",     cmd_help,     "command list" },
    { nullptr, nullptr, nullptr }
};


// ═══════════════════════════════════════════════════════════
//  Input buffer state
// ═══════════════════════════════════════════════════════════
static bool   s_active   = false;   // true once the first input is seen
static char   s_buf[128] = {0};     // input line buffer
static size_t s_len      = 0;       // current input length


// ═══════════════════════════════════════════════════════════
//  CLI reply output helpers
// ═══════════════════════════════════════════════════════════
//  CLI reply output helpers
// ═══════════════════════════════════════════════════════════
// Ordinary logs go to the queue through fable_log(), but CLI replies
// need to be immediate, so they call Serial.print directly.
//
// [Phase 2, step E] Web mode support
//   Output of commands called from the web is redirected to fable_log()
//   instead of Serial, so it mixes into the SSE log stream. Switched by the
//   s_web_mode flag. fable_log() also triggers log_sse_push, so it reaches the web automatically.
static bool s_web_mode = false;

static void cli_send(const char* msg) {
    if (s_web_mode) {
        // Web mode: via fable_log → reaches both Serial and SSE
        // Keep \r\n if the original has it, otherwise add \n
        size_t len = strlen(msg);
        if (len > 0 && msg[len-1] != '\n') {
            fable_log("%s\n", msg);
        } else {
            fable_log("%s", msg);
        }
    } else {
        Serial.print(msg);
    }
}

static void cli_sendf(const char* fmt, ...) {
    char buf[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (s_web_mode) {
        size_t len = strlen(buf);
        if (len > 0 && buf[len-1] != '\n') {
            fable_log("%s\n", buf);
        } else {
            fable_log("%s", buf);
        }
    } else {
        Serial.print(buf);
    }
}


// ═══════════════════════════════════════════════════════════
//  Command dispatcher (string → function pointer call)
// ═══════════════════════════════════════════════════════════
static void dispatch_command(const char* line) {
    if (!line || !*line) return;

    // Copy into a local buffer to preserve the original (strtok modifies it)
    char cmd_buf[128];
    strncpy(cmd_buf, line, sizeof(cmd_buf) - 1);
    cmd_buf[sizeof(cmd_buf) - 1] = '\0';

    // Up to the first space = command, the rest = arguments
    char* cmd  = strtok(cmd_buf, " ");
    char* args = strtok(nullptr, "");       // second call with an empty delimiter = everything left
    if (!cmd) return;
    if (!args) args = (char*)"";

    // Abbreviations (replace the 2-letter short form with the full name)
    if      (strcmp(cmd, "ll") == 0) cmd = (char*)"loglevel";
    else if (strcmp(cmd, "ls") == 0) cmd = (char*)"list";
    else if (strcmp(cmd, "rb") == 0) cmd = (char*)"reboot";
    else if (strcmp(cmd, "ul") == 0) cmd = (char*)"unlock";
    else if (strcmp(cmd, "pr") == 0) cmd = (char*)"pair";

    // Linear search of the table (fast enough for 14 commands)
    for (int i = 0; s_commands[i].cmd; i++) {
        if (strcmp(cmd, s_commands[i].cmd) == 0) {
            s_commands[i].func(args);
            return;
        }
    }
    cli_sendf("Unknown command: '%s'. Type 'help'.\r\n", cmd);
}


// ═══════════════════════════════════════════════════════════
//  Initialisation / input loop
// ═══════════════════════════════════════════════════════════
void serial_cli_init() {
    // Initial work such as restoring from NVS is done in the .ino's setup()
    DBG("[CLI] Serial CLI init OK\n");
}

// Called on every pass of loop().
// Processes the characters in the Serial buffer one at a time, non-blocking.
void serial_cli_task() {
    while (Serial.available()) {
        char c = (char)Serial.read();

        // ── First input detection ──────────────────────────────────
        // When the first character arrives after boot, show the banner + prompt
        if (!s_active) {
            s_active = true;
            Serial.print("\r\n[USB] FABLE-DP v" FW_VERSION
                         " (USB Serial CLI)\r\nFABLE-DP > ");
            s_len = 0;
            memset(s_buf, 0, sizeof(s_buf));

            // If the first character is not Enter, buffer it and echo it on screen
            if (c != '\r' && c != '\n') {
                Serial.write(c);
                if (s_len < sizeof(s_buf) - 1)
                    s_buf[s_len++] = c;
            }
            continue;
        }

        // ── Enter: run the command ──────────────────────────────
        if (c == '\r' || c == '\n') {
            Serial.print("\r\n");
            s_buf[s_len] = '\0';

            if (s_len > 0) dispatch_command(s_buf);

            // reset the buffer for the next command
            s_len = 0;
            memset(s_buf, 0, sizeof(s_buf));
            cli_send("\r\nFABLE-DP > ");
        }
        // ── Backspace: delete one character ─────────────────────
        else if (c == '\b' || c == 0x7F) {
            if (s_len > 0) {
                s_len--;
                Serial.print("\b \b");   // cursor back, space, cursor back
            }
        }
        // ── Ordinary character: add to the buffer + echo ────────────────
        else {
            if (s_len < sizeof(s_buf) - 1) {
                s_buf[s_len++] = c;
                Serial.write(c);
            }
        }
    }
}


// ═══════════════════════════════════════════════════════════
//  Command implementations
// ═══════════════════════════════════════════════════════════

// ── loglevel [0-5] : adjust the log level ──────────────────────
static void cmd_loglevel(const char* args) {
    const char* names[] = {"none", "error", "info", "debug", "verbose", "all"};
    if (strlen(args) == 0) {
        // no argument: show the current value
        cli_sendf("Current log level: %d (%s)\r\n",
                  g_fable_log_level,
                  g_fable_log_level <= 5 ? names[g_fable_log_level] : "?");
        cli_send("  0=none  1=error  2=info  3=debug  4=verbose  5=all(incl. NON-RPA)\r\n");
        return;
    }
    int lv = atoi(args);
    if (lv < 0 || lv > 5) {
        cli_send("Range: 0-5\r\n");
        return;
    }
    g_fable_log_level = (uint8_t)lv;
    cli_sendf("Log level → %d (%s)\r\n", lv, names[lv]);
}

// ── irk <idx> : print every IRK byte (for debugging) ──────────
static void cmd_irk(const char* args) {
    int idx = atoi(args);
    if (idx < 0 || idx >= MAX_DEVICE_NUM ||
        g_devices[idx].valid != 0xFF) {
        cli_send("Invalid slot.\r\n");
        return;
    }
    cli_sendf("\r\n[%02d] IRK (16 bytes, little-endian):\r\n", idx);
    for (int i = 0; i < 16; i++) {
        cli_sendf("%02X ", g_devices[idx].irk[i]);
        if (i == 7) cli_send("\r\n");   // line break every 8 bytes
    }
    cli_send("\r\n");
    // Identity address (little-endian → printed in reverse)
    cli_sendf("ID Addr: %02X:%02X:%02X:%02X:%02X:%02X\r\n",
              g_devices[idx].id_addr[5], g_devices[idx].id_addr[4],
              g_devices[idx].id_addr[3], g_devices[idx].id_addr[2],
              g_devices[idx].id_addr[1], g_devices[idx].id_addr[0]);
    cli_sendf("RSSI threshold: %d dBm\r\n", g_devices[idx].rssi_threshold);
    cli_sendf("Label: %s\r\n", g_devices[idx].label);
}

// ── list : registered device list (the most used command) ──────────
static void cmd_list(const char* args) {
    cli_sendf("\r\n── Device List (%d/%d) ──\r\n",
              g_valid_count, MAX_DEVICE_NUM);

    bool any = false;
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) continue;
        any = true;

        // Two-line format: name highlighted + indented details
        cli_sendf("[%02d] %s\r\n", i, g_devices[i].label);

        // If the RSSI threshold == 0, show "learning"
        if (g_devices[i].rssi_threshold == 0) {
            cli_sendf("     IRK:%02X%02X..%02X%02X  RSSI:learning..  Near:%d\r\n",
                      g_devices[i].irk[0], g_devices[i].irk[1],
                      g_devices[i].irk[14], g_devices[i].irk[15],
                      g_states[i].near);
        } else {
            cli_sendf("     IRK:%02X%02X..%02X%02X  RSSI:%3ddBm  Near:%d\r\n",
                      g_devices[i].irk[0], g_devices[i].irk[1],
                      g_devices[i].irk[14], g_devices[i].irk[15],
                      g_devices[i].rssi_threshold,
                      g_states[i].near);
        }
    }
    if (!any) cli_send("(empty)\r\n");
}

// ── del <idx> / del all : delete devices ──────────────────────
static void cmd_del(const char* args) {
    if (strcmp(args, "all") == 0) {
        registry_delete_all();            // this function reboots (does not return)
        NimBLEDevice::deleteAllBonds();
        cli_send("All devices deleted.\r\n");
    } else {
        int idx = atoi(args);
        if (idx < 0 || idx >= MAX_DEVICE_NUM) {
            cli_send("Invalid index.\r\n");
            return;
        }
        if (registry_delete((uint8_t)idx))
            cli_sendf("Slot %d deleted.\r\n", idx);
        else
            cli_sendf("Slot %d is empty.\r\n", idx);
    }
}

// ── rename <idx> <name> : change a device label ──────────────
// Supports Hangul (UTF-8). Names may contain spaces.
static void cmd_rename(const char* args) {
    if (!args || !*args) {
        cli_send("Usage: rename <idx> <new_name>\r\n");
        return;
    }

    // Split idx and name at the first space
    const char* space = strchr(args, ' ');
    if (!space) {
        cli_send("Usage: rename <idx> <new_name>\r\n");
        return;
    }

    int idx = atoi(args);
    if (idx < 0 || idx >= MAX_DEVICE_NUM ||
        g_devices[idx].valid != 0xFF) {
        cli_send("Invalid slot.\r\n");
        return;
    }

    // Skip spaces to find where the actual name starts
    const char* new_name = space + 1;
    while (*new_name == ' ') new_name++;
    if (!*new_name) {
        cli_send("Name cannot be empty.\r\n");
        return;
    }

    if (registry_set_label((uint8_t)idx, new_name))
        cli_sendf("Slot %d renamed to '%s'\r\n", idx, g_devices[idx].label);
    else
        cli_send("Rename failed.\r\n");
}

// ── rssi <idx> [value] : show/set the RSSI threshold ──────────
// Without a value shows the current one; with a value sets it manually
static void cmd_rssi(const char* args) {
    char buf[32];
    strncpy(buf, args, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char* idx_s = strtok(buf, " ");
    char* val_s = strtok(nullptr, "");

    if (!idx_s) {
        cli_send("Usage: rssi <idx> [value]\r\n");
        return;
    }

    int idx = atoi(idx_s);
    if (idx < 0 || idx >= MAX_DEVICE_NUM ||
        g_devices[idx].valid != 0xFF) {
        cli_send("Invalid slot.\r\n");
        return;
    }

    if (val_s) {
        int v = atoi(val_s);
        registry_update_rssi((uint8_t)idx, (int8_t)v);
        cli_sendf("Slot %d RSSI threshold → %d dBm\r\n", idx, v);
    } else {
        cli_sendf("Slot %d RSSI threshold = %d dBm\r\n",
                  idx, g_devices[idx].rssi_threshold);
    }
}

// ── status : system status dashboard ──────────────────────
static void cmd_status(const char* args) {
    // Log queue state comes from an external extern (to avoid a circular dependency)
    extern uint32_t log_queue_waiting();
    extern uint32_t log_queue_dropped();

    cli_sendf("\r\n── System Status ──\r\n");
    cli_sendf("FW      : %s (%s)\r\n", FW_VERSION, FW_DATE);
    cli_sendf("Uptime  : %lu sec\r\n", utils_uptime_sec());
    cli_sendf("Devices : %d / %d\r\n", g_valid_count, MAX_DEVICE_NUM);
    cli_sendf("Heap    : %d bytes free\r\n", ESP.getFreeHeap());
    cli_sendf("Door    : %s\r\n",
              door_ctrl_is_locked() ? "LOCKED(cooldown)" : "READY");
    cli_sendf("Timeout : %d sec\r\n", door_ctrl_get_timeout());

    // Quick check whether any slot is in the Near state
    bool any_near = false;
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid == 0xFF && g_states[i].near) {
            any_near = true;
            break;
        }
    }
    cli_sendf("Near    : %s\r\n", any_near ? "YES" : "NO");
    cli_sendf("LogQ    : %lu waiting, %lu dropped\r\n",
              log_queue_waiting(), log_queue_dropped());
}

// ── timeout <sec> : set the door cooldown time (saved to NVS) ────
static void cmd_timeout(const char* args) {
    if (strlen(args) == 0) {
        cli_sendf("timeout = %d sec\r\n", door_ctrl_get_timeout());
        return;
    }
    int v = atoi(args);
    if (v < 1 || v > 3600) {
        cli_send("Range: 1~3600 sec\r\n");
        return;
    }
    door_ctrl_set_timeout((uint8_t)v);

    // Also save to NVS → kept after a reboot
    Preferences p;
    p.begin(NVS_NAMESPACE, false);
    p.putUInt(NVS_KEY_TIMEOUT, (uint32_t)v);
    p.end();
    cli_sendf("Door retry timeout → %d sec\r\n", v);
}

// ── unlock : open the door manually (ignores the cooldown) ──────────────
static void cmd_unlock(const char* args) {
    cli_send("Door OPEN (forced)\r\n");
    door_ctrl_open_force();
}

// ── pair : enter pairing mode (triggered from the CLI) ─────────────
static void cmd_pair(const char* args) {
    if (g_pairing_mode) {
        cli_send("Already in pairing mode.\r\n");
        return;
    }
    if (g_device_connected) {
        cli_send("Cannot enter pairing mode while connected.\r\n");
        return;
    }

    // Reset the .ino's pairing timer
    extern void pairing_timer_reset();
    pairing_timer_reset();

    g_pairing_mode = true;
    server_set_pairing_mode(true);
    sys_event(EVT_PAIRING_START);

    cli_sendf("Pairing Mode ON (timeout=%ds)\r\n", PAIRING_TIMEOUT_SEC);
    DBGE("[CLI] Pairing Mode ON\n");
}

// ── factory confirm : factory reset (three-step confirmation) ──────────
static void cmd_factory(const char* args) {
    if (strcmp(args, "confirm") == 0) {
        // run the three steps in turn
        cli_send("\r\n[1/3] Deleting device list...  ");
        registry_delete_all();            // formats all NVS + reboots (this function does not return)
        cli_send("OK\r\n");

        cli_send("[2/3] Removing BLE bonds...     ");
        NimBLEDevice::deleteAllBonds();
        cli_send("OK\r\n");

        cli_send("[3/3] Restoring parameters...   ");
        Preferences p;
        p.begin(NVS_NAMESPACE, false);
        p.putUInt(NVS_KEY_TIMEOUT, DOOR_RETRY_TIMEOUT);
        p.end();
        cli_send("OK\r\n");

        cli_send("\r\nFactory Reset complete. Rebooting in 3s...\r\n");
        delay(3000);
        utils_reboot("factory reset");
    } else {
        cli_send("\r\n[!] WARNING: All devices & RSSI will be erased.\r\n");
        cli_send("    Type 'factory confirm' to proceed.\r\n");
    }
}

// ── reboot : plain reboot ────────────────────────────────
static void cmd_reboot(const char* args) {
    cli_send("Rebooting...\r\n");
    delay(300);
    utils_reboot("CLI reboot command");
}

// ── ver : firmware version ───────────────────────────────────
static void cmd_ver(const char* args) {
    cli_sendf("FABLE-DP v%s (%s)\r\n", FW_VERSION, FW_DATE);
}

// ── help : full command list ───────────────────────────────
static void cmd_help(const char* args) {
    cli_send("\r\n── Commands ──\r\n");
    for (int i = 0; s_commands[i].cmd; i++) {
        cli_sendf("  %-10s %s\r\n",
                  s_commands[i].cmd, s_commands[i].help);
    }
    cli_send("\r\nAliases: ll=loglevel, ls=list, rb=reboot, ul=unlock, pr=pair\r\n");
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2, step F] wifi command — Wi-Fi AP settings management
// ═══════════════════════════════════════════════════════════
//
// Subcommands:
//   wifi                    — show the current settings (password masked)
//   wifi show pw            — reveal the password (for recovery)
//   wifi ssid <new>         — change the SSID (reboot needed)
//   wifi pw <new>           — change the password
//   wifi channel <1-13>     — change the channel
//   wifi stealth on|off     — toggle stealth
//   wifi reset              — reset only the Wi-Fi NVS → reboot
//
// [Design decision]
//   If the SSID is lost in the web UI, this USB CLI is the way to recover.
//   Without "show pw", a forgotten password could only be fixed by a factory reset.
//   USB access presupposes physical access, so no separate authentication is needed.
static void cmd_wifi(const char* args) {
    WifiConfig cfg = wifi_config_get();

    // ── No subcommand: show the current settings ──────────────────
    if (!args || !*args) {
        cli_send("\r\n── WiFi Config ──\r\n");
        cli_sendf("  SSID     : %s\r\n", cfg.ssid);
        // The password is masked by default
        size_t pwlen = strlen(cfg.password);
        char masked[WIFI_PW_MAX + 1];
        for (size_t i = 0; i < pwlen && i < WIFI_PW_MAX; i++) masked[i] = '*';
        masked[pwlen > WIFI_PW_MAX ? WIFI_PW_MAX : pwlen] = '\0';
        cli_sendf("  Password : %s (%u chars)\r\n", masked, (unsigned)pwlen);
        cli_sendf("  Channel  : %u\r\n", cfg.channel);
        cli_sendf("  Hidden   : %s\r\n", cfg.hidden ? "YES (stealth)" : "NO");

        // hint about the defaults
        char def_ssid[WIFI_SSID_MAX + 1];
        wifi_config_make_default_ssid(def_ssid, sizeof(def_ssid));
        if (strcmp(cfg.ssid, def_ssid) == 0) {
            cli_send("\r\n  (SSID is default)\r\n");
        }
        cli_send("\r\nTip: 'wifi show pw' to reveal password.\r\n");
        return;
    }

    // ── Parse the subcommand ────────────────────────────────
    // Copy args before strtok (so the original is not destroyed)
    char buf[128];
    strncpy(buf, args, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char* sub = strtok(buf, " ");
    char* val = strtok(nullptr, "");   // everything left (may contain spaces)
    if (!sub) return;

    // ── show pw : reveal the password ────────────────────────
    if (strcmp(sub, "show") == 0 && val && strcmp(val, "pw") == 0) {
        cli_sendf("Password: %s\r\n", cfg.password);
        return;
    }

    // ── ssid <new> ─────────────────────────────────────
    if (strcmp(sub, "ssid") == 0) {
        if (!val || !*val) {
            cli_send("Usage: wifi ssid <new_ssid>\r\n");
            return;
        }
        const char* err = nullptr;
        if (!wifi_config_validate_ssid(val, &err)) {
            cli_sendf("Invalid SSID: %s\r\n", err);
            return;
        }
        strncpy(cfg.ssid, val, WIFI_SSID_MAX);
        cfg.ssid[WIFI_SSID_MAX] = '\0';
        if (wifi_config_save(cfg)) {
            cli_sendf("SSID updated → '%s'. Rebooting in 3s...\r\n", cfg.ssid);
            delay(3000);
            utils_reboot("cli wifi ssid");
        } else {
            cli_send("Save failed.\r\n");
        }
        return;
    }

    // ── pw <new> ───────────────────────────────────────
    if (strcmp(sub, "pw") == 0) {
        if (!val || !*val) {
            cli_send("Usage: wifi pw <new_password>  (8-63 chars, ASCII)\r\n");
            return;
        }
        const char* err = nullptr;
        if (!wifi_config_validate_password(val, &err)) {
            cli_sendf("Invalid password: %s\r\n", err);
            return;
        }
        strncpy(cfg.password, val, WIFI_PW_MAX);
        cfg.password[WIFI_PW_MAX] = '\0';
        if (wifi_config_save(cfg)) {
            cli_send("Password updated. Rebooting in 3s...\r\n");
            delay(3000);
            utils_reboot("cli wifi pw");
        } else {
            cli_send("Save failed.\r\n");
        }
        return;
    }

    // ── channel <1-13> ─────────────────────────────────
    if (strcmp(sub, "channel") == 0) {
        if (!val || !*val) {
            cli_send("Usage: wifi channel <1-13>\r\n");
            return;
        }
        int ch = atoi(val);
        const char* err = nullptr;
        if (!wifi_config_validate_channel(ch, &err)) {
            cli_sendf("%s\r\n", err);
            return;
        }
        cfg.channel = (uint8_t)ch;
        if (wifi_config_save(cfg)) {
            cli_sendf("Channel → %d. Rebooting in 3s...\r\n", ch);
            delay(3000);
            utils_reboot("cli wifi channel");
        } else {
            cli_send("Save failed.\r\n");
        }
        return;
    }

    // ── stealth on|off ─────────────────────────────────
    if (strcmp(sub, "stealth") == 0) {
        if (!val) {
            cli_send("Usage: wifi stealth on|off\r\n");
            return;
        }
        if (strcmp(val, "on") == 0) {
            cfg.hidden = 1;
        } else if (strcmp(val, "off") == 0) {
            cfg.hidden = 0;
        } else {
            cli_send("Usage: wifi stealth on|off\r\n");
            return;
        }
        if (wifi_config_save(cfg)) {
            cli_sendf("Stealth → %s. Rebooting in 3s...\r\n", val);
            if (cfg.hidden) {
                cli_sendf("  (Remember SSID '%s' — WiFi list will not show it)\r\n",
                          cfg.ssid);
            }
            delay(3000);
            utils_reboot("cli wifi stealth");
        } else {
            cli_send("Save failed.\r\n");
        }
        return;
    }

    // ── reset ──────────────────────────────────────────
    if (strcmp(sub, "reset") == 0) {
        cli_send("Resetting WiFi config to defaults...\r\n");
        wifi_config_reset();
        cli_send("Done. Rebooting in 2s...\r\n");
        delay(2000);
        utils_reboot("cli wifi reset");
        return;
    }

    // ── unknown ────────────────────────────────────────
    cli_sendf("Unknown wifi subcommand: '%s'\r\n", sub);
    cli_send("Try: wifi | wifi show pw | wifi ssid <s> | wifi pw <s> |\r\n");
    cli_send("     wifi channel <N> | wifi stealth on|off | wifi reset\r\n");
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2, step E] Web CLI entry point
// ═══════════════════════════════════════════════════════════
//
// Called by wifi_portal's /api/cli/exec handler.
// Reuses dispatch_command() and only redirects the output towards SSE.
//
// [Caution]
//   When cli_send/cli_sendf are called during dispatch_command(), they
//   branch on the s_web_mode flag. Command execution is synchronous, so
//   there is no worry about nested calls or races.
//
//   However, if a command calls utils_reboot() (factory, reboot etc.), it
//   reboots at once without returning → s_web_mode is never restored, but
//   that does not matter since the device reboots anyway.
void serial_cli_exec_from_web(const char* line) {
    if (!line || !*line) return;

    // Input echo — so the web terminal shows what the user typed
    // The "> " prefix distinguishes it from ordinary logs
    fable_log("> %s\n", line);

    // Switch to web mode → cli_send/sendf go through fable_log
    s_web_mode = true;
    dispatch_command(line);
    s_web_mode = false;
}
