/*
 * ============================================================
 *  FABLE Door Proximity
 *  wifi_html.cpp — HTML/CSS/JS implementation (Phase 2, step A)
 *
 *  [Design tokens]
 *    Every colour is managed as a CSS variable for dark/light theme switching.
 *    When the body.theme-light class is added, the light palette overrides them.
 *
 *    --bg          : background (outermost)
 *    --card        : card background
 *    --card-hover  : card on hover
 *    --fg          : main text
 *    --fg-dim      : secondary text (labels)
 *    --fg-mute     : barely visible text (footer)
 *    --border      : dividers
 *    --accent      : accent colour (active tab, links)
 *    --ok          : success/normal (green)
 *    --warn        : caution (orange)
 *    --err         : error (red)
 *
 *  [Layout]
 *    <body>
 *      <header>        — title + theme toggle
 *      <nav.tabs>      — 5 tab buttons
 *      <main>
 *        <section #tab-status>     — status (implemented)
 *        <section #tab-devices>    — devices (placeholder)
 *        <section #tab-control>    — control (placeholder)
 *        <section #tab-log>        — log (placeholder)
 *        <section #tab-settings>   — settings (placeholder)
 *      </main>
 *      <footer>        — connection info + heap summary
 *    </body>
 *
 *  [How tabs switch]
 *    Every tab is loaded into the DOM and shown/hidden with the .active class.
 *    No page reload. The tab is saved in localStorage when switching, so the
 *    last tab is kept after a refresh.
 * ============================================================
 */
#include "wifi_html.h"

// ※ A PROGMEM array must be declared as const char[] (not const char*)
const char HTML_PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="ko">
<head>
<meta charset="UTF-8">
<!-- 
  viewport-fit=cover  : use the area up to the iPhone notch
  maximum-scale=1.0   : stops iOS Safari zooming in automatically when an input is tapped
  (user-scalable=no is left out for accessibility — the user can still pinch-zoom)
-->
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,viewport-fit=cover">
<meta name="theme-color" content="#0f172a">
<title>FABLE Door Proximity</title>
<style>
  /* ═══════════════════════════════════════════════════════
     Design tokens — dark theme (default)
     ═══════════════════════════════════════════════════════ */
  :root {
    --bg:          #0f172a;
    --card:        #1e293b;
    --card-hover:  #293548;
    --fg:          #e2e8f0;
    --fg-dim:      #94a3b8;
    --fg-mute:     #64748b;
    --border:      rgba(255,255,255,0.06);
    --accent:      #38bdf8;
    --accent-bg:   rgba(56,189,248,0.12);
    --ok:          #22c55e;
    --warn:        #f59e0b;
    --err:         #ef4444;
    --shadow:      0 1px 3px rgba(0,0,0,0.3);
  }

  /* ═══════════════════════════════════════════════════════
     Design tokens — light theme overrides
     ═══════════════════════════════════════════════════════ */
  body.theme-light {
    --bg:          #f8fafc;
    --card:        #ffffff;
    --card-hover:  #f1f5f9;
    --fg:          #0f172a;
    --fg-dim:      #475569;
    --fg-mute:     #94a3b8;
    --border:      rgba(0,0,0,0.06);
    --accent:      #0284c7;
    --accent-bg:   rgba(2,132,199,0.08);
    --ok:          #16a34a;
    --warn:        #d97706;
    --err:         #dc2626;
    --shadow:      0 1px 3px rgba(0,0,0,0.08);
  }

  /* ═══════════════════════════════════════════════════════
     Global reset + base typography
     ═══════════════════════════════════════════════════════ */
  * { box-sizing: border-box; }
  html, body { margin: 0; padding: 0; }

  /* 
    [Preventing iOS scroll jumps — body level]
    iOS Safari tries to "preserve" the scroll position automatically when the
    DOM changes, but in the captive-portal WebView this preservation algorithm
    misbehaves and the scroll jumps. Declaring scroll-behavior: auto and setting
    overflow-anchor to none switches automatic anchoring off altogether.
    (The log viewer manages its scrolling explicitly inside)
  */
  html, body {
    scroll-behavior: auto !important;
    overflow-anchor: none;
  }

  body {
    font-family: -apple-system, BlinkMacSystemFont, "SF Pro",
                 "Apple SD Gothic Neo", "Noto Sans KR", sans-serif;
    background: var(--bg);
    color: var(--fg);
    /* 
      [Preventing iOS scroll jumps]
      Before : min-height: 100vh
      Problem: iOS Safari's 100vh is "based on the address bar hidden", so it is larger
               than the visible area. As log polling keeps changing the DOM, iOS
               recalculates the address bar state, the body height sways, and the
               scroll jumps by itself with no user input.
               Result: the top title bar is hidden periodically and the screen lurches.
      Fix    : remove min-height altogether. The body takes only the height of its content.
               The background colour is also set on html so no empty area shows during scroll bounce.
    */
    padding: 16px 16px 24px 16px;
    /* smooth transition when switching themes, but short, since a long one gets in the way */
    transition: background-color 0.2s ease, color 0.2s ease;
    /* stops the body springing out of its container during iOS momentum scrolling */
    overscroll-behavior-y: contain;
  }
  /* give html the same background as body — covers the empty background during iOS momentum scrolling */
  html { background: var(--bg); }
  html.theme-light { background: #f5f6f8; }

  /* ═══════════════════════════════════════════════════════
     Header — title + theme toggle
     ═══════════════════════════════════════════════════════ */
  header {
    display: flex; justify-content: space-between; align-items: center;
    margin-bottom: 14px;
  }
  header .title { display: flex; flex-direction: column; }
  header h1 {
    font-size: 20px; font-weight: 700;
    margin: 0; line-height: 1.2;
  }
  header .sub {
    color: var(--fg-mute); font-size: 12px; margin-top: 2px;
  }
  /* Theme toggle button — a compact round button */
  .theme-btn {
    background: var(--card); color: var(--fg);
    border: 1px solid var(--border);
    width: 38px; height: 38px; border-radius: 50%;
    font-size: 16px; cursor: pointer;
    display: flex; align-items: center; justify-content: center;
    transition: background-color 0.15s ease, transform 0.1s ease;
  }
  .theme-btn:active { transform: scale(0.94); }
  .theme-btn:hover { background: var(--card-hover); }

  /* ═══════════════════════════════════════════════════════
     Tab navigation — horizontally scrollable (for narrow screens)
     ═══════════════════════════════════════════════════════ */
  nav.tabs {
    display: flex; gap: 4px;
    margin-bottom: 14px;
    /* scroll horizontally if the tabs are cut off on a narrow screen */
    overflow-x: auto;
    -webkit-overflow-scrolling: touch;
    /* hide the scrollbar (not shown on iOS by default, but to be sure) */
    scrollbar-width: none;
    padding-bottom: 2px; /* keeps the underline from being clipped */
  }
  nav.tabs::-webkit-scrollbar { display: none; }

  .tab {
    flex-shrink: 0;
    background: transparent; color: var(--fg-dim);
    border: none; padding: 10px 14px;
    font-size: 14px; font-weight: 500;
    cursor: pointer; border-radius: 8px;
    transition: background-color 0.15s, color 0.15s;
    white-space: nowrap;
  }
  .tab:hover { background: var(--card-hover); }
  .tab.active {
    background: var(--accent-bg); color: var(--accent);
  }

  /* ═══════════════════════════════════════════════════════
     Main content area — tab switching
     ═══════════════════════════════════════════════════════ */
  main { display: block; }
  section.tab-panel { display: none; }
  section.tab-panel.active { display: block; }

  /* ═══════════════════════════════════════════════════════
     Card component
     ═══════════════════════════════════════════════════════ */
  .card {
    background: var(--card);
    border-radius: 12px;
    padding: 16px 18px;
    margin-bottom: 12px;
    box-shadow: var(--shadow);
  }
  .card h2 {
    font-size: 13px; font-weight: 600;
    margin: 0 0 10px 0;
    color: var(--accent);
    text-transform: uppercase; letter-spacing: 0.6px;
  }
  .row {
    display: flex; justify-content: space-between; align-items: center;
    padding: 8px 0;
    border-bottom: 1px solid var(--border);
    gap: 12px;
  }
  .row:last-child { border-bottom: none; }
  .k { color: var(--fg-dim); font-size: 13px; flex-shrink: 0; }
  .v {
    font-family: "SF Mono", "Menlo", Consolas, monospace;
    font-size: 14px; font-weight: 500;
    color: var(--fg);
    text-align: right;
    word-break: break-all;
  }

  /* ═══════════════════════════════════════════════════════
     Status elements (dot + badge)
     ═══════════════════════════════════════════════════════ */
  .dot {
    display: inline-block;
    width: 8px; height: 8px;
    border-radius: 50%;
    margin-right: 6px;
    vertical-align: middle;
  }
  .dot.ok   { background: var(--ok);   box-shadow: 0 0 6px var(--ok); }
  .dot.warn { background: var(--warn); box-shadow: 0 0 6px var(--warn); }
  .dot.err  { background: var(--err);  box-shadow: 0 0 6px var(--err); }

  /* ═══════════════════════════════════════════════════════
     Placeholder — tabs not implemented yet
     ═══════════════════════════════════════════════════════ */
  .placeholder {
    text-align: center;
    padding: 48px 16px;
    color: var(--fg-mute);
  }
  .placeholder .icon {
    font-size: 32px; margin-bottom: 12px;
    opacity: 0.5;
  }
  .placeholder .msg {
    font-size: 14px; margin-bottom: 4px;
  }
  .placeholder .sub {
    font-size: 12px; color: var(--fg-mute);
  }

  /* ═══════════════════════════════════════════════════════
     Footer — fixed information at the bottom
     ═══════════════════════════════════════════════════════ */
  footer {
    text-align: center;
    color: var(--fg-mute);
    font-size: 11px;
    margin-top: 20px;
    padding: 12px 0;
  }

  /* ═══════════════════════════════════════════════════════
     [Step B] Card header + icon button
     ═══════════════════════════════════════════════════════ */
  .card-header {
    display: flex; align-items: center; justify-content: space-between;
    margin-bottom: 10px;
  }
  .card-header h2 { margin: 0; }

  .btn-icon {
    background: transparent; color: var(--fg-dim);
    border: 1px solid var(--border);
    width: 32px; height: 32px; border-radius: 8px;
    font-size: 14px; cursor: pointer;
    display: flex; align-items: center; justify-content: center;
    transition: background 0.15s, color 0.15s;
  }
  .btn-icon:active { transform: scale(0.94); }
  .btn-icon:hover { background: var(--card-hover); color: var(--fg); }

  /* ═══════════════════════════════════════════════════════
     [Step B] Buttons
     ═══════════════════════════════════════════════════════ */
  .btn-primary, .btn-secondary, .btn-danger {
    padding: 8px 16px; border-radius: 8px; border: none;
    font-size: 13px; font-weight: 500; cursor: pointer;
    transition: filter 0.15s, transform 0.1s;
    font-family: inherit;
  }
  .btn-primary   { background: var(--accent);   color: #fff; }
  .btn-secondary { background: var(--card-hover); color: var(--fg); }
  .btn-danger    { background: var(--err);      color: #fff; }
  .btn-primary:active, .btn-secondary:active, .btn-danger:active { transform: scale(0.96); }
  .btn-primary:hover, .btn-danger:hover { filter: brightness(1.1); }
  .btn-secondary:hover { filter: brightness(1.2); }
  .btn-primary:disabled, .btn-danger:disabled {
    opacity: 0.5; cursor: not-allowed; filter: none; transform: none;
  }

  /* ═══════════════════════════════════════════════════════
     [Step B] Device card item
     ═══════════════════════════════════════════════════════ */
  .dev-item {
    padding: 14px 0;
    border-bottom: 1px solid var(--border);
  }
  .dev-item:last-child { border-bottom: none; }

  .dev-item-head {
    display: flex; align-items: center; gap: 10px;
    margin-bottom: 8px;
  }
  .dev-idx {
    background: var(--card-hover); color: var(--fg-dim);
    padding: 2px 8px; border-radius: 6px;
    font-size: 11px; font-family: monospace;
    flex-shrink: 0;
  }
  .dev-name {
    font-size: 15px; font-weight: 500; color: var(--fg);
    flex-grow: 1; word-break: break-all;
  }
  .dev-edit-btn {
    background: transparent; color: var(--fg-dim);
    border: none; cursor: pointer; font-size: 12px;
    padding: 4px 8px; border-radius: 6px;
    flex-shrink: 0;
  }
  .dev-edit-btn:hover { background: var(--card-hover); color: var(--fg); }

  /* inline edit mode */
  .dev-edit-row {
    display: flex; gap: 6px; align-items: center;
    margin-bottom: 8px;
  }
  .dev-edit-row input {
    flex-grow: 1;
    background: var(--bg); color: var(--fg);
    border: 1px solid var(--border); border-radius: 6px;
    padding: 6px 10px; font-size: 14px;
    font-family: inherit;
  }
  .dev-edit-row input:focus {
    outline: none; border-color: var(--accent);
  }

  .dev-details {
    display: flex; gap: 12px; flex-wrap: wrap;
    color: var(--fg-dim); font-size: 12px;
    font-family: "SF Mono", Menlo, Consolas, monospace;
    margin-bottom: 10px;
  }
  .dev-detail {
    display: flex; align-items: center; gap: 4px;
  }
  .dev-detail.near .dot-inline { background: var(--ok); box-shadow: 0 0 4px var(--ok); }
  .dev-detail.far  .dot-inline { background: var(--fg-mute); }
  .dot-inline {
    display: inline-block; width: 6px; height: 6px;
    border-radius: 50%;
  }
  .dev-detail.learning {
    color: var(--warn);
  }

  .dev-actions {
    display: flex; gap: 6px; flex-wrap: wrap;
  }
  .dev-actions button { font-size: 12px; padding: 6px 12px; }

  /* ═══════════════════════════════════════════════════════
     [Step B] Confirmation area (inline expansion) — follows the §2.1 UX principle
     ═══════════════════════════════════════════════════════ */
  .confirm-box {
    margin-top: 12px; padding: 14px;
    background: var(--bg);
    border: 1px solid var(--warn);
    border-radius: 10px;
  }
  .confirm-title {
    font-size: 13px; font-weight: 600;
    color: var(--warn);
    margin-bottom: 8px;
  }
  .confirm-body {
    font-size: 13px; color: var(--fg-dim);
    line-height: 1.5; margin-bottom: 12px;
  }
  .confirm-actions {
    display: flex; gap: 8px; justify-content: flex-end;
  }

  /* ═══════════════════════════════════════════════════════
     [Step B] Local message (success/error, shown inside the card)
     ═══════════════════════════════════════════════════════ */
  .local-msg {
    margin-top: 10px; padding: 8px 12px; border-radius: 8px;
    font-size: 13px; display: none;
  }
  .local-msg.show { display: block; }
  .local-msg.ok   { background: rgba(34,197,94,0.12); color: var(--ok); }
  .local-msg.err  { background: rgba(239,68,68,0.12); color: var(--err); }
  .local-msg.info { background: var(--accent-bg);    color: var(--accent); }

  /* ═══════════════════════════════════════════════════════
     [Step B] Danger section highlight
     ═══════════════════════════════════════════════════════ */
  .danger-card h2 { color: var(--err); }
  .danger-desc {
    font-size: 12px; color: var(--fg-dim);
    margin-bottom: 10px;
  }
  .danger-actions {
    display: flex; justify-content: flex-end;
  }

  /* ═══════════════════════════════════════════════════════
     [Step C] Control tab — hero button
     ═══════════════════════════════════════════════════════ */
  .big-action {
    display: flex; justify-content: center;
    margin: 10px 0;
  }
  .btn-hero {
    background: var(--accent); color: #fff;
    border: none; cursor: pointer;
    width: 100%; padding: 20px;
    border-radius: 14px;
    display: flex; flex-direction: column;
    align-items: center; gap: 8px;
    font-family: inherit;
    transition: filter 0.15s, transform 0.1s;
  }
  .btn-hero:active { transform: scale(0.97); }
  .btn-hero:hover { filter: brightness(1.08); }
  .btn-hero:disabled {
    opacity: 0.5; cursor: not-allowed; filter: none; transform: none;
  }
  .hero-icon { font-size: 32px; }
  .hero-label { font-size: 15px; font-weight: 600; }

  /* ═══════════════════════════════════════════════════════
     [Step C] Card description + button row
     ═══════════════════════════════════════════════════════ */
  .card-desc {
    font-size: 12px; color: var(--fg-dim);
    line-height: 1.5;
    margin-bottom: 12px;
  }
  .btn-row {
    display: flex; gap: 8px; align-items: center;
    flex-wrap: wrap;
  }
  .pair-countdown {
    color: var(--warn); font-size: 14px;
    font-family: "SF Mono", Menlo, monospace;
  }

  /* ═══════════════════════════════════════════════════════
     [Step C] Slider
     ═══════════════════════════════════════════════════════ */
  .slider-row {
    display: flex; align-items: center; gap: 12px;
    margin-bottom: 12px;
  }
  .slider-row input[type="range"] {
    flex-grow: 1;
    -webkit-appearance: none; appearance: none;
    height: 6px; border-radius: 3px;
    background: var(--card-hover);
    outline: none;
  }
  .slider-row input[type="range"]::-webkit-slider-thumb {
    -webkit-appearance: none; appearance: none;
    width: 20px; height: 20px;
    border-radius: 50%; background: var(--accent);
    cursor: pointer; border: 2px solid var(--card);
  }
  .slider-row input[type="range"]::-moz-range-thumb {
    width: 20px; height: 20px;
    border-radius: 50%; background: var(--accent);
    cursor: pointer; border: 2px solid var(--card);
  }
  .slider-value {
    font-family: "SF Mono", Menlo, monospace;
    font-size: 14px; font-weight: 600;
    color: var(--fg); min-width: 60px;
    text-align: right;
  }

  /* ═══════════════════════════════════════════════════════
     [Step C] Segmented control (log level)
     ═══════════════════════════════════════════════════════ */
  .seg {
    display: flex; flex-wrap: wrap; gap: 4px;
    margin-bottom: 10px;
  }
  .seg-btn {
    flex-grow: 1; flex-basis: calc(33% - 4px);
    padding: 8px 10px;
    background: var(--card-hover); color: var(--fg-dim);
    border: none; border-radius: 8px;
    font-size: 11px; font-family: "SF Mono", Menlo, monospace;
    cursor: pointer;
    transition: background 0.15s, color 0.15s;
  }
  .seg-btn:hover { background: var(--bg); }
  .seg-btn.active {
    background: var(--accent); color: #fff;
  }

  /* ═══════════════════════════════════════════════════════
     [Step C] Factory options (two-level split UI)
     ═══════════════════════════════════════════════════════ */
  .factory-option {
    padding: 12px 0;
    border-bottom: 1px solid var(--border);
  }
  .factory-option:last-child { border-bottom: none; padding-bottom: 0; }
  .factory-option:first-of-type { padding-top: 0; }

  .factory-option-head {
    display: flex; align-items: baseline; gap: 8px;
    margin-bottom: 6px; flex-wrap: wrap;
  }
  .factory-label {
    font-weight: 600; color: var(--fg);
    font-size: 14px;
  }
  .factory-sub {
    color: var(--fg-mute); font-size: 11px;
  }
  .factory-desc {
    color: var(--fg-dim); font-size: 12px;
    line-height: 1.5; margin-bottom: 10px;
  }

  /* ═══════════════════════════════════════════════════════
     [Step D] Log tab
     ═══════════════════════════════════════════════════════ */
  .log-ctrl-card {
    padding: 12px 14px;
  }
  .log-ctrl-row {
    display: flex; align-items: center; gap: 12px;
    flex-wrap: wrap;
    margin-bottom: 8px;
  }
  .log-ctrl-row:last-child { margin-bottom: 0; }

  .log-toggle {
    display: flex; align-items: center; gap: 6px;
    color: var(--fg-dim); font-size: 13px;
    cursor: pointer; user-select: none;
  }
  .log-toggle input[type="checkbox"] {
    -webkit-appearance: none; appearance: none;
    width: 14px; height: 14px;
    border: 2px solid var(--fg-mute); border-radius: 3px;
    background: transparent;
    cursor: pointer;
    position: relative;
    flex-shrink: 0;
  }
  .log-toggle input[type="checkbox"]:checked {
    background: var(--accent); border-color: var(--accent);
  }
  .log-toggle input[type="checkbox"]:checked::after {
    content: "✓";
    color: #fff; font-size: 10px; font-weight: 700;
    position: absolute;
    left: 1px; top: -3px;
  }

  .log-stat {
    margin-left: auto;
    color: var(--fg-mute); font-size: 11px;
    font-family: "SF Mono", Menlo, monospace;
  }
  .log-gap-msg {
    color: var(--warn); font-size: 11px;
  }

  .log-viewer-card {
    padding: 0;  /* so the inner viewer fills it */
    overflow: hidden;
  }
  .log-viewer {
    /* 
      [Preventing iOS scroll jumps]
      Before : max-height: 55vh, min-height: 300px
      Problem: on iOS vh is recalculated as the address bar changes → the log viewer
               size changes periodically → the scroll position jumps
      Fix    : changed to a fixed 420px. A suitable size on every iPhone, and
               stable because the value never changes.
    */
    height: 420px;
    overflow-y: auto;
    padding: 10px 12px;
    font-family: "SF Mono", Menlo, Consolas, monospace;
    font-size: 11px;
    line-height: 1.5;
    background: var(--bg);
    /* iOS momentum scrolling */
    -webkit-overflow-scrolling: touch;
    /* keep the inner scroll from propagating to the outer (body) scroll at its end — prevents jumps */
    overscroll-behavior: contain;
    /* 
      [CSS containment — the decisive layout isolation]
      Promises the browser that layout/style/size/paint changes inside this
      element do not affect the outer document. Even when logs are added to the
      DOM every 300 ms, the whole document layout is not recalculated.
      - layout: this element's layout changes do not affect the outside
      - style: CSS counters etc. do not affect the outside
      - size: children's size changes do not affect its own size
        (the height is fixed, so this promise can be kept)
      - paint: children are not rendered outside this box
      All four together make the strict keyword.
    */
    contain: strict;
  }
  .log-empty {
    color: var(--fg-mute);
    text-align: center;
    padding: 40px 10px;
    font-size: 12px;
  }
  .log-line {
    /* one line = flex: [time] [content] */
    display: flex; gap: 8px;
    padding: 2px 0;
    border-left: 2px solid transparent;
    padding-left: 6px;
    word-break: break-all;
  }
  .log-line .ts {
    color: var(--fg-mute);
    flex-shrink: 0;
    font-size: 10px;
  }
  .log-line .body {
    color: var(--fg-dim);
    flex-grow: 1;
    white-space: pre-wrap;
  }
  /* highlight by log level (simple prefix pattern matching) */
  .log-line.lvl-err  .body { color: var(--err); }
  .log-line.lvl-err  { border-left-color: var(--err); }
  .log-line.lvl-warn .body { color: var(--warn); }
  .log-line.lvl-warn { border-left-color: var(--warn); }
  .log-line.lvl-ok   .body { color: var(--ok); }
  .log-line.lvl-info { border-left-color: var(--accent); }

  /* ═══════════════════════════════════════════════════════
     [Step E] CLI input
     ═══════════════════════════════════════════════════════ */
  .cli-card {
    padding: 12px 14px;
  }
  .cli-row {
    display: flex; align-items: center; gap: 8px;
    background: var(--bg);
    border: 1px solid var(--border);
    border-radius: 8px;
    padding: 6px 10px;
    transition: border-color 0.15s;
    /* stops iOS scrolling to "force" the input into view */
    scroll-margin: 0;
    overscroll-behavior: contain;
  }
  .cli-row:focus-within {
    border-color: var(--accent);
  }
  .cli-prompt {
    color: var(--accent);
    font-family: "SF Mono", Menlo, Consolas, monospace;
    font-size: 14px; font-weight: 700;
    flex-shrink: 0;
  }
  #cli-input {
    flex-grow: 1;
    background: transparent; color: var(--fg);
    border: none; outline: none;
    font-family: "SF Mono", Menlo, Consolas, monospace;
    /* iOS Safari zooms in on focus when an input's font-size < 16px.
       Setting 16px or more prevents the zoom. The monospace text looks a
       little large, but it is actually easier to type on mobile. */
    font-size: 16px;
    padding: 4px 0;
    min-width: 0;
  }
  #cli-input::placeholder {
    color: var(--fg-mute); font-style: italic;
  }
  #cli-send-btn {
    flex-shrink: 0;
    padding: 6px 12px;
    font-size: 12px;
  }

  .cli-hint {
    margin-top: 8px;
    display: flex; justify-content: space-between;
    flex-wrap: wrap; gap: 6px;
    font-size: 10px; color: var(--fg-mute);
    align-items: center;
  }
  .cli-quick {
    display: flex; gap: 4px; align-items: center;
  }
  .cli-chip {
    background: var(--card-hover); color: var(--fg-dim);
    border: none; cursor: pointer;
    font-family: "SF Mono", Menlo, monospace;
    font-size: 10px; padding: 3px 8px;
    border-radius: 4px;
  }
  .cli-chip:hover { background: var(--accent-bg); color: var(--accent); }
  .cli-chip:active { transform: scale(0.94); }

  /* ═══════════════════════════════════════════════════════
     [Step F] Wi-Fi settings tab
     ═══════════════════════════════════════════════════════ */

  /* Wi-Fi settings row */
  .wifi-row {
    padding: 12px 0;
    border-bottom: 1px solid var(--border);
  }
  .wifi-row:last-child { border-bottom: none; padding-bottom: 0; }
  .wifi-row:first-of-type { padding-top: 4px; }

  .wifi-label {
    font-size: 12px; color: var(--fg-mute);
    font-weight: 500;
    margin-bottom: 6px;
  }
  .wifi-value {
    display: flex; align-items: center; gap: 8px;
    flex-wrap: wrap;
    font-family: "SF Mono", Menlo, Consolas, monospace;
    font-size: 14px; color: var(--fg);
  }
  .wifi-value > span:first-child {
    flex-grow: 1; word-break: break-all;
  }

  .wifi-default-tag {
    background: var(--accent-bg); color: var(--accent);
    font-size: 10px; font-family: inherit;
    padding: 2px 6px; border-radius: 4px;
    font-weight: 600;
    flex-shrink: 0;
  }
  .wifi-hint {
    color: var(--fg-mute); font-size: 11px;
    font-family: -apple-system, sans-serif;
  }

  /* mini button (edit-link style) */
  .btn-mini {
    background: transparent; color: var(--accent);
    border: none; cursor: pointer;
    font-size: 12px; padding: 4px 8px;
    border-radius: 6px;
    font-family: inherit;
    flex-shrink: 0;
  }
  .btn-mini:hover { background: var(--accent-bg); }
  .btn-mini:active { transform: scale(0.94); }

  /* edit mode */
  .wifi-edit {
    margin-top: 6px;
    padding: 12px;
    background: var(--bg);
    border: 1px solid var(--border);
    border-radius: 8px;
  }
  .wifi-edit input[type="text"],
  .wifi-edit input[type="password"] {
    width: 100%;
    background: var(--card);
    color: var(--fg);
    border: 1px solid var(--border);
    border-radius: 6px;
    padding: 8px 10px;
    font-size: 16px;  /* prevents iOS auto-zoom */
    font-family: "SF Mono", Menlo, Consolas, monospace;
    margin-bottom: 8px;
    box-sizing: border-box;
  }
  .wifi-edit input:focus {
    outline: none;
    border-color: var(--accent);
  }
  .wifi-edit-actions {
    display: flex; gap: 8px; justify-content: flex-end;
    margin-top: 4px;
  }

  /* segmented control for channel selection (1-13) */
  .seg-channel {
    display: grid;
    grid-template-columns: repeat(7, 1fr);
    gap: 4px;
    margin-bottom: 8px;
  }
  .seg-channel .seg-btn {
    padding: 6px 0;
    font-size: 12px;
    flex: none;
  }

  /* stealth status display */
  .stealth-row {
    display: flex; align-items: center; gap: 10px;
    margin-top: 8px;
  }
  .stealth-label { font-size: 13px; color: var(--fg-dim); }
  .stealth-status {
    font-family: "SF Mono", Menlo, monospace;
    font-size: 13px; font-weight: 600;
    padding: 3px 10px; border-radius: 6px;
    flex-grow: 1;
  }
  .stealth-status.on  { background: rgba(234,179,8,0.12); color: var(--warn); }
  .stealth-status.off { background: var(--card-hover); color: var(--fg-dim); }
</style>
</head>
<body>

<!-- ═══════════════════════════════════════════════════
     Header
     ═══════════════════════════════════════════════════ -->
<header>
  <div class="title">
    <h1>FABLE Door Proximity</h1>
    <div class="sub" id="sub-ssid">FABLE-XXXXXXXX</div>
  </div>
  <button class="theme-btn" id="theme-btn" title="Toggle theme">🌙</button>
</header>

<!-- ═══════════════════════════════════════════════════
     Tab navigation
     ═══════════════════════════════════════════════════ -->
<nav class="tabs" id="tabs">
  <button class="tab active" data-tab="status">   Status   </button>
  <button class="tab"        data-tab="devices">  Devices  </button>
  <button class="tab"        data-tab="control">  Control  </button>
  <button class="tab"        data-tab="log">      Log      </button>
  <button class="tab"        data-tab="settings"> Settings </button>
</nav>

<!-- ═══════════════════════════════════════════════════
     Main — tab contents
     ═══════════════════════════════════════════════════ -->
<main>

  <!-- Tab: Status -->
  <section class="tab-panel active" id="tab-status">
    <div class="card">
      <h2>System</h2>
      <div class="row"><span class="k">Free Heap</span>       <span class="v" id="s-heap">—</span></div>
      <div class="row"><span class="k">Min Free Heap</span>   <span class="v" id="s-minheap">—</span></div>
      <div class="row"><span class="k">Uptime</span>          <span class="v" id="s-uptime">—</span></div>
      <div class="row"><span class="k">Firmware</span>           <span class="v" id="s-fw">—</span></div>
    </div>

    <div class="card">
      <h2>Wireless</h2>
      <div class="row">
        <span class="k">BLE</span>
        <span class="v"><span class="dot ok"></span>Scanning</span>
      </div>
      <div class="row"><span class="k">Wi-Fi clients</span>    <span class="v" id="s-clients">—</span></div>
      <div class="row"><span class="k">SSID</span>            <span class="v" id="s-ssid">—</span></div>
    </div>
  </section>

  <!-- Tab: Devices (step B) -->
  <section class="tab-panel" id="tab-devices">
    <div class="card">
      <div class="card-header">
        <h2 id="dev-heading">Registered devices · —</h2>
        <button class="btn-icon" id="dev-refresh" title="Refresh">↻</button>
      </div>
      <div id="dev-list">
        <div class="placeholder" style="padding:24px;">
          <div class="sub">Loading...</div>
        </div>
      </div>
    </div>

    <!-- Delete-all section — every confirmation is an inline expansion -->
    <div class="card danger-card">
      <h2>Delete all</h2>
      <div class="danger-desc">Deletes every registered device and reboots.</div>
      <div class="danger-actions">
        <button class="btn-danger" id="dev-del-all-btn">Delete all</button>
      </div>
      <!-- Confirmation area (inline expansion, hidden initially) -->
      <div class="confirm-box" id="dev-del-all-confirm" style="display:none;">
        <div class="confirm-title">⚠️ Confirmation needed</div>
        <div class="confirm-body">
          Every registered iPhone / Apple Watch will be deleted.
          This cannot be undone.
          <br>The device reboots after deleting.
        </div>
        <div class="confirm-actions">
          <button class="btn-secondary" id="dev-del-all-cancel">Cancel</button>
          <button class="btn-danger"    id="dev-del-all-yes">Delete</button>
        </div>
      </div>
      <div class="local-msg" id="dev-del-all-msg"></div>
    </div>
  </section>

  <!-- Tab: Control (step C) -->
  <section class="tab-panel" id="tab-control">
    <!-- Manual door open -->
    <div class="card">
      <h2>Door control</h2>
      <div class="big-action">
        <button class="btn-hero" id="ctrl-unlock">
          <span class="hero-icon">🔓</span>
          <span class="hero-label">Open door manually</span>
        </button>
      </div>
      <div class="local-msg" id="ctrl-unlock-msg"></div>
    </div>

    <!-- Pairing mode -->
    <div class="card">
      <h2>Pairing mode</h2>
      <div class="card-desc">
        Register a new iPhone / Apple Watch. Within 60 s of starting, tap
        <b>FABLE-4189E2E0-KEY</b> in the phone's Bluetooth settings.
      </div>
      <div class="btn-row">
        <button class="btn-primary" id="ctrl-pair-btn">Start pairing</button>
        <span class="pair-countdown" id="ctrl-pair-count"></span>
      </div>
      <div class="local-msg" id="ctrl-pair-msg"></div>
    </div>

    <!-- Re-trigger suppression time -->
    <div class="card">
      <h2>Re-trigger suppression</h2>
      <div class="card-desc">
        Blocks re-triggering for this long after the door opens, so the door
        does not open repeatedly while an iPhone stays nearby.
      </div>
      <div class="slider-row">
        <input type="range" id="sys-timeout-slider" min="1" max="60" step="1">
        <span class="slider-value" id="sys-timeout-val">— s</span>
      </div>
      <div class="btn-row">
        <button class="btn-primary" id="sys-timeout-save">Save</button>
      </div>
      <div class="local-msg" id="sys-timeout-msg"></div>
    </div>

    <!-- Log level -->
    <div class="card">
      <h2>Log level</h2>
      <div class="card-desc">
        Detail of the serial/web log. INFO for normal use; DEBUG or above recommended when diagnosing problems.
      </div>
      <div class="seg">
        <button class="seg-btn" data-loglevel="0">0 · NONE</button>
        <button class="seg-btn" data-loglevel="1">1 · ERR</button>
        <button class="seg-btn" data-loglevel="2">2 · INFO</button>
        <button class="seg-btn" data-loglevel="3">3 · DEBUG</button>
        <button class="seg-btn" data-loglevel="4">4 · VRB</button>
        <button class="seg-btn" data-loglevel="5">5 · ALL</button>
      </div>
      <div class="local-msg" id="sys-loglevel-msg"></div>
    </div>

    <!-- Reboot -->
    <div class="card">
      <h2>Reboot</h2>
      <div class="card-desc">Restarts the device. Registered devices and settings are kept.</div>
      <div class="btn-row">
        <button class="btn-secondary" id="sys-reboot-btn">Reboot</button>
      </div>
      <div class="confirm-box" id="sys-reboot-confirm" style="display:none;">
        <div class="confirm-title">Reboot now?</div>
        <div class="confirm-body">The connection drops briefly. You can reconnect in about 5-10 seconds.</div>
        <div class="confirm-actions">
          <button class="btn-secondary" data-action="reboot-cancel">Cancel</button>
          <button class="btn-primary"   data-action="reboot-yes">Reboot</button>
        </div>
      </div>
      <div class="local-msg" id="sys-reboot-msg"></div>
    </div>

    <!-- Factory reset — two levels offered -->
    <div class="card danger-card">
      <h2>Reset</h2>
      <div class="danger-desc">
        There are two reset options. Choose one below.
      </div>

      <!-- Option 1: BLE devices only -->
      <div class="factory-option">
        <div class="factory-option-head">
          <span class="factory-label">📱 Reset BLE devices only</span>
          <span class="factory-sub">Wi-Fi settings kept</span>
        </div>
        <div class="factory-desc">
          Deletes every registered iPhone / Apple Watch. The Wi-Fi connection details
          (SSID/password) are kept. Use when re-registering the family or replacing devices.
        </div>
        <div class="btn-row">
          <button class="btn-danger" id="factory-ble-btn">Reset BLE devices</button>
        </div>
        <div class="confirm-box" id="factory-ble-confirm" style="display:none;">
          <div class="confirm-title">⚠️ Delete all BLE devices?</div>
          <div class="confirm-body">Every registered iPhone/Watch is deleted and the device reboots. Wi-Fi is kept.</div>
          <div class="confirm-actions">
            <button class="btn-secondary" data-action="factory-ble-cancel">Cancel</button>
            <button class="btn-danger"    data-action="factory-ble-yes">Reset</button>
          </div>
        </div>
        <div class="local-msg" id="factory-ble-msg"></div>
      </div>

      <!-- Option 2: full reset -->
      <div class="factory-option">
        <div class="factory-option-head">
          <span class="factory-label">🏭 Full reset</span>
          <span class="factory-sub">Factory state</span>
        </div>
        <div class="factory-desc">
          Deletes BLE devices + every setting, returning to the factory state.
          The Wi-Fi SSID, password, channel and stealth are all restored to defaults too.
        </div>
        <div class="btn-row">
          <button class="btn-danger" id="factory-all-btn">Full reset</button>
        </div>
        <div class="confirm-box" id="factory-all-confirm" style="display:none;">
          <div class="confirm-title">⚠️⚠️ Full reset warning</div>
          <div class="confirm-body">
            This returns every setting to the factory state.
            <br>The BLE device list + door settings + (future Wi-Fi settings) are all deleted.
            <br><b>This cannot be undone.</b>
          </div>
          <div class="confirm-actions">
            <button class="btn-secondary" data-action="factory-all-cancel">Cancel</button>
            <button class="btn-danger"    data-action="factory-all-yes">Full reset</button>
          </div>
        </div>
        <div class="local-msg" id="factory-all-msg"></div>
      </div>
    </div>
  </section>

  <!-- Tab: Log (step D) -->
  <section class="tab-panel" id="tab-log">
    <!-- Log control bar -->
    <div class="card log-ctrl-card">
      <div class="log-ctrl-row">
        <label class="log-toggle">
          <input type="checkbox" id="log-autoscroll" checked>
          <span>Auto-scroll</span>
        </label>
        <label class="log-toggle">
          <input type="checkbox" id="log-paused">
          <span>Pause</span>
        </label>
        <span class="log-stat" id="log-stat">—</span>
      </div>
      <div class="log-ctrl-row">
        <button class="btn-secondary" id="log-clear">Clear</button>
        <span class="log-gap-msg" id="log-gap-msg"></span>
      </div>
    </div>

    <!-- Log viewer -->
    <div class="card log-viewer-card">
      <div class="log-viewer" id="log-viewer">
        <div class="log-empty">Waiting for logs...</div>
      </div>
    </div>

    <!-- [Step E] CLI input -->
    <div class="card cli-card">
      <div class="cli-row">
        <span class="cli-prompt">&gt;</span>
        <!-- 
          Preventing iOS Safari auto-zoom:
          - font-size:16px (CSS) blocks zooming on focus
          - viewport maximum-scale=1 as a second defence
          - autocomplete/autocapitalize/autocorrect/spellcheck all off
          - inputmode="text" : prevents switching to a numeric keypad etc.
          - enterkeyhint="send" : labels the Enter key "send" (iOS 13+)

          [Preventing automatic focus theft]
          - JS calls blur explicitly right after the initial load
          - focus theft triggered by log polling is blocked by "blur unless the
            user deliberately tapped it" logic
          - a readonly trick was tried and removed — iOS showed only the selection
            menu (paste/autofill) and never the keyboard
        -->
        <input type="text" id="cli-input"
               placeholder="Enter a command (e.g. list, help, status)"
               autocomplete="off" autocapitalize="off"
               autocorrect="off" spellcheck="false"
               inputmode="text" enterkeyhint="send">
        <button class="btn-secondary" id="cli-send-btn">Run</button>
      </div>
      <div class="cli-hint">
        <span>↑↓ previous commands · Tab to complete</span>
        <span class="cli-quick">
          Quick commands:
          <button class="cli-chip" data-cmd="list">list</button>
          <button class="cli-chip" data-cmd="status">status</button>
          <button class="cli-chip" data-cmd="help">help</button>
        </span>
      </div>
    </div>
  </section>

  <!-- Tab: Settings — Wi-Fi AP settings (SSID/password/channel/stealth/reset) -->
  <section class="tab-panel" id="tab-settings">
    <!-- Wi-Fi settings card -->
    <div class="card">
      <h2>Wi-Fi settings</h2>
      <div class="card-desc">
        The device reboots after a change. Reconnect to the new SSID.
      </div>

      <!-- SSID -->
      <div class="wifi-row">
        <div class="wifi-label">SSID</div>
        <div class="wifi-value" data-field="ssid-view">
          <span id="wifi-ssid-display">—</span>
          <span class="wifi-default-tag" id="wifi-ssid-default" style="display:none;">default</span>
          <button class="btn-mini" data-action="edit-ssid">Edit</button>
        </div>
        <!-- Edit mode (hidden) -->
        <div class="wifi-edit" id="wifi-ssid-edit" style="display:none;">
          <input type="text" id="wifi-ssid-input" maxlength="32"
                 placeholder="1-32 bytes, Hangul/emoji allowed"
                 autocomplete="off" autocapitalize="off"
                 autocorrect="off" spellcheck="false">
          <div class="wifi-edit-actions">
            <button class="btn-secondary" data-action="cancel-ssid">Cancel</button>
            <button class="btn-primary"   data-action="save-ssid">Save</button>
          </div>
        </div>
      </div>

      <!-- Password -->
      <div class="wifi-row">
        <div class="wifi-label">Password</div>
        <div class="wifi-value" data-field="pw-view">
          <span id="wifi-pw-display">••••••••</span>
          <span class="wifi-hint" id="wifi-pw-len">—</span>
          <button class="btn-mini" data-action="edit-pw">Edit</button>
        </div>
        <!-- Edit mode (hidden) - entered twice -->
        <div class="wifi-edit" id="wifi-pw-edit" style="display:none;">
          <input type="password" id="wifi-pw-input" maxlength="63"
                 placeholder="New password (8-63 characters, ASCII)"
                 autocomplete="new-password"
                 autocapitalize="off" autocorrect="off" spellcheck="false">
          <input type="password" id="wifi-pw-confirm" maxlength="63"
                 placeholder="Confirm password"
                 autocomplete="new-password"
                 autocapitalize="off" autocorrect="off" spellcheck="false">
          <div class="wifi-edit-actions">
            <button class="btn-secondary" data-action="cancel-pw">Cancel</button>
            <button class="btn-primary"   data-action="save-pw">Save</button>
          </div>
          <div class="local-msg" id="wifi-pw-msg"></div>
        </div>
      </div>

      <!-- Channel -->
      <div class="wifi-row">
        <div class="wifi-label">Channel</div>
        <div class="wifi-value">
          <span id="wifi-channel-display">—</span>
          <span class="wifi-hint">1–13</span>
          <button class="btn-mini" data-action="edit-channel">Edit</button>
        </div>
        <div class="wifi-edit" id="wifi-channel-edit" style="display:none;">
          <div class="seg seg-channel" id="wifi-channel-seg">
            <!-- buttons 1-13 generated by JS -->
          </div>
          <div class="wifi-edit-actions">
            <button class="btn-secondary" data-action="cancel-channel">Cancel</button>
            <button class="btn-primary"   data-action="save-channel">Save</button>
          </div>
        </div>
      </div>

      <div class="local-msg" id="wifi-main-msg"></div>
    </div>

    <!-- Stealth mode card -->
    <div class="card">
      <h2>Stealth SSID</h2>
      <div class="card-desc">
        When on, this device disappears from Wi-Fi lists. You must type the SSID to connect.
        <br><span class="wifi-hint">
          ℹ️ Still detectable with professional tools. It is hidden only from ordinary users' lists.
        </span>
      </div>

      <div class="stealth-row">
        <span class="stealth-label">Current state:</span>
        <span class="stealth-status" id="wifi-stealth-status">—</span>
        <button class="btn-secondary" id="wifi-stealth-btn">Change</button>
      </div>

      <!-- Inline confirmation area (when turning stealth ON) -->
      <div class="confirm-box" id="wifi-stealth-confirm" style="display:none;">
        <div class="confirm-title">⚠️ Confirmation needed</div>
        <div class="confirm-body">
          With stealth ON this device disappears from Wi-Fi lists.
          <br>Remember the SSID <b id="wifi-stealth-ssid">—</b> —
          if you forget it, only the USB CLI or a factory reset can recover it.
        </div>
        <div class="confirm-actions">
          <button class="btn-secondary" data-action="stealth-cancel">Cancel</button>
          <button class="btn-danger"    data-action="stealth-enable">Enable</button>
        </div>
      </div>

      <div class="local-msg" id="wifi-stealth-msg"></div>
    </div>

    <!-- Wi-Fi reset (the Wi-Fi version of factory reset) -->
    <div class="card danger-card">
      <h2>Reset Wi-Fi settings</h2>
      <div class="danger-desc">
        Returns only the Wi-Fi settings to factory defaults. BLE devices are kept.
        <br>The way to recover if you have lost the current SSID/password.
      </div>

      <div class="danger-actions">
        <button class="btn-danger" id="wifi-reset-btn">Reset Wi-Fi</button>
      </div>

      <div class="confirm-box" id="wifi-reset-confirm" style="display:none;">
        <div class="confirm-title">⚠️ Reset the Wi-Fi settings?</div>
        <div class="confirm-body">
          SSID, password, channel and stealth are all restored to factory defaults.
          <br>The default SSID is <b id="wifi-reset-default">FABLE-XXXXXXXX</b>
          and the password is <b>1234567890</b>.
        </div>
        <div class="confirm-actions">
          <button class="btn-secondary" data-action="wifi-reset-cancel">Cancel</button>
          <button class="btn-danger"    data-action="wifi-reset-yes">Reset</button>
        </div>
      </div>
      <div class="local-msg" id="wifi-reset-msg"></div>
    </div>
  </section>

</main>

<footer>
  <span id="f-info">refreshes every 1 s</span> ·
  <span>FABLE Door Proximity</span>
</footer>

<script>
/* ═══════════════════════════════════════════════════════
   Theme switching — saved in localStorage so it survives a refresh
   ═══════════════════════════════════════════════════════ */
(function() {
  const LS_KEY = 'fable_theme';  // 'dark' | 'light'
  const btn = document.getElementById('theme-btn');

  function apply(theme) {
    if (theme === 'light') {
      document.body.classList.add('theme-light');
      // also on html — so the empty background during iOS momentum scrolling matches the body
      document.documentElement.classList.add('theme-light');
      btn.textContent = '☀️';
      btn.title = 'Switch light → dark';
    } else {
      document.body.classList.remove('theme-light');
      document.documentElement.classList.remove('theme-light');
      btn.textContent = '🌙';
      btn.title = 'Switch dark → light';
    }
    // update meta theme-color too (the iOS Safari address bar colour)
    const meta = document.querySelector('meta[name="theme-color"]');
    if (meta) meta.content = (theme === 'light') ? '#f8fafc' : '#0f172a';
  }

  // Initial load — apply the saved theme (dark by default)
  let current = 'dark';
  try {
    const saved = localStorage.getItem(LS_KEY);
    if (saved === 'light' || saved === 'dark') current = saved;
  } catch (e) { /* a captive portal may block localStorage */ }
  apply(current);

  btn.addEventListener('click', () => {
    current = (current === 'dark') ? 'light' : 'dark';
    apply(current);
    try { localStorage.setItem(LS_KEY, current); } catch (e) {}
  });
})();

/* ═══════════════════════════════════════════════════════
   Tab switching — the last tab is saved in localStorage
   ═══════════════════════════════════════════════════════ */
(function() {
  const LS_KEY = 'fable_tab';
  const tabs   = document.querySelectorAll('.tab');
  const panels = document.querySelectorAll('.tab-panel');

  function activate(tabName) {
    tabs.forEach(t => t.classList.toggle('active', t.dataset.tab === tabName));
    panels.forEach(p => p.classList.toggle('active', p.id === 'tab-' + tabName));
    try { localStorage.setItem(LS_KEY, tabName); } catch (e) {}
  }

  tabs.forEach(t => {
    t.addEventListener('click', () => activate(t.dataset.tab));
  });

  // Initial — restore the saved tab (status by default)
  let initial = 'status';
  try {
    const saved = localStorage.getItem(LS_KEY);
    if (saved) initial = saved;
  } catch (e) {}
  activate(initial);
})();

/* ═══════════════════════════════════════════════════════
   Status polling — /api/status every second
   
   [Easing iOS scroll jumps]
   Polling stops when not on the Status tab. The Log tab already polls logs
   every 300 ms; running status polling every second at the same time would
   overlap DOM updates and make iOS recalculate layout often. Each tab runs
   only the polling it needs.
   ═══════════════════════════════════════════════════════ */
(function() {
  let pollTimer = null;

  async function update() {
    try {
      const r = await fetch('/api/status', { cache: 'no-store' });
      const j = await r.json();
      document.getElementById('s-heap').textContent    = j.heap.toLocaleString() + ' B';
      document.getElementById('s-minheap').textContent = j.min_heap.toLocaleString() + ' B';
      document.getElementById('s-uptime').textContent  = j.uptime;
      document.getElementById('s-fw').textContent      = j.fw;
      document.getElementById('s-clients').textContent = j.clients + ' / 4';
      document.getElementById('s-ssid').textContent    = j.ssid;
      // [Easing iOS scroll jumps] The header's sub-ssid never changes, so set it
      // only once. Re-setting the same value every second can be seen by iOS as
      // a DOM change and trigger a layout re-check.
      const subEl = document.getElementById('sub-ssid');
      if (subEl && !subEl._filled) {
        subEl.textContent = j.ssid;
        subEl._filled = true;
      }
    } catch (e) { /* retry on the next tick */ }
  }

  function isStatusTabActive() {
    return document.querySelector('.tab.active')?.dataset.tab === 'status';
  }

  function start() {
    if (pollTimer) return;
    update();  // once, immediately
    pollTimer = setInterval(update, 1000);
  }
  function stop() {
    if (pollTimer) { clearInterval(pollTimer); pollTimer = null; }
  }

  // Start at once if the initial tab is Status, otherwise wait
  if (isStatusTabActive()) start();

  // Start/stop according to whether the Status tab is selected
  document.querySelectorAll('.tab').forEach(t => {
    t.addEventListener('click', () => {
      if (t.dataset.tab === 'status') start();
      else                             stop();
    });
  });

  // Also follow page visibility changes
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) stop();
    else if (isStatusTabActive()) start();
  });
})();

/* ═══════════════════════════════════════════════════════
   [Step B] Device management logic
   ═══════════════════════════════════════════════════════ */
(function() {
  const listEl    = document.getElementById('dev-list');
  const headEl    = document.getElementById('dev-heading');
  const refreshBtn = document.getElementById('dev-refresh');

  // Shorten the 16-byte IRK hex → "A4334C74..C24E"
  function shortIrk(hex) {
    if (!hex || hex.length < 16) return hex;
    return hex.substring(0, 8) + '..' + hex.substring(hex.length - 4);
  }

  // HTML escaping (user labels may contain < and >)
  function esc(s) {
    return String(s ?? '')
      .replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;')
      .replace(/"/g,'&quot;').replace(/'/g,'&#39;');
  }

  // Show a local message — inline in the given element. Hidden automatically after a while
  function showMsg(el, text, kind /* 'ok'|'err'|'info' */, ttl) {
    el.className = 'local-msg show ' + kind;
    el.textContent = text;
    clearTimeout(el._timer);
    if (ttl) el._timer = setTimeout(() => {
      el.className = 'local-msg';
    }, ttl);
  }

  // Render one device card
  function renderDevice(d) {
    const learning = d.learning ? 1 : 0;
    const near = d.near ? 1 : 0;
    const rssiText = learning ? 'learning...' : (d.rssi + ' dBm');
    const nearText = near ? 'Near' : 'Far';
    const nearClass = near ? 'near' : 'far';

    return `
      <div class="dev-item" data-idx="${d.idx}">
        <div class="dev-item-head">
          <span class="dev-idx">#${String(d.idx).padStart(2,'0')}</span>
          <span class="dev-name" data-field="name">${esc(d.label)}</span>
          <button class="dev-edit-btn" data-action="edit">Edit</button>
        </div>
        <div class="dev-details">
          <span class="dev-detail ${nearClass}">
            <span class="dot-inline"></span>${nearText}
          </span>
          <span class="dev-detail ${learning ? 'learning' : ''}">
            RSSI: ${rssiText}
          </span>
          <span class="dev-detail" title="${esc(d.irk)}">
            IRK: ${shortIrk(d.irk)}
          </span>
        </div>
        <div class="dev-actions">
          <button class="btn-secondary" data-action="relearn">Re-learn RSSI</button>
          <button class="btn-danger"    data-action="delete">Delete</button>
        </div>
        <div class="local-msg" data-role="msg"></div>
      </div>
    `;
  }

  // Load the list
  async function loadDevices() {
    try {
      refreshBtn.disabled = true;
      const r = await fetch('/api/devices', { cache: 'no-store' });
      const j = await r.json();
      headEl.textContent = `Registered devices · ${j.count} / ${j.max}`;
      if (j.count === 0) {
        listEl.innerHTML = '<div class="placeholder" style="padding:24px;">' +
                           '<div class="sub">No devices registered</div>' +
                           '<div class="sub" style="margin-top:4px;font-size:11px;">' +
                           'Enter pairing mode from the Control tab</div></div>';
      } else {
        listEl.innerHTML = j.devices.map(renderDevice).join('');
      }
    } catch (e) {
      listEl.innerHTML = '<div class="placeholder" style="padding:24px;color:var(--err);">' +
                         '<div class="sub">Failed to load the device list</div></div>';
    } finally {
      refreshBtn.disabled = false;
    }
  }

  // Switch to inline edit mode
  function startEdit(item, currentName) {
    // ignore if already editing
    if (item.querySelector('.dev-edit-row')) return;

    const head = item.querySelector('.dev-item-head');
    const editRow = document.createElement('div');
    editRow.className = 'dev-edit-row';
    editRow.innerHTML = `
      <input type="text" maxlength="32" value="${esc(currentName)}">
      <button class="btn-primary"   data-action="save-name">Save</button>
      <button class="btn-secondary" data-action="cancel-edit">Cancel</button>
    `;
    head.style.display = 'none';
    head.parentNode.insertBefore(editRow, head);
    editRow.querySelector('input').focus();
    editRow.querySelector('input').select();
  }

  function cancelEdit(item) {
    const editRow = item.querySelector('.dev-edit-row');
    const head    = item.querySelector('.dev-item-head');
    if (editRow) editRow.remove();
    if (head) head.style.display = 'flex';
  }

  async function saveEdit(item) {
    const editRow = item.querySelector('.dev-edit-row');
    if (!editRow) return;
    const input = editRow.querySelector('input');
    const newName = input.value.trim();
    const msgEl = item.querySelector('[data-role="msg"]');

    if (!newName) {
      showMsg(msgEl, 'Enter a name', 'err', 3000);
      return;
    }

    const idx = parseInt(item.dataset.idx, 10);
    try {
      const r = await fetch('/api/device/rename', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ idx, name: newName })
      });
      const j = await r.json();
      if (j.ok) {
        showMsg(msgEl, 'Name changed', 'ok', 2000);
        // reload the list to show the latest state
        setTimeout(loadDevices, 300);
      } else {
        showMsg(msgEl, 'Failed: ' + (j.error || 'unknown'), 'err', 3000);
      }
    } catch (e) {
      showMsg(msgEl, 'Network error', 'err', 3000);
    }
  }

  // RSSI re-learning
  async function relearnDevice(item) {
    const idx = parseInt(item.dataset.idx, 10);
    const msgEl = item.querySelector('[data-role="msg"]');
    showMsg(msgEl, 'Sending request...', 'info');
    try {
      const r = await fetch('/api/device/relearn', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ idx })
      });
      const j = await r.json();
      if (j.ok) {
        showMsg(msgEl, 'RSSI re-learning started. Keep the iPhone nearby.', 'ok', 4000);
        setTimeout(loadDevices, 500);
      } else {
        showMsg(msgEl, 'Failed: ' + (j.error || 'unknown'), 'err', 3000);
      }
    } catch (e) {
      showMsg(msgEl, 'Network error', 'err', 3000);
    }
  }

  // Single delete — expand an inline confirmation area in the same card
  function showDeleteConfirm(item) {
    // skip if already confirming
    if (item.querySelector('.confirm-box')) return;

    const actions = item.querySelector('.dev-actions');
    const box = document.createElement('div');
    box.className = 'confirm-box';
    box.innerHTML = `
      <div class="confirm-title">⚠️ Delete this device?</div>
      <div class="confirm-body">Once deleted, this device can no longer open the door.</div>
      <div class="confirm-actions">
        <button class="btn-secondary" data-action="del-cancel">Cancel</button>
        <button class="btn-danger"    data-action="del-yes">Delete</button>
      </div>
    `;
    actions.parentNode.insertBefore(box, actions.nextSibling);
  }

  async function confirmDelete(item) {
    const idx = parseInt(item.dataset.idx, 10);
    const msgEl = item.querySelector('[data-role="msg"]');
    const box = item.querySelector('.confirm-box');
    try {
      const r = await fetch('/api/device/delete', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ idx })
      });
      const j = await r.json();
      if (j.ok) {
        if (box) box.remove();
        showMsg(msgEl, 'Deleted', 'ok', 1500);
        setTimeout(loadDevices, 500);
      } else {
        showMsg(msgEl, 'Failed: ' + (j.error || 'unknown'), 'err', 3000);
      }
    } catch (e) {
      showMsg(msgEl, 'Network error', 'err', 3000);
    }
  }

  // Event delegation for the device list (one listener handles every button)
  listEl.addEventListener('click', (ev) => {
    const btn = ev.target.closest('[data-action]');
    if (!btn) return;
    const item = btn.closest('.dev-item');
    if (!item) return;

    const action = btn.dataset.action;
    switch (action) {
      case 'edit': {
        const nameEl = item.querySelector('[data-field="name"]');
        startEdit(item, nameEl.textContent);
        break;
      }
      case 'save-name':   saveEdit(item); break;
      case 'cancel-edit': cancelEdit(item); break;
      case 'relearn':     relearnDevice(item); break;
      case 'delete':      showDeleteConfirm(item); break;
      case 'del-cancel': {
        const box = item.querySelector('.confirm-box');
        if (box) box.remove();
        break;
      }
      case 'del-yes':     confirmDelete(item); break;
    }
  });

  // Refresh button
  refreshBtn.addEventListener('click', loadDevices);

  // Load automatically on entering the Devices tab (hooks the tab click event)
  document.querySelectorAll('.tab').forEach(t => {
    t.addEventListener('click', () => {
      if (t.dataset.tab === 'devices') loadDevices();
    });
  });

  // Load once on page load if the Devices tab is the initial tab
  if (document.querySelector('.tab.active')?.dataset.tab === 'devices') {
    loadDevices();
  }

  /* ─────────────────────────────────────────────
     Delete-all flow — inline expanding confirmation pattern
     ───────────────────────────────────────────── */
  const delAllBtn     = document.getElementById('dev-del-all-btn');
  const delAllConfirm = document.getElementById('dev-del-all-confirm');
  const delAllCancel  = document.getElementById('dev-del-all-cancel');
  const delAllYes     = document.getElementById('dev-del-all-yes');
  const delAllMsg     = document.getElementById('dev-del-all-msg');

  delAllBtn.addEventListener('click', () => {
    delAllConfirm.style.display = 'block';
    delAllBtn.style.display = 'none';
  });
  delAllCancel.addEventListener('click', () => {
    delAllConfirm.style.display = 'none';
    delAllBtn.style.display = '';
  });
  delAllYes.addEventListener('click', async () => {
    delAllYes.disabled = true;
    delAllCancel.disabled = true;
    try {
      const r = await fetch('/api/device/delete_all', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ confirm: 'RESET_DEVICES' })
      });
      const j = await r.json();
      if (j.ok) {
        showMsg(delAllMsg,
                '✓ Deleted. Rebooting in ' + (j.reboot_in_sec || 1) + ' s...',
                'info');
      } else {
        showMsg(delAllMsg, 'Failed: ' + (j.error || 'unknown'), 'err', 4000);
        delAllYes.disabled = false;
        delAllCancel.disabled = false;
      }
    } catch (e) {
      showMsg(delAllMsg, 'Network error', 'err', 4000);
      delAllYes.disabled = false;
      delAllCancel.disabled = false;
    }
  });
})();

/* ═══════════════════════════════════════════════════════
   [Step C] Control tab — door, pairing, system settings
   ═══════════════════════════════════════════════════════ */
(function() {
  // Shared helper — a local message display like step B's
  function showMsg(el, text, kind, ttl) {
    el.className = 'local-msg show ' + kind;
    el.textContent = text;
    clearTimeout(el._timer);
    if (ttl) el._timer = setTimeout(() => {
      el.className = 'local-msg';
    }, ttl);
  }

  // Shared POST JSON function
  async function postJson(url, body) {
    const r = await fetch(url, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body || {})
    });
    return r.json();
  }

  /* ─── Manual door open ─── */
  const unlockBtn = document.getElementById('ctrl-unlock');
  const unlockMsg = document.getElementById('ctrl-unlock-msg');
  unlockBtn.addEventListener('click', async () => {
    unlockBtn.disabled = true;
    try {
      const j = await postJson('/api/control/unlock');
      if (j.ok) {
        showMsg(unlockMsg, '✓ Door open signal sent', 'ok', 2500);
      } else {
        showMsg(unlockMsg, 'Failed: ' + (j.error || 'unknown'), 'err', 3000);
      }
    } catch (e) {
      showMsg(unlockMsg, 'Network error', 'err', 3000);
    } finally {
      setTimeout(() => { unlockBtn.disabled = false; }, 1500);
    }
  });

  /* ─── Pairing mode ─── */
  const pairBtn   = document.getElementById('ctrl-pair-btn');
  const pairMsg   = document.getElementById('ctrl-pair-msg');
  const pairCount = document.getElementById('ctrl-pair-count');
  let   pairTimer = null;

  async function startPairing() {
    pairBtn.disabled = true;
    try {
      const j = await postJson('/api/control/pair');
      if (j.ok) {
        showMsg(pairMsg, '✓ Pairing mode started. Tap FABLE-… in the phone\'s Bluetooth settings.', 'ok');
        startCountdown(j.timeout_sec || 60);
      } else {
        showMsg(pairMsg, 'Failed: ' + (j.error || 'unknown'), 'err', 3000);
        pairBtn.disabled = false;
      }
    } catch (e) {
      showMsg(pairMsg, 'Network error', 'err', 3000);
      pairBtn.disabled = false;
    }
  }
  pairBtn.addEventListener('click', startPairing);

  function startCountdown(seconds) {
    let remaining = seconds;
    if (pairTimer) clearInterval(pairTimer);

    const tick = async () => {
      pairCount.textContent = `⏱ ${remaining} s left`;
      remaining--;

      // check the state periodically — when pairing completes the ESP will reboot
      try {
        const r = await fetch('/api/control/pair/status', { cache: 'no-store' });
        const j = await r.json();
        if (!j.pairing) {
          // pairing mode is off (completed or timed out)
          clearInterval(pairTimer);
          pairTimer = null;
          pairCount.textContent = '';
          pairBtn.disabled = false;
          showMsg(pairMsg, 'Pairing mode ended', 'info', 3000);
          return;
        }
      } catch (e) { /* may be rebooting — pass silently */ }

      if (remaining < 0) {
        clearInterval(pairTimer);
        pairTimer = null;
        pairCount.textContent = '';
        pairBtn.disabled = false;
      }
    };

    tick();
    pairTimer = setInterval(tick, 1000);
  }

  /* ─── Re-trigger suppression time (slider) ─── */
  const slider    = document.getElementById('sys-timeout-slider');
  const sliderVal = document.getElementById('sys-timeout-val');
  const timeoutSave = document.getElementById('sys-timeout-save');
  const timeoutMsg  = document.getElementById('sys-timeout-msg');

  slider.addEventListener('input', () => {
    sliderVal.textContent = slider.value + ' s';
  });

  timeoutSave.addEventListener('click', async () => {
    timeoutSave.disabled = true;
    try {
      const j = await postJson('/api/sys/timeout', { seconds: parseInt(slider.value, 10) });
      if (j.ok) {
        showMsg(timeoutMsg, '✓ Saved', 'ok', 2500);
      } else {
        showMsg(timeoutMsg, 'Failed: ' + (j.error || 'unknown'), 'err', 3000);
      }
    } catch (e) {
      showMsg(timeoutMsg, 'Network error', 'err', 3000);
    } finally {
      timeoutSave.disabled = false;
    }
  });

  /* ─── Log level segments ─── */
  const segBtns = document.querySelectorAll('.seg-btn');
  const logMsg  = document.getElementById('sys-loglevel-msg');

  segBtns.forEach(b => {
    b.addEventListener('click', async () => {
      const level = parseInt(b.dataset.loglevel, 10);
      segBtns.forEach(x => x.classList.remove('active'));
      b.classList.add('active');
      try {
        const j = await postJson('/api/sys/loglevel', { level });
        if (j.ok) {
          showMsg(logMsg, '✓ Level ' + level + ' applied', 'ok', 2000);
        } else {
          showMsg(logMsg, 'Failed: ' + (j.error || 'unknown'), 'err', 3000);
        }
      } catch (e) {
        showMsg(logMsg, 'Network error', 'err', 3000);
      }
    });
  });

  /* ─── Reboot (inline confirmation area) ─── */
  const rebootBtn     = document.getElementById('sys-reboot-btn');
  const rebootConfirm = document.getElementById('sys-reboot-confirm');
  const rebootMsg     = document.getElementById('sys-reboot-msg');

  rebootBtn.addEventListener('click', () => {
    rebootConfirm.style.display = 'block';
    rebootBtn.style.display = 'none';
  });
  rebootConfirm.addEventListener('click', async (ev) => {
    const btn = ev.target.closest('[data-action]');
    if (!btn) return;
    if (btn.dataset.action === 'reboot-cancel') {
      rebootConfirm.style.display = 'none';
      rebootBtn.style.display = '';
    } else if (btn.dataset.action === 'reboot-yes') {
      btn.disabled = true;
      try {
        const j = await postJson('/api/sys/reboot', { delay_sec: 3 });
        if (j.ok) {
          showMsg(rebootMsg,
                  '✓ Rebooting... refresh the page in about 10 seconds.',
                  'info');
        } else {
          showMsg(rebootMsg, 'Failed: ' + (j.error || 'unknown'), 'err', 3000);
          btn.disabled = false;
        }
      } catch (e) {
        showMsg(rebootMsg, 'Network error', 'err', 3000);
        btn.disabled = false;
      }
    }
  });

  /* ─── Factory reset — BLE only ─── */
  const fbleBtn     = document.getElementById('factory-ble-btn');
  const fbleConfirm = document.getElementById('factory-ble-confirm');
  const fbleMsg     = document.getElementById('factory-ble-msg');

  fbleBtn.addEventListener('click', () => {
    fbleConfirm.style.display = 'block';
    fbleBtn.style.display = 'none';
  });
  fbleConfirm.addEventListener('click', async (ev) => {
    const btn = ev.target.closest('[data-action]');
    if (!btn) return;
    if (btn.dataset.action === 'factory-ble-cancel') {
      fbleConfirm.style.display = 'none';
      fbleBtn.style.display = '';
    } else if (btn.dataset.action === 'factory-ble-yes') {
      btn.disabled = true;
      try {
        const j = await postJson('/api/sys/factory_ble', { confirm: 'RESET_DEVICES' });
        if (j.ok) {
          showMsg(fbleMsg,
                  '✓ BLE devices reset. Rebooting in ' + (j.reboot_in_sec || 1) + ' s...',
                  'info');
        } else {
          showMsg(fbleMsg, 'Failed: ' + (j.error || 'unknown'), 'err', 3000);
          btn.disabled = false;
        }
      } catch (e) {
        showMsg(fbleMsg, 'Network error', 'err', 3000);
        btn.disabled = false;
      }
    }
  });

  /* ─── Factory reset — full reset ─── */
  const fallBtn     = document.getElementById('factory-all-btn');
  const fallConfirm = document.getElementById('factory-all-confirm');
  const fallMsg     = document.getElementById('factory-all-msg');

  fallBtn.addEventListener('click', () => {
    fallConfirm.style.display = 'block';
    fallBtn.style.display = 'none';
  });
  fallConfirm.addEventListener('click', async (ev) => {
    const btn = ev.target.closest('[data-action]');
    if (!btn) return;
    if (btn.dataset.action === 'factory-all-cancel') {
      fallConfirm.style.display = 'none';
      fallBtn.style.display = '';
    } else if (btn.dataset.action === 'factory-all-yes') {
      btn.disabled = true;
      try {
        const j = await postJson('/api/sys/factory_all', { confirm: 'FACTORY_RESET' });
        if (j.ok) {
          showMsg(fallMsg,
                  '✓ Full reset. Rebooting in ' + (j.reboot_in_sec || 1) + ' s...',
                  'info');
        } else {
          showMsg(fallMsg, 'Failed: ' + (j.error || 'unknown'), 'err', 3000);
          btn.disabled = false;
        }
      } catch (e) {
        showMsg(fallMsg, 'Network error', 'err', 3000);
        btn.disabled = false;
      }
    }
  });

  /* ─── Load the initial settings ─── */
  async function loadSysConfig() {
    try {
      const r = await fetch('/api/sys/config', { cache: 'no-store' });
      const j = await r.json();
      // slider
      slider.value = j.timeout;
      sliderVal.textContent = j.timeout + ' s';
      // activate the log-level segment
      segBtns.forEach(b => {
        b.classList.toggle('active', parseInt(b.dataset.loglevel, 10) === j.loglevel);
      });
    } catch (e) { /* fail silently */ }
  }

  // Load automatically on entering the Control tab
  document.querySelectorAll('.tab').forEach(t => {
    t.addEventListener('click', () => {
      if (t.dataset.tab === 'control') loadSysConfig();
    });
  });

  // Load at once if the initial tab is control
  if (document.querySelector('.tab.active')?.dataset.tab === 'control') {
    loadSysConfig();
  } else {
    // load once even if it is not the initial tab (shown immediately on switching)
    loadSysConfig();
  }
})();

/* ═══════════════════════════════════════════════════════
   [Step D] Log tab — long-polling + ring buffer viewer
   ═══════════════════════════════════════════════════════ */
(function() {
  // [Easing iOS scroll jumps] POLL_MS relaxed from 300 → 1000.
  // 300 ms feels "real-time", but in iOS Safari every poll causes a DOM
  // update + layout recalculation, which cumulatively shakes the scroll.
  // Even at 1000 ms it is quick enough for a log stream.
  // (If fast debugging is needed, an "auto-refresh period" setting UI could be added later)
  const POLL_MS   = 1000;
  // Maximum number of lines the client keeps on screen.
  // The server-side ring buffer has 64 slots, so the client keeps a little
  // more, about 150 lines. Beyond that the oldest lines are removed from the DOM.
  const MAX_LINES = 150;

  const viewer      = document.getElementById('log-viewer');
  const statEl      = document.getElementById('log-stat');
  const gapEl       = document.getElementById('log-gap-msg');
  const autoscroll  = document.getElementById('log-autoscroll');
  const pausedBox   = document.getElementById('log-paused');
  const clearBtn    = document.getElementById('log-clear');

  let cursor      = 0;        // last seq received
  let pollTimer   = null;
  let lineCount   = 0;        // lines on screen (for managing MAX_LINES)
  let isTabActive = false;    // is the Log tab currently active

  // HTML escaping
  function esc(s) {
    return String(s ?? '')
      .replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;')
      .replace(/"/g,'&quot;').replace(/'/g,'&#39;');
  }

  // ts(ms) → "MM:SS.ms"
  function fmtTs(ms) {
    const total = Math.floor(ms / 1000);
    const mm = String(Math.floor(total / 60) % 60).padStart(2, '0');
    const ss = String(total % 60).padStart(2, '0');
    const ms3 = String(ms % 1000).padStart(3, '0');
    return mm + ':' + ss + '.' + ms3;
  }

  // Guess the level from the log text (a simple heuristic)
  // Based on the DBG/DBGE/DBGI patterns of the existing code base
  function detectLevel(msg) {
    // based on the keyword following the bracketed prefix
    // "[MAIN] Error: ..." → err
    // "[API] OK: ..."     → ok
    const lower = msg.toLowerCase();
    if (/\b(error|failed|fail|err)\b/.test(lower)) return 'err';
    if (/\b(warn|warning|timeout)\b/.test(lower)) return 'warn';
    if (/\b(ok|success|complete)\b/.test(lower)) return 'ok';
    // shown as info if there is a bracketed module prefix
    if (/^\[[A-Z]+\]/.test(msg.trim())) return 'info';
    return '';
  }

  function renderLog(logs) {
    // remove the viewer's "waiting for logs" empty message
    const empty = viewer.querySelector('.log-empty');
    if (empty && logs.length > 0) empty.remove();

    // [Preventing iOS scroll jumps — diagnosing the core cause]
    // Jumps vanish when paused → log polling itself is the cause
    // The culprit is the assignment `viewer.scrollTop = viewer.scrollHeight`.
    // When scrollTop is set from JS, iOS Safari fires an internal scroll
    // event, and in the captive-portal WebView there is a path by which it
    // propagates up to the body (not in ordinary Safari).
    //
    // Fix: instead of setting scrollTop "straight to the end",
    //   1) rely on `overflow-anchor` (CSS keeps the bottom pinned automatically)
    //   2) set scrollTop only very rarely when needed, and then only
    //      "if it was at the end" (leave it alone if the user scrolled up)
    //   3) when many logs arrive at once, move smoothly using the
    //      lastElementChild's offsetTop rather than scrollTo

    // record whether it was near the end (before appending)
    const wasAtBottom = viewer.scrollTop + viewer.clientHeight >= viewer.scrollHeight - 10;

    // append in one go via a document fragment (fewer reflows)
    const frag = document.createDocumentFragment();
    for (const l of logs) {
      const div = document.createElement('div');
      const lvl = detectLevel(l.msg);
      div.className = 'log-line' + (lvl ? ' lvl-' + lvl : '');
      div.innerHTML = `<span class="ts">${fmtTs(l.ts)}</span>` +
                      `<span class="body">${esc(l.msg)}</span>`;
      frag.appendChild(div);
      lineCount++;
    }
    viewer.appendChild(frag);

    // Beyond the maximum line count, remove the oldest first.
    // If 20 log lines arrive in one poll, calling removeChild 20 separate times
    // makes iOS recalculate layout each time and the scroll jumps. Batch it.
    const excess = lineCount - MAX_LINES;
    if (excess > 0) {
      for (let i = 0; i < excess; i++) {
        const first = viewer.firstElementChild;
        if (!first) break;
        first.remove();
      }
      lineCount -= excess;
    }

    // Auto-scroll — only if it was at the end, avoiding direct scrollTop assignment as far as possible.
    // CSS `overflow-anchor: auto` is the default, and if it can be relied on
    // the browser keeps the bottom by itself. But Safari is unreliable here, so
    // set it explicitly, once, and "only when the user is already at the end"
    // (= only when touching it means something).
    if (autoscroll.checked && wasAtBottom) {
      // Setting it inside requestAnimationFrame bundles it into one frame
      // after layout is settled. Minimises jumps to intermediate values.
      requestAnimationFrame(() => {
        // skip if scrollTop is already right (avoids triggering an iOS scroll event)
        const target = viewer.scrollHeight - viewer.clientHeight;
        if (Math.abs(viewer.scrollTop - target) > 1) {
          viewer.scrollTop = target;
        }
      });
    }
    // If the user has scrolled up (wasAtBottom=false), never touch scrollTop
  }

  async function pollOnce() {
    if (pausedBox.checked) return;  // skip while paused
    if (!isTabActive) return;       // no polling when not on the Log tab (saves the network)

    try {
      const url = '/api/logs/tail?since=' + cursor;
      const r = await fetch(url, { cache: 'no-store' });
      const j = await r.json();

      // gap detection: if cursor is below oldest, some logs were missed
      if (cursor > 0 && j.oldest > cursor + 1) {
        const missed = j.oldest - cursor - 1;
        gapEl.textContent = `⚠ ${missed} logs missed (buffer overrun)`;
        setTimeout(() => { gapEl.textContent = ''; }, 3000);
      }

      if (j.logs && j.logs.length > 0) {
        renderLog(j.logs);
      }

      if (j.cursor > cursor) {
        cursor = j.cursor;
      } else if (cursor === 0 && j.latest > 0) {
        // first connection — jump to the latest position (avoids a flood of old logs)
        cursor = j.latest;
      }

      // status display — update the DOM only if the value actually changed
      // (on iOS reassigning textContent can trigger a layout check even with the same value)
      const newStat = `seq ${j.latest || 0} · ${lineCount} lines`;
      if (statEl.textContent !== newStat) statEl.textContent = newStat;
    } catch (e) {
      // network error — retry quietly on the next tick
      statEl.textContent = 'Waiting for connection...';
    }
  }

  function startPolling() {
    if (pollTimer) return;
    pollOnce();  // once, immediately
    pollTimer = setInterval(pollOnce, POLL_MS);
  }

  function stopPolling() {
    if (pollTimer) {
      clearInterval(pollTimer);
      pollTimer = null;
    }
  }

  // Clear button — empties only the screen (the server buffer is kept)
  clearBtn.addEventListener('click', () => {
    viewer.innerHTML = '<div class="log-empty">Cleared (waiting for new logs...)</div>';
    lineCount = 0;
  });

  // Detect entering/leaving the tab — no polling when not on the Log tab (saves Wi-Fi)
  // Also blurs the active element on tab switches to hide the mobile keyboard (iOS bug workaround)
  document.querySelectorAll('.tab').forEach(t => {
    t.addEventListener('click', () => {
      const isLog = t.dataset.tab === 'log';
      isTabActive = isLog;
      if (isLog) startPolling();
      else       stopPolling();
      // blur the active input if there is one (lowers the keyboard)
      if (document.activeElement && document.activeElement.tagName === 'INPUT') {
        document.activeElement.blur();
      }
    });
  });

  // Start at once if the initial tab is the log
  if (document.querySelector('.tab.active')?.dataset.tab === 'log') {
    isTabActive = true;
    startPolling();
  }

  // Page visibility changes (stop polling when sent to the background)
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) {
      stopPolling();
    } else if (isTabActive) {
      startPolling();
    }
  });
})();

/* ═══════════════════════════════════════════════════════
   [Step E] CLI echo input
   ═══════════════════════════════════════════════════════ */
(function() {
  const input      = document.getElementById('cli-input');
  const sendBtn    = document.getElementById('cli-send-btn');
  const chips      = document.querySelectorAll('.cli-chip');

  // ─────────────────────────────────────────────────────
  // [Preventing iOS focus theft] by detecting intent
  //
  // Problem: about 1-2 s after entering the Log tab, iOS Safari forcibly
  //          moves focus to the input and the keyboard pops up by itself.
  //
  // Attempt 1: initial lock with readonly + tabindex="-1"
  //   → iOS treats a readonly input as a "text selection element", so a tap
  //     shows only the selection menu (paste/autofill) and never the keyboard.
  //     The side effect was too big, so it was dropped.
  //
  // Attempt 2 (current): track "did the user deliberately tap"
  //   - userTappedInput flag: focus allowed only when true
  //   - set true on touchstart/mousedown (detects user intent)
  //   - back to false on blur
  //   - if a focus event fires while the flag is false, force a blur
  //     → blocks iOS's automatic focus theft, user taps work normally
  // ─────────────────────────────────────────────────────
  let userTappedInput = false;

  // The moment the user deliberately taps/clicks the input
  // On iOS touchstart fires before the focus event
  input.addEventListener('touchstart', () => {
    userTappedInput = true;
  }, { passive: true });
  input.addEventListener('mousedown', () => {
    userTappedInput = true;
  });

  // Block iOS when it tries to focus automatically
  // A focus event without a user tap is abnormal → blur at once
  input.addEventListener('focus', () => {
    if (!userTappedInput) {
      // blur on the next event loop (calling blur inside the focus event risks a loop)
      setTimeout(() => input.blur(), 0);
    }
    // if the user tapped, do nothing here (keep the normal focus)
  });

  // Reset the flag on blur (ready for the next tap)
  input.addEventListener('blur', () => {
    userTappedInput = false;
  });

  // Right after page load, release focus in case iOS is holding it
  // (safety net - the first focus that arrives without touchstart/mousedown is blocked)
  setTimeout(() => {
    if (document.activeElement === input) input.blur();
  }, 100);

  // Command history — kept only for the session (reset on refresh)
  // localStorage can be unreliable in a captive portal, so it is kept in memory
  const history = [];
  let histIdx   = -1;  // -1 = not in the history (typing the current input)
  let draft     = ''; // the input before browsing history (restored on returning with ↓)

  // Available commands (for autocompletion)
  // Must be kept in sync with the CLI table — update here when a phase is added
  const COMMANDS = [
    'list', 'irk', 'del', 'rename', 'rssi',
    'status', 'timeout', 'unlock', 'pair',
    'factory', 'reboot', 'loglevel', 'ver', 'help',
    // abbreviations
    'll', 'ls', 'rb', 'ul', 'pr'
  ];

  async function execCommand(cmd) {
    cmd = cmd.trim();
    if (!cmd) return;

    // add to history (skipping consecutive duplicates)
    if (history.length === 0 || history[history.length - 1] !== cmd) {
      history.push(cmd);
      // drop the oldest when too many pile up
      if (history.length > 50) history.shift();
    }
    histIdx = -1;
    draft = '';

    input.value = '';
    sendBtn.disabled = true;

    try {
      const r = await fetch('/api/cli/exec', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ cmd })
      });
      const j = await r.json();
      if (!j.ok) {
        // A failure message would really need a separate display rather than the
        // log stream, but for consistency it goes to the log viewer (in case the
        // server sent only an error reply). On the normal path the server has
        // already echoed through fable_log, so this path is rare
        console.error('CLI error:', j.error);
      }
    } catch (e) {
      console.error('CLI network error:', e);
    } finally {
      sendBtn.disabled = false;
      // [iOS bug fix] Calling input.focus() here forces the keyboard back up
      // on mobile, which spoils the UX.
      // The user can simply tap the input when they want to.
    }
  }

  // Common shortcuts: Enter, ↑, ↓, Tab
  input.addEventListener('keydown', (ev) => {
    if (ev.key === 'Enter') {
      ev.preventDefault();
      execCommand(input.value);
    } else if (ev.key === 'ArrowUp') {
      // browse previous commands
      if (history.length === 0) return;
      ev.preventDefault();
      if (histIdx === -1) {
        draft = input.value;       // temporarily keep the current input
        histIdx = history.length - 1;
      } else if (histIdx > 0) {
        histIdx--;
      }
      input.value = history[histIdx];
      // cursor to the end
      setTimeout(() => input.setSelectionRange(input.value.length, input.value.length), 0);
    } else if (ev.key === 'ArrowDown') {
      // next command
      if (histIdx === -1) return;
      ev.preventDefault();
      if (histIdx < history.length - 1) {
        histIdx++;
        input.value = history[histIdx];
      } else {
        histIdx = -1;
        input.value = draft;
      }
    } else if (ev.key === 'Tab') {
      // autocompletion — prefix match
      ev.preventDefault();
      const cur = input.value.trim();
      if (!cur) return;
      // match only the command part (the first word)
      const parts = cur.split(/\s+/);
      const head = parts[0];
      const matches = COMMANDS.filter(c => c.startsWith(head));
      if (matches.length === 1) {
        // a single match — complete it
        parts[0] = matches[0];
        input.value = parts.join(' ') + (parts.length === 1 ? ' ' : '');
      } else if (matches.length > 1) {
        // several — show candidates in the log stream (cannot, as there is no fable_log path)
        // instead, a simple hint in the placeholder
        input.placeholder = 'Candidates: ' + matches.slice(0, 5).join(', ');
        setTimeout(() => {
          input.placeholder = 'Enter a command (e.g. list, help, status) — Enter to run';
        }, 2500);
      }
    }
  });

  sendBtn.addEventListener('click', () => execCommand(input.value));

  // Quick-command chips — run straight after a tap (the input itself is not used)
  chips.forEach(c => {
    c.addEventListener('click', () => {
      execCommand(c.dataset.cmd);
    });
  });

  // On a tab switch, blur the active input if there is one (lowers the keyboard)
  // With intent detection the input is plain, so no readonly toggling is needed.
  // Step D's tab-switch logic already calls blur, but this adds one more
  // safety net here (so it does not depend on the order events are registered).
  document.querySelectorAll('.tab').forEach(t => {
    t.addEventListener('click', () => {
      if (document.activeElement === input) input.blur();
    });
  });

  // Page visibility changes — blur when sent to the background
  document.addEventListener('visibilitychange', () => {
    if (document.hidden && document.activeElement === input) input.blur();
  });
})();

/* ═══════════════════════════════════════════════════════
   [Step F] Settings tab — Wi-Fi AP settings management
   ═══════════════════════════════════════════════════════ */
(function() {
  // ── Shared helpers ──────────────────────────────────────────
  function esc(s) {
    return String(s ?? '')
      .replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;')
      .replace(/"/g,'&quot;').replace(/'/g,'&#39;');
  }
  function showMsg(el, text, kind, ttl) {
    el.className = 'local-msg show ' + kind;
    el.textContent = text;
    clearTimeout(el._timer);
    if (ttl) el._timer = setTimeout(() => { el.className = 'local-msg'; }, ttl);
  }
  async function postJson(url, body) {
    const r = await fetch(url, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body || {})
    });
    return r.json();
  }

  // ── Stored state ──────────────────────────────────────────
  let currentConfig = null;  // Wi-Fi settings loaded from the server

  // ── Load & render the settings ───────────────────────────────────
  async function loadConfig() {
    try {
      const r = await fetch('/api/wifi/config', { cache: 'no-store' });
      const j = await r.json();
      currentConfig = j;
      renderConfig(j);
    } catch (e) {
      console.error('WiFi config load error:', e);
    }
  }

  function renderConfig(cfg) {
    // SSID
    document.getElementById('wifi-ssid-display').textContent = cfg.ssid;
    const defaultTag = document.getElementById('wifi-ssid-default');
    defaultTag.style.display = (cfg.ssid === cfg.default_ssid) ? '' : 'none';

    // Password (masked only)
    document.getElementById('wifi-pw-display').textContent = '•'.repeat(Math.max(cfg.pw_len, 8));
    document.getElementById('wifi-pw-len').textContent = cfg.pw_len + ' chars';

    // Channel
    document.getElementById('wifi-channel-display').textContent = cfg.channel;

    // Stealth
    const statusEl = document.getElementById('wifi-stealth-status');
    if (cfg.hidden) {
      statusEl.textContent = '● ON (stealth)';
      statusEl.className = 'stealth-status on';
      document.getElementById('wifi-stealth-btn').textContent = 'Disable';
    } else {
      statusEl.textContent = '○ OFF (visible)';
      statusEl.className = 'stealth-status off';
      document.getElementById('wifi-stealth-btn').textContent = 'Stealth ON';
    }

    // show the defaults in the reset confirmation area
    document.getElementById('wifi-reset-default').textContent = cfg.default_ssid;

    // show the current SSID in the stealth confirmation area
    document.getElementById('wifi-stealth-ssid').textContent = cfg.ssid;
  }

  // ── Edit-mode toggle helper ─────────────────────────────────
  function showEdit(viewId, editId, focusInputId) {
    document.querySelector(`[data-field="${viewId}"]`)?.style.setProperty('display', 'none');
    document.getElementById(editId).style.display = 'block';
    if (focusInputId) {
      const el = document.getElementById(focusInputId);
      if (el) {
        el.value = (viewId === 'ssid-view') ? currentConfig.ssid : '';
        // no focus until the user taps (iOS workaround)
      }
    }
  }
  function hideEdit(viewId, editId) {
    document.querySelector(`[data-field="${viewId}"]`)?.style.setProperty('display', '');
    document.getElementById(editId).style.display = 'none';
  }

  // ── Editing the SSID ──────────────────────────────────────────
  document.querySelector('[data-action="edit-ssid"]').addEventListener('click', () => {
    showEdit('ssid-view', 'wifi-ssid-edit', 'wifi-ssid-input');
  });
  document.querySelector('[data-action="cancel-ssid"]').addEventListener('click', () => {
    hideEdit('ssid-view', 'wifi-ssid-edit');
  });
  document.querySelector('[data-action="save-ssid"]').addEventListener('click', async () => {
    const newSsid = document.getElementById('wifi-ssid-input').value.trim();
    const msgEl = document.getElementById('wifi-main-msg');
    if (!newSsid) {
      showMsg(msgEl, 'Enter an SSID', 'err', 3000);
      return;
    }
    if (newSsid === currentConfig.ssid) {
      showMsg(msgEl, 'No changes', 'info', 2000);
      hideEdit('ssid-view', 'wifi-ssid-edit');
      return;
    }
    try {
      const j = await postJson('/api/wifi/config', { ssid: newSsid });
      if (j.ok) {
        showMsg(msgEl,
                `✓ SSID changed. Rebooting in ${j.reboot_in_sec} s... reconnect to the new SSID`,
                'info');
      } else {
        showMsg(msgEl, 'Failed: ' + (j.error || 'unknown'), 'err', 4000);
      }
    } catch (e) {
      showMsg(msgEl, 'Network error', 'err', 3000);
    }
  });

  // ── Editing the password (entered twice) ─────────────────────────
  document.querySelector('[data-action="edit-pw"]').addEventListener('click', () => {
    document.getElementById('wifi-pw-input').value = '';
    document.getElementById('wifi-pw-confirm').value = '';
    showEdit('pw-view', 'wifi-pw-edit');
  });
  document.querySelector('[data-action="cancel-pw"]').addEventListener('click', () => {
    hideEdit('pw-view', 'wifi-pw-edit');
  });
  document.querySelector('[data-action="save-pw"]').addEventListener('click', async () => {
    const pw1 = document.getElementById('wifi-pw-input').value;
    const pw2 = document.getElementById('wifi-pw-confirm').value;
    const msgEl = document.getElementById('wifi-pw-msg');

    if (pw1.length < 8) {
      showMsg(msgEl, 'A WPA2 password needs at least 8 characters', 'err', 3000);
      return;
    }
    if (pw1.length > 63) {
      showMsg(msgEl, 'The password can be at most 63 characters', 'err', 3000);
      return;
    }
    if (pw1 !== pw2) {
      showMsg(msgEl, 'The two passwords do not match', 'err', 3000);
      return;
    }
    try {
      const j = await postJson('/api/wifi/config', { password: pw1 });
      if (j.ok) {
        showMsg(document.getElementById('wifi-main-msg'),
                `✓ Password changed. Rebooting in ${j.reboot_in_sec} s... reconnect with the new password`,
                'info');
        hideEdit('pw-view', 'wifi-pw-edit');
      } else {
        showMsg(msgEl, 'Failed: ' + (j.error || 'unknown'), 'err', 4000);
      }
    } catch (e) {
      showMsg(msgEl, 'Network error', 'err', 3000);
    }
  });

  // ── Editing the channel ──────────────────────────────────────────
  // generate channel buttons 1-13 dynamically
  const chSeg = document.getElementById('wifi-channel-seg');
  for (let ch = 1; ch <= 13; ch++) {
    const btn = document.createElement('button');
    btn.className = 'seg-btn';
    btn.dataset.channel = ch;
    btn.textContent = ch;
    chSeg.appendChild(btn);
  }
  let pendingChannel = null;
  chSeg.addEventListener('click', (ev) => {
    const btn = ev.target.closest('[data-channel]');
    if (!btn) return;
    chSeg.querySelectorAll('.seg-btn').forEach(x => x.classList.remove('active'));
    btn.classList.add('active');
    pendingChannel = parseInt(btn.dataset.channel, 10);
  });

  document.querySelector('[data-action="edit-channel"]').addEventListener('click', () => {
    // mark the current channel active
    pendingChannel = currentConfig.channel;
    chSeg.querySelectorAll('.seg-btn').forEach(b => {
      b.classList.toggle('active',
        parseInt(b.dataset.channel, 10) === currentConfig.channel);
    });
    document.getElementById('wifi-channel-edit').style.display = 'block';
  });
  document.querySelector('[data-action="cancel-channel"]').addEventListener('click', () => {
    document.getElementById('wifi-channel-edit').style.display = 'none';
    pendingChannel = null;
  });
  document.querySelector('[data-action="save-channel"]').addEventListener('click', async () => {
    const msgEl = document.getElementById('wifi-main-msg');
    if (!pendingChannel || pendingChannel === currentConfig.channel) {
      showMsg(msgEl, 'No changes', 'info', 2000);
      document.getElementById('wifi-channel-edit').style.display = 'none';
      return;
    }
    try {
      const j = await postJson('/api/wifi/config', { channel: pendingChannel });
      if (j.ok) {
        showMsg(msgEl, `✓ Channel ${pendingChannel} applied. Rebooting in ${j.reboot_in_sec} s...`, 'info');
      } else {
        showMsg(msgEl, 'Failed: ' + (j.error || 'unknown'), 'err', 4000);
      }
    } catch (e) {
      showMsg(msgEl, 'Network error', 'err', 3000);
    }
  });

  // ── Stealth mode toggle ───────────────────────────────────
  const stealthBtn     = document.getElementById('wifi-stealth-btn');
  const stealthConfirm = document.getElementById('wifi-stealth-confirm');
  const stealthMsg     = document.getElementById('wifi-stealth-msg');

  stealthBtn.addEventListener('click', async () => {
    if (!currentConfig) return;
    if (currentConfig.hidden) {
      // already ON — turning it OFF needs no confirmation (the recovery direction)
      try {
        const j = await postJson('/api/wifi/stealth', { enable: 0 });
        if (j.ok) {
          showMsg(stealthMsg, `✓ Stealth OFF. Rebooting in ${j.reboot_in_sec} s...`, 'info');
        } else {
          showMsg(stealthMsg, 'Failed: ' + (j.error || 'unknown'), 'err', 3000);
        }
      } catch (e) {
        showMsg(stealthMsg, 'Network error', 'err', 3000);
      }
    } else {
      // OFF → ON: expand the confirmation area inline (the §2.1 pattern)
      stealthConfirm.style.display = 'block';
      stealthBtn.style.display = 'none';
    }
  });

  stealthConfirm.addEventListener('click', async (ev) => {
    const btn = ev.target.closest('[data-action]');
    if (!btn) return;
    if (btn.dataset.action === 'stealth-cancel') {
      stealthConfirm.style.display = 'none';
      stealthBtn.style.display = '';
    } else if (btn.dataset.action === 'stealth-enable') {
      btn.disabled = true;
      try {
        const j = await postJson('/api/wifi/stealth',
                                 { enable: 1, confirm: 'ENABLE_STEALTH' });
        if (j.ok) {
          showMsg(stealthMsg,
                  `✓ Stealth ON. Rebooting in ${j.reboot_in_sec} s... remember the SSID!`,
                  'info');
        } else {
          showMsg(stealthMsg, 'Failed: ' + (j.error || 'unknown'), 'err', 4000);
          btn.disabled = false;
        }
      } catch (e) {
        showMsg(stealthMsg, 'Network error', 'err', 3000);
        btn.disabled = false;
      }
    }
  });

  // ── Wi-Fi reset ────────────────────────────────────────
  const resetBtn     = document.getElementById('wifi-reset-btn');
  const resetConfirm = document.getElementById('wifi-reset-confirm');
  const resetMsg     = document.getElementById('wifi-reset-msg');

  resetBtn.addEventListener('click', () => {
    resetConfirm.style.display = 'block';
    resetBtn.style.display = 'none';
  });
  resetConfirm.addEventListener('click', async (ev) => {
    const btn = ev.target.closest('[data-action]');
    if (!btn) return;
    if (btn.dataset.action === 'wifi-reset-cancel') {
      resetConfirm.style.display = 'none';
      resetBtn.style.display = '';
    } else if (btn.dataset.action === 'wifi-reset-yes') {
      btn.disabled = true;
      try {
        const j = await postJson('/api/wifi/reset', { confirm: 'RESET_WIFI' });
        if (j.ok) {
          showMsg(resetMsg,
                  `✓ Wi-Fi reset. Rebooting in ${j.reboot_in_sec} s... reconnect to the factory SSID`,
                  'info');
        } else {
          showMsg(resetMsg, 'Failed: ' + (j.error || 'unknown'), 'err', 4000);
          btn.disabled = false;
        }
      } catch (e) {
        showMsg(resetMsg, 'Network error', 'err', 3000);
        btn.disabled = false;
      }
    }
  });

  // ── Load automatically on entering the tab ────────────────────────────────
  document.querySelectorAll('.tab').forEach(t => {
    t.addEventListener('click', () => {
      if (t.dataset.tab === 'settings') loadConfig();
    });
  });
  // Load at once if the initial tab is Settings
  if (document.querySelector('.tab.active')?.dataset.tab === 'settings') {
    loadConfig();
  }
})();
</script>
</body>
</html>
)rawliteral";
