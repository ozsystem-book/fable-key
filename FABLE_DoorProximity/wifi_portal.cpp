/*
 * ============================================================
 *  FABLE Door Proximity
 *  wifi_portal.cpp — Wi-Fi AP + captive portal (implementation)
 *
 *  [Phase 1] Wi-Fi AP + BLE running together + a single status page
 *  [Phase 2, step A] HTML split out into wifi_html.cpp, tab/theme structure added
 *
 *  [Structure of this file]
 *    1. SSID generation (based on the same CRC32 as the BLE name)
 *    2. HTTP handlers: the "/" single page, "/api/status" JSON, "/generate_204" etc.
 *    3. DNS hijacking: every domain answered with 192.168.4.1 → triggers the captive portal
 *    4. Public setup/loop API
 *
 *  [Related files]
 *    - wifi_portal.h / .cpp : this file (network + API logic)
 *    - wifi_html.h   / .cpp : HTML/CSS/JS constants (from Phase 2, step A)
 *
 *  [Libraries used]
 *    All built into the ESP32 Arduino core (nothing extra to install)
 *      - WiFi.h       : Soft-AP control
 *      - WebServer.h  : simple HTTP server
 *      - DNSServer.h  : DNS for the captive portal
 *
 *  [Memory considerations]
 *    WebServer allocates buffers only when a request arrives, so it is small when idle.
 *    The HTML stays in flash as a PROGMEM R"rawliteral" (no RAM used).
 *    JSON replies are assembled with snprintf in stack buffers (no heap allocation).
 * ============================================================
 */
#include "wifi_portal.h"
#include "wifi_html.h"   // [Phase 2, step A] HTML_PAGE constant split out
#include "config.h"
#include "utils.h"
#include "device_registry.h"  // [Phase 2, step B] device management API
#include "door_ctrl.h"        // [Phase 2, step C] door control
#include "ble_server.h"       // [Phase 2, step C] g_pairing_mode, server_set_pairing_mode
#include "sys_state.h"        // [Phase 2, step C] sys_event / EVT_PAIRING_START
#include "log_sse.h"          // [Phase 2, step D] web log viewer ring buffer
#include "serial_cli.h"       // [Phase 2, step E] web CLI echo
#include "wifi_config.h"      // [Phase 2, step F] Wi-Fi AP settings management

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <NimBLEDevice.h>     // [Phase 2, step B] for deleteAllBonds()
#include <Preferences.h>      // [Phase 2, step C] saving NVS_KEY_TIMEOUT


// ═══════════════════════════════════════════════════════════
//  Module-internal state
// ═══════════════════════════════════════════════════════════
static WebServer  s_http(80);      // HTTP server (port 80)
static DNSServer  s_dns;           // DNS server (port 53)
static char       s_ssid[32] = {0}; // buffer holding the generated SSID

// Constants
static const byte     DNS_PORT    = 53;
static const IPAddress AP_IP      (192, 168, 4, 1);
static const IPAddress AP_GATEWAY (192, 168, 4, 1);
static const IPAddress AP_SUBNET  (255, 255, 255, 0);

// [Phase 2, step F] The AP password and SSID now live in NVS (wifi_config module).
// So only a cache for display/logging at run time is kept here in s_ssid.
// The old AP_PASSWORD constant and build_ssid() function were removed;
// wifi_portal_init() reads everything at once with wifi_config_get().




// ═══════════════════════════════════════════════════════════
//  HTTP handlers
// ═══════════════════════════════════════════════════════════

// Main page — sends the HTML from flash as is
// The actual HTML_PAGE[] lives in wifi_html.cpp (module split in Phase 2)
static void handle_root() {
    s_http.send_P(200, "text/html; charset=UTF-8", HTML_PAGE);
}

// Status JSON — polled by the front end every second
// Assembled in a stack buffer, zero heap allocation
static void handle_status() {
    uint32_t uptime_sec = millis() / 1000;
    uint32_t days  = uptime_sec / 86400;
    uint32_t hrs   = (uptime_sec % 86400) / 3600;
    uint32_t mins  = (uptime_sec % 3600) / 60;
    uint32_t secs  = uptime_sec % 60;

    char uptime_str[24];
    snprintf(uptime_str, sizeof(uptime_str), "%lud %02lu:%02lu:%02lu",
             (unsigned long)days, (unsigned long)hrs,
             (unsigned long)mins, (unsigned long)secs);

    char json[320];
    snprintf(json, sizeof(json),
        "{"
        "\"heap\":%u,"
        "\"min_heap\":%u,"
        "\"uptime\":\"%s\","
        "\"fw\":\"%s\","
        "\"clients\":%u,"
        "\"ssid\":\"%s\""
        "}",
        (unsigned)ESP.getFreeHeap(),
        (unsigned)ESP.getMinFreeHeap(),
        uptime_str,
        FW_VERSION,
        (unsigned)WiFi.softAPgetStationNum(),
        s_ssid);

    s_http.send(200, "application/json", json);
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2, step B] Device management handlers
// ═══════════════════════════════════════════════════════════

// GET /api/devices — returns the whole list of registered devices
//
// [Response structure]
//   {
//     "count": 2,
//     "max": 30,
//     "devices": [
//       {"idx":0, "label":"iPhone","irk":"A4334C74...","rssi":-72,"near":1,"learning":0},
//       ...
//     ]
//   }
//
// [Memory strategy]
//   30 × about 180 bytes per slot = a JSON of up to about 5.4 KB. A stack
//   buffer would risk a stack overflow, so chunked transfer is used.
//   See the function comment below for the exact pattern.
//
// [IRK format]
//   All 16 bytes shown as 32 hex characters. Lets the front end show only
//   the first/last 8 characters and reveal the whole thing on tap.
//
// [Chunked transfer — the standard Arduino-ESP32 WebServer pattern]
//   1. declare an unknown length with setContentLength(CONTENT_LENGTH_UNKNOWN)
//   2. send(200, type, "") — empty body → automatic Transfer-Encoding: chunked header
//   3. stream by calling sendContent() several times
//   4. sendContent("") — empty content signals the end of the chunks
//   (※ do not confuse with ESP32Async/AsyncWebServer's chunkedResponseModeStart)
static void handle_devices_list() {
    s_http.sendHeader("Cache-Control", "no-store");
    s_http.setContentLength(CONTENT_LENGTH_UNKNOWN);
    s_http.send(200, "application/json", "");

    // Header + count
    char buf[128];
    snprintf(buf, sizeof(buf),
        "{\"count\":%u,\"max\":%u,\"devices\":[",
        (unsigned)g_valid_count, (unsigned)MAX_DEVICE_NUM);
    s_http.sendContent(buf);

    // Walk each slot
    bool first = true;
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) continue;

        // Comma separator (none before the first item)
        if (!first) s_http.sendContent(",");
        first = false;

        // IRK 16 bytes → 32-character hex string
        char irk_hex[33];
        for (uint8_t k = 0; k < 16; k++) {
            snprintf(&irk_hex[k*2], 3, "%02X", g_devices[i].irk[k]);
        }

        // The label needs JSON escaping
        // A quote/backslash in a user label would break the JSON → filter it
        // Simple escaping: \ → \\, " → \"
        char label_esc[LABEL_MAX * 2 + 4] = {0};
        size_t li = 0;
        for (size_t k = 0; k < LABEL_MAX && g_devices[i].label[k] && li < sizeof(label_esc)-2; k++) {
            char c = g_devices[i].label[k];
            if (c == '\\' || c == '"') label_esc[li++] = '\\';
            label_esc[li++] = c;
        }
        label_esc[li] = '\0';

        // Assemble one slot's JSON
        char slot[512];
        snprintf(slot, sizeof(slot),
            "{"
              "\"idx\":%u,"
              "\"label\":\"%s\","
              "\"irk\":\"%s\","
              "\"rssi\":%d,"
              "\"near\":%u,"
              "\"learning\":%u"
            "}",
            (unsigned)i,
            label_esc,
            irk_hex,
            (int)g_devices[i].rssi_threshold,
            (unsigned)(g_states[i].near ? 1 : 0),
            (unsigned)(g_devices[i].rssi_threshold == 0 ? 1 : 0));
        s_http.sendContent(slot);
    }

    s_http.sendContent("]}");
    // Empty content signals the end of the chunks → Transfer-Encoding: chunked 0\r\n\r\n
    s_http.sendContent("");
}

// [Shared helper] Extract a simple JSON value from the POST body
// Linking a real JSON parser costs code size + heap. Phase 2 uses its own.
// Form: "key":number or "key":"string"
//   - finds key and returns the value after the :
//   - strings have their quotes removed
// Limits: nesting, escaping and whitespace handled simply. Fine for internal use.
static bool json_get_int(const char* body, const char* key, long* out) {
    char needle[32];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char* p = strstr(body, needle);
    if (!p) return false;
    p = strchr(p + strlen(needle), ':');
    if (!p) return false;
    p++;  // after ':'
    while (*p == ' ' || *p == '\t') p++;  // skip whitespace
    if (*p == '"') p++;  // skip a quote (a number wrapped in a string is accepted too)
    *out = strtol(p, nullptr, 10);
    return true;
}

static bool json_get_str(const char* body, const char* key, char* out, size_t out_size) {
    char needle[32];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char* p = strstr(body, needle);
    if (!p) return false;
    p = strchr(p + strlen(needle), ':');
    if (!p) return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return false;  // fail if it is not a string
    p++;  // skip the opening quote
    size_t i = 0;
    while (*p && *p != '"' && i < out_size - 1) {
        // simple escapes: \" , \\ , \n
        if (*p == '\\' && *(p+1)) {
            char n = *(p+1);
            if (n == '"')       out[i++] = '"';
            else if (n == '\\') out[i++] = '\\';
            else if (n == 'n')  out[i++] = '\n';
            else if (n == 't')  out[i++] = '\t';
            else                out[i++] = n;
            p += 2;
        } else {
            out[i++] = *p++;
        }
    }
    out[i] = '\0';
    return true;
}

// [Shared helper] JSON response formatting
static void reply_json(int code, const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    s_http.send(code, "application/json", buf);
}
static void reply_ok()  { reply_json(200, "{\"ok\":true}"); }
static void reply_err(const char* msg) {
    // assumes error messages contain no quotes/backslashes (internal use)
    reply_json(400, "{\"ok\":false,\"error\":\"%s\"}", msg);
}


// POST /api/device/rename
//   request: {"idx": 0, "name": "Mom's iPhone"}
static void handle_device_rename() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    long idx_l;
    if (!json_get_int(body.c_str(), "idx", &idx_l)) { reply_err("missing idx"); return; }
    if (idx_l < 0 || idx_l >= MAX_DEVICE_NUM) { reply_err("idx out of range"); return; }

    char name[LABEL_MAX + 4] = {0};
    if (!json_get_str(body.c_str(), "name", name, sizeof(name))) {
        reply_err("missing name"); return;
    }
    if (name[0] == '\0') { reply_err("empty name"); return; }

    if (g_devices[idx_l].valid != 0xFF) { reply_err("slot empty"); return; }

    if (!registry_set_label((uint8_t)idx_l, name)) {
        reply_err("rename failed"); return;
    }
    DBGE("[API] rename[%ld] = '%s'\n", idx_l, name);
    reply_ok();
}

// POST /api/device/relearn
//   request: {"idx": 0}
//   effect : sets rssi_threshold = 0 → the scanner starts learning again
static void handle_device_relearn() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    long idx_l;
    if (!json_get_int(body.c_str(), "idx", &idx_l)) { reply_err("missing idx"); return; }
    if (idx_l < 0 || idx_l >= MAX_DEVICE_NUM) { reply_err("idx out of range"); return; }
    if (g_devices[idx_l].valid != 0xFF) { reply_err("slot empty"); return; }

    if (!registry_update_rssi((uint8_t)idx_l, 0)) {
        reply_err("relearn failed"); return;
    }
    DBGE("[API] relearn[%ld] triggered\n", idx_l);
    reply_ok();
}

// POST /api/device/delete
//   request: {"idx": 0}
static void handle_device_delete() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    long idx_l;
    if (!json_get_int(body.c_str(), "idx", &idx_l)) { reply_err("missing idx"); return; }
    if (idx_l < 0 || idx_l >= MAX_DEVICE_NUM) { reply_err("idx out of range"); return; }

    if (!registry_delete((uint8_t)idx_l)) { reply_err("slot was empty"); return; }
    DBGE("[API] delete[%ld]\n", idx_l);
    reply_ok();
}

// POST /api/device/delete_all
//   request: {"confirm":"RESET_DEVICES"}
//   caution: registry_delete_all() reboots, so the response is sent first.
//            But even if WebServer.send() is synchronous, it may not guarantee
//            the TCP transfer has finished. Rebooting after a 2 s delay makes
//            sure the response gets through.
//            (registry_delete_all() calls reboot itself, but the timing needs adjusting)
//
// [Design decision]
//   registry_delete_all() reboots at once, which can garble sending the response.
//   So here we delete the bonds + NVS directly and only set a reboot flag.
//   The reboot is handled in loop (utils_reboot after 1 s). The response stays clean.
static volatile bool s_pending_reboot_devreset = false;

static void handle_device_delete_all() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    char confirm[32] = {0};
    json_get_str(body.c_str(), "confirm", confirm, sizeof(confirm));
    if (strcmp(confirm, "RESET_DEVICES") != 0) {
        reply_err("confirm mismatch"); return;
    }

    DBGE("[API] delete_all triggered — reboot in 1s\n");
    // Send the response first (so the client receives it)
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":1}");
    // Schedule the reboot (handled in loop)
    s_pending_reboot_devreset = true;
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2, step C] Door control + system settings handlers
// ═══════════════════════════════════════════════════════════

// Pairing-timer reset function defined in the .ino
extern void pairing_timer_reset();

// Reboot schedule flags (managed separately from step B's devreset)
// - sys_reboot      : plain reboot (NVS untouched)
// - sys_factory_all : format all NVS (BLE + door_tmout), then reboot
static volatile bool s_pending_reboot_sys     = false;
static volatile bool s_pending_reboot_factory = false;


// POST /api/control/unlock
//   Manual door open (ignores the cooldown = uses the force version)
static void handle_ctrl_unlock() {
    door_ctrl_open_force();
    DBGE("[API] Manual unlock\n");
    reply_ok();
}

// POST /api/control/pair
//   Enter pairing mode. Error if already in progress or connected.
static void handle_ctrl_pair() {
    if (g_pairing_mode) {
        reply_err("already in pairing mode");
        return;
    }
    if (g_device_connected) {
        reply_err("cannot pair while connected");
        return;
    }

    pairing_timer_reset();
    g_pairing_mode = true;
    server_set_pairing_mode(true);
    sys_event(EVT_PAIRING_START);

    DBGE("[API] Pairing Mode ON (timeout=%ds)\n", PAIRING_TIMEOUT_SEC);
    reply_json(200, "{\"ok\":true,\"timeout_sec\":%d}", PAIRING_TIMEOUT_SEC);
}

// GET /api/control/pair/status
//   For polling whether pairing mode is in progress
static void handle_ctrl_pair_status() {
    char buf[64];
    snprintf(buf, sizeof(buf),
             "{\"pairing\":%u,\"connected\":%u}",
             (unsigned)(g_pairing_mode ? 1 : 0),
             (unsigned)(g_device_connected ? 1 : 0));
    s_http.send(200, "application/json", buf);
}


// GET /api/sys/config
//   Returns the current system settings (timeout, log level etc.)
static void handle_sys_config() {
    char buf[128];
    snprintf(buf, sizeof(buf),
        "{\"timeout\":%u,\"loglevel\":%u,\"max_loglevel\":%u}",
        (unsigned)door_ctrl_get_timeout(),
        (unsigned)g_fable_log_level,
        (unsigned)LOG_LEVEL_ALL);
    s_http.send(200, "application/json", buf);
}

// POST /api/sys/timeout
//   {"seconds": 5}
//   Change the door re-trigger suppression time (cooldown). Persisted in NVS.
static void handle_sys_timeout() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    long sec;
    if (!json_get_int(body.c_str(), "seconds", &sec)) {
        reply_err("missing seconds");
        return;
    }
    if (sec < 1 || sec > 3600) {
        reply_err("out of range (1-3600)");
        return;
    }

    door_ctrl_set_timeout((uint8_t)sec);

    // Also save to NVS → kept after a reboot (same as the existing cmd_timeout)
    Preferences p;
    p.begin(NVS_NAMESPACE, false);
    p.putUInt(NVS_KEY_TIMEOUT, (uint32_t)sec);
    p.end();

    DBGE("[API] Door retry timeout → %ld sec\n", sec);
    reply_ok();
}

// POST /api/sys/loglevel
//   {"level": 2}
//   Change the log level at run time. 0=NONE, 1=ERR, 2=INFO, 3=DEBUG, 4=VERBOSE, 5=ALL
static void handle_sys_loglevel() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    long lv;
    if (!json_get_int(body.c_str(), "level", &lv)) {
        reply_err("missing level");
        return;
    }
    if (lv < 0 || lv > LOG_LEVEL_ALL) {
        reply_err("out of range (0-5)");
        return;
    }

    g_fable_log_level = (uint8_t)lv;
    DBGE("[API] Log level → %ld\n", lv);
    reply_ok();
}

// POST /api/sys/reboot
//   {"delay_sec": 3}
//   Plain reboot. The front end shows the countdown.
static void handle_sys_reboot() {
    // delay_sec is optional — 1 s if absent
    long delay_sec = 1;
    if (s_http.hasArg("plain")) {
        const String& body = s_http.arg("plain");
        json_get_int(body.c_str(), "delay_sec", &delay_sec);
    }
    if (delay_sec < 0) delay_sec = 0;
    if (delay_sec > 10) delay_sec = 10;

    DBGE("[API] Reboot scheduled in %lds\n", delay_sec);
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":%ld}", delay_sec);

    // Set the flag and handle it in loop.
    // loop counts 100 ms × N, so delay_sec is ignored and it reboots after a fixed 1 s for now
    // (the countdown the client shows is for UX, not synchronised with the server)
    s_pending_reboot_sys = true;
}

// POST /api/sys/factory_ble
//   {"confirm":"RESET_DEVICES"}
//   A "selective" factory reset that resets BLE devices only.
//   - deletes every registered BLE device (registry)
//   - deletes the NimBLE bonding information (deleteAllBonds)
//   - Wi-Fi settings are kept → the user's customised SSID/password stay
//
//   One side of the two-level factory reset design (the other is factory_all).
//   Split into its own endpoint to express the user's intent "I only want to
//   change devices" more clearly than a plain delete (/api/device/delete_all).
static void handle_sys_factory_ble() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");
    char confirm[32] = {0};
    json_get_str(body.c_str(), "confirm", confirm, sizeof(confirm));
    if (strcmp(confirm, "RESET_DEVICES") != 0) {
        reply_err("confirm mismatch");
        return;
    }

    DBGE("[API] factory_ble triggered — reboot in 1s\n");
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":1}");
    s_pending_reboot_devreset = true;  // reuse the existing flag
}

// POST /api/sys/factory_all
//   {"confirm":"FACTORY_RESET"}
//   Full reset — a complete return to the factory state.
//   - deletes registered BLE devices + bonds (same as factory_ble)
//   - deletes the Wi-Fi NVS (fable_wifi namespace) → SSID/PW/channel/stealth all default
//
//   The actual deletion is not done at once; only a flag is set. loop()'s reboot
//   handler, after the countdown, runs registry_delete_all + deleteAllBonds +
//   wifi_config_reset in that order. The response must go first so the browser
//   receives the "rebooting shortly" message.
static void handle_sys_factory_all() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");
    char confirm[32] = {0};
    json_get_str(body.c_str(), "confirm", confirm, sizeof(confirm));
    if (strcmp(confirm, "FACTORY_RESET") != 0) {
        reply_err("confirm mismatch");
        return;
    }

    DBGE("[API] factory_all triggered — full reset in 1s\n");
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":1}");
    s_pending_reboot_factory = true;
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2, step D] Log streaming (long-polling)
// ═══════════════════════════════════════════════════════════

// GET /api/logs/tail?since=<seq>
//   Returns the logs after since_seq as a JSON array.
//   The client calls this endpoint every 300 ms, updating its cursor.
//
// [Response structure]
//   {
//     "cursor": 127,         // the largest seq in this response (use as the next request's since)
//     "count":  3,           // number of logs returned this time
//     "latest": 127,         // the newest seq the server holds (for gap detection)
//     "oldest": 64,          // the oldest seq the server holds
//     "logs": [ {seq,ts,msg}, ... ]
//   }
//
// [Gap detection]
//   If the client's since is smaller than the server's oldest, some logs were lost.
//   The front end can detect this and show "... N logs missed" in the UI.
//
// [Memory strategy]
//   Response buffer: 3 KB on the stack — up to 20 logs × 150 B average = about 3 KB expected.
//   Zero heap allocation.
static void handle_logs_tail() {
    // Parse the since query parameter
    uint32_t since_seq = 0;
    if (s_http.hasArg("since")) {
        since_seq = (uint32_t)strtoul(s_http.arg("since").c_str(), nullptr, 10);
    }

    // Buffer for assembling the log array
    // About 250 characters per slot (including JSON escaping), 20 = 5000 characters
    // 6000 B for headroom.
    static char log_json[6000];
    uint32_t new_cursor = log_sse_fetch_json(since_seq, log_json, sizeof(log_json), 20);

    // Final JSON response including metadata
    // log_json is already assembled as an array "[...]"
    // Chunked transfer is used to wrap it in an object
    s_http.sendHeader("Cache-Control", "no-store");
    s_http.setContentLength(CONTENT_LENGTH_UNKNOWN);
    s_http.send(200, "application/json", "");

    char head[160];
    snprintf(head, sizeof(head),
        "{\"cursor\":%u,\"latest\":%u,\"oldest\":%u,\"logs\":",
        (unsigned)new_cursor,
        (unsigned)log_sse_latest_seq(),
        (unsigned)log_sse_oldest_seq());
    s_http.sendContent(head);
    s_http.sendContent(log_json);
    s_http.sendContent("}");
    s_http.sendContent("");  // end of chunks
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2, step E] CLI echo — running commands from the web
// ═══════════════════════════════════════════════════════════

// POST /api/cli/exec
//   request : {"cmd": "list"}
//   response: {"ok": true}  (the actual result arrives asynchronously through the SSE log stream)
//
// [Flow]
//   1. extract the cmd string from the request body
//   2. call serial_cli_exec_from_web()
//      → runs dispatch_command internally
//      → cli_send/sendf are redirected to fable_log
//      → fable_log adds to Serial + the SSE ring buffer
//      → the web's log polling picks it up automatically
//   3. return {ok:true} at once
//
// [Safety considerations]
//   - cmd string length limited (64 characters) — prevents a CLI buffer overflow
//   - no concurrent requests (WebServer handles one request at a time; serial_cli runs on the same core)
//   - reboot/factory etc. reboot inside the command → the response goes out but the client cannot stay connected
//     (this is normal — the user watches progress in the SSE log)
static void handle_cli_exec() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    char cmd[64] = {0};
    if (!json_get_str(body.c_str(), "cmd", cmd, sizeof(cmd))) {
        reply_err("missing cmd"); return;
    }
    if (cmd[0] == '\0') { reply_err("empty cmd"); return; }

    // Send the response first (accept the HTTP request even if the CLI run blocks)
    reply_ok();

    // Run the CLI — the output flows into the SSE log stream
    serial_cli_exec_from_web(cmd);
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2, step F] Wi-Fi settings API
// ═══════════════════════════════════════════════════════════

// GET /api/wifi/config
//   Current Wi-Fi settings. For security the password is not returned, only its length.
//
// [Response]
//   {
//     "ssid": "FABLE-4189E2E0",
//     "pw_len": 10,
//     "channel": 6,
//     "hidden": 0,
//     "default_ssid": "FABLE-4189E2E0"  — to tell whether the current SSID equals the default
//   }
static void handle_wifi_get() {
    WifiConfig cfg = wifi_config_get();

    // Default SSID (based on the MAC CRC32)
    char def_ssid[WIFI_SSID_MAX + 1];
    wifi_config_make_default_ssid(def_ssid, sizeof(def_ssid));

    // SSID/default_ssid may contain UTF-8 Hangul/emoji → JSON escaping needed
    // Simple escaping (control characters are already blocked at NVS → only " and \)
    auto esc_json_str = [](const char* in, char* out, size_t out_size) {
        size_t oi = 0;
        for (size_t i = 0; in[i] && oi < out_size - 2; i++) {
            char c = in[i];
            if (c == '\\' || c == '"') {
                if (oi >= out_size - 3) break;
                out[oi++] = '\\';
            }
            out[oi++] = c;
        }
        out[oi] = '\0';
    };

    char ssid_esc[WIFI_SSID_MAX * 2 + 4];
    char def_esc[WIFI_SSID_MAX * 2 + 4];
    esc_json_str(cfg.ssid, ssid_esc, sizeof(ssid_esc));
    esc_json_str(def_ssid, def_esc,  sizeof(def_esc));

    char buf[256];
    snprintf(buf, sizeof(buf),
        "{"
          "\"ssid\":\"%s\","
          "\"pw_len\":%u,"
          "\"channel\":%u,"
          "\"hidden\":%u,"
          "\"default_ssid\":\"%s\""
        "}",
        ssid_esc,
        (unsigned)strlen(cfg.password),
        (unsigned)cfg.channel,
        (unsigned)cfg.hidden,
        def_esc);
    s_http.send(200, "application/json", buf);
}

// POST /api/wifi/config
//   Change SSID/password/channel (stealth has its own endpoint).
//   Every field is optional — only those provided are changed.
//
// [Request]
//   { "ssid": "FrontDoor", "password": "newpass123", "channel": 11 }
//
// [Response]
//   success: { "ok": true, "reboot_in_sec": 3 }
//            → changing AP parameters needs a reboot
//   failure: { "ok": false, "error": "reason" }
//
// [Behaviour]
//   1. load the current settings
//   2. overwrite only the fields provided
//   3. validate → return an error on failure
//   4. save to NVS + schedule a reboot after 3 s
static void handle_wifi_set() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    // Start from the current settings
    WifiConfig cfg = wifi_config_get();
    bool changed = false;

    // SSID (optional)
    char new_ssid[WIFI_SSID_MAX + 4] = {0};
    if (json_get_str(body.c_str(), "ssid", new_ssid, sizeof(new_ssid))) {
        if (strncmp(cfg.ssid, new_ssid, WIFI_SSID_MAX) != 0) {
            const char* err = nullptr;
            if (!wifi_config_validate_ssid(new_ssid, &err)) {
                reply_err(err); return;
            }
            strncpy(cfg.ssid, new_ssid, WIFI_SSID_MAX);
            cfg.ssid[WIFI_SSID_MAX] = '\0';
            changed = true;
        }
    }

    // Password (optional)
    char new_pw[WIFI_PW_MAX + 4] = {0};
    if (json_get_str(body.c_str(), "password", new_pw, sizeof(new_pw))) {
        if (strncmp(cfg.password, new_pw, WIFI_PW_MAX) != 0) {
            const char* err = nullptr;
            if (!wifi_config_validate_password(new_pw, &err)) {
                reply_err(err); return;
            }
            strncpy(cfg.password, new_pw, WIFI_PW_MAX);
            cfg.password[WIFI_PW_MAX] = '\0';
            changed = true;
        }
    }

    // Channel (optional)
    long new_ch;
    if (json_get_int(body.c_str(), "channel", &new_ch)) {
        if ((int)cfg.channel != (int)new_ch) {
            const char* err = nullptr;
            if (!wifi_config_validate_channel((int)new_ch, &err)) {
                reply_err(err); return;
            }
            cfg.channel = (uint8_t)new_ch;
            changed = true;
        }
    }

    if (!changed) {
        // Nothing to change → reply success without a reboot
        reply_json(200, "{\"ok\":true,\"reboot_in_sec\":0,\"message\":\"no change\"}");
        return;
    }

    if (!wifi_config_save(cfg)) {
        reply_err("save failed");
        return;
    }

    DBGE("[API] WiFi config changed — reboot in 3s\n");
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":3}");
    s_pending_reboot_sys = true;  // plain reboot (reuse the existing flag)
}

// POST /api/wifi/stealth
//   Toggle stealth mode. Why a separate endpoint:
//     - the confirmation flow is explicitly separate in the UI (inline expand pattern)
//     - so stealth is not switched on by accident with an ordinary settings change
//
// [Request]
//   { "enable": true, "confirm": "ENABLE_STEALTH" }  — to turn on
//   { "enable": false }                               — to turn off (no confirm needed)
//
// [Response]
//   success: { "ok": true, "reboot_in_sec": 3 }
static void handle_wifi_stealth() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    long enable_val;
    if (!json_get_int(body.c_str(), "enable", &enable_val)) {
        // enable may be missing or may have come as a boolean, so try it as a string too
        char enable_str[8] = {0};
        if (!json_get_str(body.c_str(), "enable", enable_str, sizeof(enable_str))) {
            reply_err("missing enable");
            return;
        }
        enable_val = (strcmp(enable_str, "true") == 0) ? 1 : 0;
    }

    WifiConfig cfg = wifi_config_get();

    if (enable_val) {
        // Enable — confirm required
        char confirm[32] = {0};
        json_get_str(body.c_str(), "confirm", confirm, sizeof(confirm));
        if (strcmp(confirm, "ENABLE_STEALTH") != 0) {
            reply_err("confirm required: ENABLE_STEALTH");
            return;
        }
        if (cfg.hidden == 1) {
            reply_json(200, "{\"ok\":true,\"reboot_in_sec\":0,\"message\":\"already enabled\"}");
            return;
        }
        cfg.hidden = 1;
    } else {
        // Disable — no confirm needed (low risk, since it is the recovery direction)
        if (cfg.hidden == 0) {
            reply_json(200, "{\"ok\":true,\"reboot_in_sec\":0,\"message\":\"already disabled\"}");
            return;
        }
        cfg.hidden = 0;
    }

    if (!wifi_config_save(cfg)) {
        reply_err("save failed");
        return;
    }

    DBGE("[API] Stealth mode → %s, reboot in 3s\n",
         cfg.hidden ? "ON" : "OFF");
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":3}");
    s_pending_reboot_sys = true;
}

// POST /api/wifi/reset
//   Reset only the Wi-Fi settings to factory values (BLE devices are kept).
//   Symmetric with factory_ble, which resets only BLE.
//
// [Request]
//   { "confirm": "RESET_WIFI" }
static void handle_wifi_reset() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    char confirm[32] = {0};
    json_get_str(body.c_str(), "confirm", confirm, sizeof(confirm));
    if (strcmp(confirm, "RESET_WIFI") != 0) {
        reply_err("confirm mismatch");
        return;
    }

    wifi_config_reset();  // clears only the fable_wifi namespace

    DBGE("[API] WiFi reset — reboot in 2s\n");
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":2}");
    s_pending_reboot_sys = true;
}

// Captive portal redirect handler
// Intercepts the URLs iPhones/Android call to check for internet access and
// 302-redirects them to the main page → the phone treats it as a "login page"
// and a browser/pop-up appears automatically
static void handle_captive_redirect() {
    s_http.sendHeader("Location", "http://192.168.4.1/", true);
    s_http.send(302, "text/plain", "");
}

// 404 fallback — paths that do not exist are also redirected to the main page
// (better captive-portal UX + guards against mistakes)
static void handle_not_found() {
    s_http.sendHeader("Location", "http://192.168.4.1/", true);
    s_http.send(302, "text/plain", "");
}


// ═══════════════════════════════════════════════════════════
//  Wi-Fi event handler (for debugging)
// ═══════════════════════════════════════════════════════════
// [Why it is needed]
//   Serial logging in the nature of a polyfill. With softAP alone, nothing at
//   all about the cause of a "failed to connect" reaches Serial, which makes it
//   hard to trace. Subscribing to the events logs even an iPhone's "failed
//   connection attempt".
//
// [Caution]
//   Event callbacks are called from the Wi-Fi internal task, so no heavy work.
//   The DBGE macro sends to the asynchronous queue, so it is safe.
static void wifi_event_handler(WiFiEvent_t event, WiFiEventInfo_t info) {
    switch (event) {
        case ARDUINO_EVENT_WIFI_AP_START:
            DBGE("[PORTAL] AP started\n");
            break;

        case ARDUINO_EVENT_WIFI_AP_STOP:
            DBGE("[PORTAL] AP stopped\n");
            break;

        case ARDUINO_EVENT_WIFI_AP_STACONNECTED: {
            // client connected (WPA2 handshake complete)
            const uint8_t* mac = info.wifi_ap_staconnected.mac;
            DBGE("[PORTAL] Client connected: %02X:%02X:%02X:%02X:%02X:%02X (n=%u)\n",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                 (unsigned)WiFi.softAPgetStationNum());
            break;
        }

        case ARDUINO_EVENT_WIFI_AP_STADISCONNECTED: {
            const uint8_t* mac = info.wifi_ap_stadisconnected.mac;
            DBGE("[PORTAL] Client disconnected: %02X:%02X:%02X:%02X:%02X:%02X (n=%u)\n",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                 (unsigned)WiFi.softAPgetStationNum());
            break;
        }

        case ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED:
            // IP assigned by DHCP — HTTP access possible from here on
            DBGE("[PORTAL] DHCP assigned IP to client\n");
            break;

        case ARDUINO_EVENT_WIFI_AP_PROBEREQRECVED:
            // probe request — printed too often, so DBGV level
            DBGV("[PORTAL] Probe request\n");
            break;

        default:
            // other events print only their number (a clue when debugging)
            DBGV("[PORTAL] WiFi event: %d\n", (int)event);
            break;
    }
}


// ═══════════════════════════════════════════════════════════
//  Initialisation
// ═══════════════════════════════════════════════════════════
void wifi_portal_init() {
    DBGE("[PORTAL] Initializing WiFi AP...\n");

    // ── 1) Load the Wi-Fi settings (NVS) ─────────────────────────
    // [Phase 2, step F] Read from NVS instead of hard-coding.
    // On first boot wifi_config_init() saves the defaults automatically.
    wifi_config_init();
    WifiConfig cfg = wifi_config_get();

    // For run-time display — the buffer build_ssid() used to fill
    strncpy(s_ssid, cfg.ssid, sizeof(s_ssid) - 1);
    s_ssid[sizeof(s_ssid) - 1] = '\0';

    // ── 2) Register the Wi-Fi event handler (before softAP!) ───────
    WiFi.onEvent(wifi_event_handler);

    // ── 3) Soft-AP mode ────────────────────────────
    // STA mode is not used, so WIFI_AP alone. Then the Wi-Fi stack runs no
    // STA scans, which eases the coex burden with BLE.
    WiFi.mode(WIFI_AP);

    // The AP IP/subnet must be set before softAP()
    WiFi.softAPConfig(AP_IP, AP_GATEWAY, AP_SUBNET);

    // [Channel choice]
    //   Default channel 6. Minimises coex interference with BLE advertising channels 37/39.
    //   The user can change it to another channel in the Wi-Fi settings (1-13).
    //
    // [TX Power: 11dBm]
    //   About half of the default 19.5 dBm. Lower power peaks improve BLE coex stability.
    //   It covers 20 m or more indoors, plenty for a front-door installation.
    //
    // [Stealth mode]
    //   With cfg.hidden == 1 the SSID is left out of beacon frames → hidden from Wi-Fi lists.
    //   Still detectable with professional tools (a convenience, not a security measure).
    //
    // [softAP arguments]
    //   (ssid, password, channel=N, ssid_hidden=bool, max_connection=4)
    bool ok = WiFi.softAP(cfg.ssid, cfg.password, cfg.channel,
                          cfg.hidden ? 1 : 0, 4);
    if (!ok) {
        DBGE("[PORTAL] softAP() FAILED\n");
        return;
    }

    // Time for the AP to come fully up (beacons, DHCP ready etc.)
    // Without this delay softAP may start before softAPConfig's IP settings
    // take effect, and a wrong IP (not 192.168.4.1) may appear
    delay(500);

    // Lower the TX power (better coex stability)
    WiFi.setTxPower(WIFI_POWER_11dBm);

    DBGE("[PORTAL] SSID     : %s\n", cfg.ssid);
    DBGE("[PORTAL] Password : %s (%u chars)\n",
         cfg.password, (unsigned)strlen(cfg.password));
    DBGE("[PORTAL] Channel  : %u\n", cfg.channel);
    DBGE("[PORTAL] Hidden   : %s\n", cfg.hidden ? "YES (stealth)" : "NO");
    DBGE("[PORTAL] TX Power : 11 dBm\n");
    DBGE("[PORTAL] IP       : %s\n", WiFi.softAPIP().toString().c_str());

    // ── 4) DNS server (captive portal) ────────────────────
    // The "*" wildcard answers every domain query with AP_IP
    // iPhone uses captive.apple.com, Android connectivitycheck.gstatic.com
    // when both resolve to 192.168.4.1 the phone moves to the portal page automatically
    s_dns.setErrorReplyCode(DNSReplyCode::NoError);
    s_dns.start(DNS_PORT, "*", AP_IP);

    // ── 5) HTTP routing ──────────────────────────────────
    s_http.on("/",            HTTP_GET, handle_root);
    s_http.on("/api/status",  HTTP_GET, handle_status);

    // [Phase 2, step B] Device management API
    s_http.on("/api/devices",           HTTP_GET,  handle_devices_list);
    s_http.on("/api/device/rename",     HTTP_POST, handle_device_rename);
    s_http.on("/api/device/relearn",    HTTP_POST, handle_device_relearn);
    s_http.on("/api/device/delete",     HTTP_POST, handle_device_delete);
    s_http.on("/api/device/delete_all", HTTP_POST, handle_device_delete_all);

    // [Phase 2, step C] Door control + system settings
    s_http.on("/api/control/unlock",       HTTP_POST, handle_ctrl_unlock);
    s_http.on("/api/control/pair",         HTTP_POST, handle_ctrl_pair);
    s_http.on("/api/control/pair/status",  HTTP_GET,  handle_ctrl_pair_status);
    s_http.on("/api/sys/config",           HTTP_GET,  handle_sys_config);
    s_http.on("/api/sys/timeout",          HTTP_POST, handle_sys_timeout);
    s_http.on("/api/sys/loglevel",         HTTP_POST, handle_sys_loglevel);
    s_http.on("/api/sys/reboot",           HTTP_POST, handle_sys_reboot);
    s_http.on("/api/sys/factory_ble",      HTTP_POST, handle_sys_factory_ble);
    s_http.on("/api/sys/factory_all",      HTTP_POST, handle_sys_factory_all);

    // [Phase 2, step D] Log streaming
    s_http.on("/api/logs/tail",            HTTP_GET,  handle_logs_tail);

    // [Phase 2, step E] Web CLI echo
    s_http.on("/api/cli/exec",             HTTP_POST, handle_cli_exec);

    // [Phase 2, step F] Wi-Fi settings
    s_http.on("/api/wifi/config",          HTTP_GET,  handle_wifi_get);
    s_http.on("/api/wifi/config",          HTTP_POST, handle_wifi_set);
    s_http.on("/api/wifi/stealth",         HTTP_POST, handle_wifi_stealth);
    s_http.on("/api/wifi/reset",           HTTP_POST, handle_wifi_reset);

    // iPhone / macOS captive-portal check URLs
    s_http.on("/hotspot-detect.html",     HTTP_GET, handle_captive_redirect);
    s_http.on("/library/test/success.html", HTTP_GET, handle_captive_redirect);

    // Android captive-portal check URLs
    s_http.on("/generate_204",            HTTP_GET, handle_captive_redirect);
    s_http.on("/gen_204",                 HTTP_GET, handle_captive_redirect);
    s_http.on("/connecttest.txt",         HTTP_GET, handle_captive_redirect);
    s_http.on("/redirect",                HTTP_GET, handle_captive_redirect);

    // Windows captive-portal check URL
    s_http.on("/ncsi.txt",                HTTP_GET, handle_captive_redirect);

    // Fallback for every other path
    s_http.onNotFound(handle_not_found);

    s_http.begin();

    DBGE("[PORTAL] HTTP server started on port 80\n");
    DBGE("[PORTAL] DNS  server started on port 53 (captive hijack)\n");
    DBGE("[PORTAL] Free Heap after init: %u bytes\n", (unsigned)ESP.getFreeHeap());
}


// ═══════════════════════════════════════════════════════════
//  Loop (called on every pass)
// ═══════════════════════════════════════════════════════════
// Both processNextRequest() and handleClient() are non-blocking.
// They return at once if no request is waiting.
void wifi_portal_task() {
    s_dns.processNextRequest();
    s_http.handleClient();

    // [Phase 2, steps B/C/F] Handle scheduled reboots
    // The web response must go out before rebooting so the client gets the result.
    // Runs with about 1 s of margin: 100 ms loop × 10 counts.
    //
    // Each of the 3 flags is handled:
    //   1) s_pending_reboot_devreset : reset BLE devices only (Wi-Fi kept)
    //   2) s_pending_reboot_factory  : full reset (including BLE + Wi-Fi NVS)
    //   3) s_pending_reboot_sys      : plain reboot (all NVS kept)
    //
    // If several flags are set at once the priority is factory > devreset > sys
    // (the more destructive one is handled first)
    static uint8_t countdown = 10;
    if (s_pending_reboot_factory || s_pending_reboot_devreset || s_pending_reboot_sys) {
        if (countdown-- == 0) {
            if (s_pending_reboot_factory) {
                DBGE("[API] Executing FACTORY RESET (all)...\n");
                registry_delete_all();                  // delete the BLE device NVS
                NimBLEDevice::deleteAllBonds();         // delete the BT bonds
                // [Phase 2, step F] Also delete the Wi-Fi NVS → full return to the factory state
                // After the reboot wifi_config_init sees a first boot and saves the defaults.
                wifi_config_reset();
                utils_reboot("api factory all");
            } else if (s_pending_reboot_devreset) {
                DBGE("[API] Executing device reset...\n");
                registry_delete_all();
                NimBLEDevice::deleteAllBonds();
                // Wi-Fi kept — the user's SSID/PW stay
                utils_reboot("api device reset");
            } else {
                DBGE("[API] Executing reboot...\n");
                utils_reboot("api reboot");
            }
        }
    } else {
        // If every flag is off, reset the countdown (ready for reuse)
        countdown = 10;
    }
}


// ═══════════════════════════════════════════════════════════
//  Number of connected clients
// ═══════════════════════════════════════════════════════════
uint8_t wifi_portal_client_count() {
    return WiFi.softAPgetStationNum();
}
