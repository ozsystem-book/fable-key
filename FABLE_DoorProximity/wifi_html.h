#pragma once
/*
 * ============================================================
 *  FABLE Door Proximity
 *  wifi_html.h — HTML/CSS/JS constants (Phase 2, step A)
 *
 *  [Role of this file]
 *    Holds the huge string constant that keeps the captive-portal
 *    web page (HTML/CSS/JS) resident in flash (PROGMEM). Uses no RAM.
 *
 *  [Why keep it in a .h]
 *    The R"rawliteral(...)" string is expected to grow past 2,000
 *    lines; kept in wifi_portal.cpp it would bury the handler code.
 *    Split out, a designer or front-end developer only needs this file.
 *
 *  [Editing rules]
 *    When changing the HTML in this file, follow these rules:
 *      1. Manage every colour with CSS variables (--*) — required for themes
 *      2. Never use alert(), confirm() or prompt() — blocked in captive portals
 *      3. No overlays, modals or toasts — §2.1 UX principle
 *      4. Every interaction is an inline expand/edit with a local message
 *
 *  [Phase 2 change history]
 *    A: tab layout + dark/light theme + Status tab (current)
 *    B: add Devices tab
 *    C: door control + system settings tabs
 *    D: Log tab (SSE)
 *    E: CLI echo
 *    F: Wi-Fi settings (stealth/SSID/PW)
 * ============================================================
 */
#include <Arduino.h>

// The whole HTML page, resident in flash
// Sent with send_P() from handle_root() in wifi_portal.cpp
extern const char HTML_PAGE[] PROGMEM;
