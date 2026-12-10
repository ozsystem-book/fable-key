/*
 * ============================================================
 *  FABLE Door Proximity
 *  wifi_html.cpp — HTML/CSS/JS 구현체 (Phase 2 단계 A)
 *
 *  [디자인 토큰 설계]
 *    다크/라이트 테마 전환을 위해 모든 색상을 CSS 변수로 관리.
 *    body.theme-light 클래스가 붙으면 라이트 팔레트로 오버라이드.
 *
 *    --bg          : 바탕색 (가장 바깥)
 *    --card        : 카드 배경
 *    --card-hover  : 카드 호버 시
 *    --fg          : 기본 텍스트
 *    --fg-dim      : 보조 텍스트 (레이블)
 *    --fg-mute     : 거의 안 보이는 텍스트 (footer)
 *    --border      : 구분선
 *    --accent      : 포인트 색상 (탭 활성, 링크)
 *    --ok          : 성공/정상 (녹색)
 *    --warn        : 주의 (주황)
 *    --err         : 에러 (빨강)
 *
 *  [레이아웃 구조]
 *    <body>
 *      <header>        — 제목 + 테마 토글
 *      <nav.tabs>      — 5개 탭 버튼
 *      <main>
 *        <section #tab-status>     — 상태 (구현 완료)
 *        <section #tab-devices>    — 기기 (플레이스홀더)
 *        <section #tab-control>    — 제어 (플레이스홀더)
 *        <section #tab-log>        — 로그 (플레이스홀더)
 *        <section #tab-settings>   — 설정 (플레이스홀더)
 *      </main>
 *      <footer>        — 연결 정보 + Heap 요약
 *    </body>
 *
 *  [탭 전환 방식]
 *    모든 탭을 DOM에 로드해두고 .active 클래스로 표시/숨김.
 *    페이지 리로드 없음. 탭 전환 시 localStorage에 저장하여
 *    새로고침 후에도 마지막 탭 유지.
 * ============================================================
 */
#include "wifi_html.h"

// ※ PROGMEM 배열은 반드시 const char[]로 선언해야 함 (const char*가 아님)
const char HTML_PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="ko">
<head>
<meta charset="UTF-8">
<!-- 
  viewport-fit=cover  : iPhone 노치 영역까지 사용
  maximum-scale=1.0   : iOS Safari가 input 탭 시 자동 확대하는 것 차단
  (user-scalable=no는 접근성 이슈로 제외 — 사용자가 핀치 줌은 여전히 가능)
-->
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,viewport-fit=cover">
<meta name="theme-color" content="#0f172a">
<title>FABLE Door Proximity</title>
<style>
  /* ═══════════════════════════════════════════════════════
     디자인 토큰 — 다크 테마 (기본)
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
     디자인 토큰 — 라이트 테마 오버라이드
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
     글로벌 리셋 + 기본 타이포
     ═══════════════════════════════════════════════════════ */
  * { box-sizing: border-box; }
  html, body { margin: 0; padding: 0; }

  /* 
    [iOS 스크롤 튐 방지 — body 레벨]
    iOS Safari가 DOM 변경 시 자동으로 스크롤 위치를 "보존"하려고 하는
    동작이 있는데, 이 보존 알고리즘이 Captive Portal WebView에서는
    오작동하여 스크롤이 튐. scroll-behavior: auto로 명시하고
    overflow-anchor를 none으로 두어 자동 앵커링 자체를 끔.
    (로그 뷰어는 내부에서 명시적으로 스크롤 관리)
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
      [iOS 스크롤 튐 방지]
      이전: min-height: 100vh
      문제: iOS Safari의 100vh는 "주소창 숨김 상태 기준"이라 실제 가시 영역보다 큼.
            로그 폴링으로 DOM이 계속 변하면 iOS가 주소창 상태를 재계산하면서
            body 높이가 출렁이고, 사용자 없이도 스크롤이 자동으로 튐.
            결과: 상단 타이틀바가 주기적으로 가려지고 화면이 널뛰기.
      해결: min-height 아예 제거. 콘텐츠 자체 높이만큼만 body가 차지하도록 함.
            배경색은 html에도 같이 걸어 스크롤 바운스 시 빈 영역이 안 보이게 보완.
    */
    padding: 16px 16px 24px 16px;
    /* 테마 전환 시 부드러운 trans. 하지만 너무 길면 UX 방해이므로 짧게 */
    transition: background-color 0.2s ease, color 0.2s ease;
    /* iOS 관성 스크롤 시 body가 컨테이너를 튀어나오는 현상 방지 */
    overscroll-behavior-y: contain;
  }
  /* body와 동일한 배경색을 html에도 지정 — iOS 관성 스크롤 시 빈 배경 덮기 */
  html { background: var(--bg); }
  html.theme-light { background: #f5f6f8; }

  /* ═══════════════════════════════════════════════════════
     헤더 — 제목 + 테마 토글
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
  /* 테마 토글 버튼 — 간결한 원형 버튼 */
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
     탭 네비게이션 — 가로 스크롤 가능 (좁은 화면 대비)
     ═══════════════════════════════════════════════════════ */
  nav.tabs {
    display: flex; gap: 4px;
    margin-bottom: 14px;
    /* 좁은 화면에서 탭이 잘리면 가로 스크롤 */
    overflow-x: auto;
    -webkit-overflow-scrolling: touch;
    /* 스크롤바 숨김 (iOS에서는 기본 안 보이지만 확실히) */
    scrollbar-width: none;
    padding-bottom: 2px; /* 언더라인 잘림 방지 */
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
     메인 콘텐츠 영역 — 탭 전환
     ═══════════════════════════════════════════════════════ */
  main { display: block; }
  section.tab-panel { display: none; }
  section.tab-panel.active { display: block; }

  /* ═══════════════════════════════════════════════════════
     카드 컴포넌트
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
     상태 표시 요소 (점 + 배지)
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
     플레이스홀더 — 아직 구현 안 된 탭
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
     푸터 — 하단 고정 정보
     ═══════════════════════════════════════════════════════ */
  footer {
    text-align: center;
    color: var(--fg-mute);
    font-size: 11px;
    margin-top: 20px;
    padding: 12px 0;
  }

  /* ═══════════════════════════════════════════════════════
     [단계 B] 카드 헤더 + 아이콘 버튼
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
     [단계 B] 버튼 계열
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
     [단계 B] 기기 카드 아이템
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

  /* 인라인 편집 모드 */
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
     [단계 B] 확인 영역 (인라인 확장) — §2.1 UX 원칙 준수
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
     [단계 B] 지역 메시지 (성공/에러, 카드 내 표시)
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
     [단계 B] 위험 섹션 강조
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
     [단계 C] 제어 탭 — Hero 버튼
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
     [단계 C] 카드 설명 + 버튼 행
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
     [단계 C] 슬라이더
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
     [단계 C] 세그먼티드 컨트롤 (로그 레벨)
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
     [단계 C] Factory 옵션 (2단계 분리 UI)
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
     [단계 D] 로그 탭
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
    padding: 0;  /* 내부 viewer가 꽉 차도록 */
    overflow: hidden;
  }
  .log-viewer {
    /* 
      [iOS 스크롤 튐 방지]
      이전: max-height: 55vh, min-height: 300px
      문제: vh는 iOS에서 주소창 변동에 따라 재계산됨 → 로그 뷰어 크기
            주기적으로 변화 → 스크롤 위치가 튐
      해결: 고정 픽셀(420px)로 변경. 모든 iPhone에서 적당한 크기이며
            값이 변하지 않아 안정적.
    */
    height: 420px;
    overflow-y: auto;
    padding: 10px 12px;
    font-family: "SF Mono", Menlo, Consolas, monospace;
    font-size: 11px;
    line-height: 1.5;
    background: var(--bg);
    /* iOS 관성 스크롤 */
    -webkit-overflow-scrolling: touch;
    /* 내부 스크롤이 끝나도 바깥(body) 스크롤로 전파되지 않게 — 튐 방지 */
    overscroll-behavior: contain;
    /* 
      [CSS Containment — 레이아웃 격리의 결정타]
      이 요소 내부의 레이아웃/스타일/크기/페인트 변경이 바깥 문서에
      영향을 미치지 않는다고 브라우저에 약속. 로그가 300ms마다 DOM에
      추가되어도 문서 전체 레이아웃이 재계산되지 않음.
      - layout: 이 요소의 레이아웃 변화가 외부에 영향 없음
      - style: CSS counter 등이 외부에 영향 없음
      - size: 자식 크기 변화가 자신의 크기에 영향 없음
        (height가 고정이므로 이 약속을 지킬 수 있음)
      - paint: 자식 렌더가 이 박스 밖으로 나가지 않음
      네 가지 합치면 strict 키워드.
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
    /* 한 줄 = flex: [시간] [내용] */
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
  /* 로그 레벨별 강조 (간단한 접두사 패턴 인식) */
  .log-line.lvl-err  .body { color: var(--err); }
  .log-line.lvl-err  { border-left-color: var(--err); }
  .log-line.lvl-warn .body { color: var(--warn); }
  .log-line.lvl-warn { border-left-color: var(--warn); }
  .log-line.lvl-ok   .body { color: var(--ok); }
  .log-line.lvl-info { border-left-color: var(--accent); }

  /* ═══════════════════════════════════════════════════════
     [단계 E] CLI 입력창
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
    /* iOS가 input을 화면에 "강제로 보이게 하는" 스크롤 동작 방지 */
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
    /* iOS Safari는 input font-size < 16px일 때 포커스 시 자동 확대.
       16px 이상으로 설정하여 확대 방지. 모노스페이스 글자가 좀 커 보이지만
       모바일에서 오히려 입력이 편함. */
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
     [단계 F] WiFi 설정 탭
     ═══════════════════════════════════════════════════════ */

  /* WiFi 설정 행 */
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

  /* 미니 버튼 (편집 링크 스타일) */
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

  /* 편집 모드 */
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
    font-size: 16px;  /* iOS 자동 확대 방지 */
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

  /* 채널 선택용 세그먼티드 (1-13) */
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

  /* 스텔스 상태 표시 */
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
     헤더
     ═══════════════════════════════════════════════════ -->
<header>
  <div class="title">
    <h1>FABLE Door Proximity</h1>
    <div class="sub" id="sub-ssid">FABLE-XXXXXXXX</div>
  </div>
  <button class="theme-btn" id="theme-btn" title="테마 전환">🌙</button>
</header>

<!-- ═══════════════════════════════════════════════════
     탭 네비게이션
     ═══════════════════════════════════════════════════ -->
<nav class="tabs" id="tabs">
  <button class="tab active" data-tab="status">   상태   </button>
  <button class="tab"        data-tab="devices">  기기   </button>
  <button class="tab"        data-tab="control">  제어   </button>
  <button class="tab"        data-tab="log">      로그   </button>
  <button class="tab"        data-tab="settings"> 설정   </button>
</nav>

<!-- ═══════════════════════════════════════════════════
     메인 — 탭 콘텐츠들
     ═══════════════════════════════════════════════════ -->
<main>

  <!-- 탭: 상태 -->
  <section class="tab-panel active" id="tab-status">
    <div class="card">
      <h2>시스템</h2>
      <div class="row"><span class="k">Free Heap</span>       <span class="v" id="s-heap">—</span></div>
      <div class="row"><span class="k">Min Free Heap</span>   <span class="v" id="s-minheap">—</span></div>
      <div class="row"><span class="k">Uptime</span>          <span class="v" id="s-uptime">—</span></div>
      <div class="row"><span class="k">펌웨어</span>           <span class="v" id="s-fw">—</span></div>
    </div>

    <div class="card">
      <h2>무선</h2>
      <div class="row">
        <span class="k">BLE</span>
        <span class="v"><span class="dot ok"></span>Scanning</span>
      </div>
      <div class="row"><span class="k">WiFi 클라이언트</span>  <span class="v" id="s-clients">—</span></div>
      <div class="row"><span class="k">SSID</span>            <span class="v" id="s-ssid">—</span></div>
    </div>
  </section>

  <!-- 탭: 기기 (단계 B) -->
  <section class="tab-panel" id="tab-devices">
    <div class="card">
      <div class="card-header">
        <h2 id="dev-heading">등록 기기 · —</h2>
        <button class="btn-icon" id="dev-refresh" title="새로고침">↻</button>
      </div>
      <div id="dev-list">
        <div class="placeholder" style="padding:24px;">
          <div class="sub">불러오는 중...</div>
        </div>
      </div>
    </div>

    <!-- 전체 삭제 섹션 — 모든 확인은 인라인 확장 -->
    <div class="card danger-card">
      <h2>전체 삭제</h2>
      <div class="danger-desc">등록된 모든 기기를 삭제하고 재부팅합니다.</div>
      <div class="danger-actions">
        <button class="btn-danger" id="dev-del-all-btn">전체 삭제</button>
      </div>
      <!-- 확인 영역 (인라인 확장, 초기 숨김) -->
      <div class="confirm-box" id="dev-del-all-confirm" style="display:none;">
        <div class="confirm-title">⚠️ 확인 필요</div>
        <div class="confirm-body">
          등록된 모든 iPhone / Apple Watch 기기가 삭제됩니다.
          이 동작은 되돌릴 수 없습니다.
          <br>삭제 후 재부팅됩니다.
        </div>
        <div class="confirm-actions">
          <button class="btn-secondary" id="dev-del-all-cancel">취소</button>
          <button class="btn-danger"    id="dev-del-all-yes">삭제 실행</button>
        </div>
      </div>
      <div class="local-msg" id="dev-del-all-msg"></div>
    </div>
  </section>

  <!-- 탭: 제어 (단계 C) -->
  <section class="tab-panel" id="tab-control">
    <!-- 수동 도어 오픈 -->
    <div class="card">
      <h2>도어 제어</h2>
      <div class="big-action">
        <button class="btn-hero" id="ctrl-unlock">
          <span class="hero-icon">🔓</span>
          <span class="hero-label">수동 도어 오픈</span>
        </button>
      </div>
      <div class="local-msg" id="ctrl-unlock-msg"></div>
    </div>

    <!-- 페어링 모드 -->
    <div class="card">
      <h2>페어링 모드</h2>
      <div class="card-desc">
        새 iPhone / Apple Watch 등록. 활성화 후 60초 안에 폰의 BT 설정에서
        <b>FABLE-4189E2E0-KEY</b>를 탭하세요.
      </div>
      <div class="btn-row">
        <button class="btn-primary" id="ctrl-pair-btn">페어링 시작</button>
        <span class="pair-countdown" id="ctrl-pair-count"></span>
      </div>
      <div class="local-msg" id="ctrl-pair-msg"></div>
    </div>

    <!-- 재동작 억제 시간 -->
    <div class="card">
      <h2>재동작 억제</h2>
      <div class="card-desc">
        도어 오픈 후 이 시간 동안 재동작 차단. iPhone이 계속 근접해 있어도
        문이 반복 열리지 않게 합니다.
      </div>
      <div class="slider-row">
        <input type="range" id="sys-timeout-slider" min="1" max="60" step="1">
        <span class="slider-value" id="sys-timeout-val">— 초</span>
      </div>
      <div class="btn-row">
        <button class="btn-primary" id="sys-timeout-save">저장</button>
      </div>
      <div class="local-msg" id="sys-timeout-msg"></div>
    </div>

    <!-- 로그 레벨 -->
    <div class="card">
      <h2>로그 레벨</h2>
      <div class="card-desc">
        시리얼/웹 로그의 상세도. 평상시 INFO, 문제 진단 시 DEBUG 이상 권장.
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

    <!-- 재부팅 -->
    <div class="card">
      <h2>재부팅</h2>
      <div class="card-desc">장치를 재시작합니다. 등록된 기기와 설정은 유지됩니다.</div>
      <div class="btn-row">
        <button class="btn-secondary" id="sys-reboot-btn">재부팅</button>
      </div>
      <div class="confirm-box" id="sys-reboot-confirm" style="display:none;">
        <div class="confirm-title">재부팅하시겠습니까?</div>
        <div class="confirm-body">연결이 잠시 끊어집니다. 약 5~10초 후 다시 접속 가능합니다.</div>
        <div class="confirm-actions">
          <button class="btn-secondary" data-action="reboot-cancel">취소</button>
          <button class="btn-primary"   data-action="reboot-yes">재부팅</button>
        </div>
      </div>
      <div class="local-msg" id="sys-reboot-msg"></div>
    </div>

    <!-- Factory Reset — 2단계 제공 -->
    <div class="card danger-card">
      <h2>초기화</h2>
      <div class="danger-desc">
        두 가지 초기화 옵션이 있습니다. 아래에서 선택하세요.
      </div>

      <!-- 옵션 1: BLE 기기만 -->
      <div class="factory-option">
        <div class="factory-option-head">
          <span class="factory-label">📱 BLE 기기만 초기화</span>
          <span class="factory-sub">WiFi 설정 보존</span>
        </div>
        <div class="factory-desc">
          등록된 모든 iPhone / Apple Watch 삭제. WiFi 접속 정보(SSID/비밀번호)는
          그대로 유지됩니다. 가족 재등록이나 장비 교체 시 사용.
        </div>
        <div class="btn-row">
          <button class="btn-danger" id="factory-ble-btn">BLE 기기 초기화</button>
        </div>
        <div class="confirm-box" id="factory-ble-confirm" style="display:none;">
          <div class="confirm-title">⚠️ BLE 기기를 전부 삭제하시겠습니까?</div>
          <div class="confirm-body">등록된 iPhone/Watch가 모두 삭제되고 재부팅됩니다. WiFi는 유지됩니다.</div>
          <div class="confirm-actions">
            <button class="btn-secondary" data-action="factory-ble-cancel">취소</button>
            <button class="btn-danger"    data-action="factory-ble-yes">실행</button>
          </div>
        </div>
        <div class="local-msg" id="factory-ble-msg"></div>
      </div>

      <!-- 옵션 2: 완전 초기화 -->
      <div class="factory-option">
        <div class="factory-option-head">
          <span class="factory-label">🏭 완전 초기화</span>
          <span class="factory-sub">공장 출하 상태</span>
        </div>
        <div class="factory-desc">
          BLE 기기 + 모든 설정 삭제. 공장 출하 상태로 되돌립니다.
          WiFi SSID·비밀번호·채널·스텔스도 모두 기본값으로 복원됩니다.
        </div>
        <div class="btn-row">
          <button class="btn-danger" id="factory-all-btn">완전 초기화</button>
        </div>
        <div class="confirm-box" id="factory-all-confirm" style="display:none;">
          <div class="confirm-title">⚠️⚠️ 완전 초기화 경고</div>
          <div class="confirm-body">
            이 동작은 모든 설정을 공장 출하 상태로 되돌립니다.
            <br>BLE 기기 목록 + 도어 설정 + (향후 WiFi 설정)이 모두 삭제됩니다.
            <br><b>되돌릴 수 없습니다.</b>
          </div>
          <div class="confirm-actions">
            <button class="btn-secondary" data-action="factory-all-cancel">취소</button>
            <button class="btn-danger"    data-action="factory-all-yes">완전 초기화</button>
          </div>
        </div>
        <div class="local-msg" id="factory-all-msg"></div>
      </div>
    </div>
  </section>

  <!-- 탭: 로그 (단계 D) -->
  <section class="tab-panel" id="tab-log">
    <!-- 로그 제어 바 -->
    <div class="card log-ctrl-card">
      <div class="log-ctrl-row">
        <label class="log-toggle">
          <input type="checkbox" id="log-autoscroll" checked>
          <span>자동 스크롤</span>
        </label>
        <label class="log-toggle">
          <input type="checkbox" id="log-paused">
          <span>일시정지</span>
        </label>
        <span class="log-stat" id="log-stat">—</span>
      </div>
      <div class="log-ctrl-row">
        <button class="btn-secondary" id="log-clear">지우기</button>
        <span class="log-gap-msg" id="log-gap-msg"></span>
      </div>
    </div>

    <!-- 로그 뷰어 -->
    <div class="card log-viewer-card">
      <div class="log-viewer" id="log-viewer">
        <div class="log-empty">로그를 기다리는 중...</div>
      </div>
    </div>

    <!-- [단계 E] CLI 입력창 -->
    <div class="card cli-card">
      <div class="cli-row">
        <span class="cli-prompt">&gt;</span>
        <!-- 
          iOS Safari 자동 확대 방지:
          - font-size:16px (CSS) 로 포커스 시 자동 확대 차단
          - viewport maximum-scale=1 로 이중 방어
          - autocomplete/autocapitalize/autocorrect/spellcheck 전부 off
          - inputmode="text" : 숫자 키패드 등 자동 전환 방지
          - enterkeyhint="send" : Enter 키를 "전송"으로 라벨링 (iOS 13+)

          [자동 포커스 탈취 방지]
          - 초기 로드 직후 JS가 명시적으로 blur 호출
          - 로그 폴링이 트리거하는 포커스 탈취는 "사용자가 의도적으로
            탭하지 않았다면 blur" 로직으로 차단
          - readonly 트릭은 썼다가 제거 — iOS가 선택 메뉴(붙여넣기/자동완성)
            만 띄우고 키보드는 안 뜨는 부작용 발생
        -->
        <input type="text" id="cli-input"
               placeholder="명령 입력 (예: list, help, status)"
               autocomplete="off" autocapitalize="off"
               autocorrect="off" spellcheck="false"
               inputmode="text" enterkeyhint="send">
        <button class="btn-secondary" id="cli-send-btn">실행</button>
      </div>
      <div class="cli-hint">
        <span>↑↓ 이전 명령 · Tab 자동완성</span>
        <span class="cli-quick">
          빠른 명령:
          <button class="cli-chip" data-cmd="list">list</button>
          <button class="cli-chip" data-cmd="status">status</button>
          <button class="cli-chip" data-cmd="help">help</button>
        </span>
      </div>
    </div>
  </section>

  <!-- 탭: 설정 — WiFi AP 설정 관리 (SSID/비밀번호/채널/스텔스/초기화) -->
  <section class="tab-panel" id="tab-settings">
    <!-- WiFi 설정 카드 -->
    <div class="card">
      <h2>WiFi 설정</h2>
      <div class="card-desc">
        변경 후에는 장치가 재부팅됩니다. 새 SSID로 다시 접속해주세요.
      </div>

      <!-- SSID -->
      <div class="wifi-row">
        <div class="wifi-label">SSID</div>
        <div class="wifi-value" data-field="ssid-view">
          <span id="wifi-ssid-display">—</span>
          <span class="wifi-default-tag" id="wifi-ssid-default" style="display:none;">기본값</span>
          <button class="btn-mini" data-action="edit-ssid">편집</button>
        </div>
        <!-- 편집 모드 (숨김) -->
        <div class="wifi-edit" id="wifi-ssid-edit" style="display:none;">
          <input type="text" id="wifi-ssid-input" maxlength="32"
                 placeholder="1-32 바이트, 한글/이모지 허용"
                 autocomplete="off" autocapitalize="off"
                 autocorrect="off" spellcheck="false">
          <div class="wifi-edit-actions">
            <button class="btn-secondary" data-action="cancel-ssid">취소</button>
            <button class="btn-primary"   data-action="save-ssid">저장</button>
          </div>
        </div>
      </div>

      <!-- Password -->
      <div class="wifi-row">
        <div class="wifi-label">비밀번호</div>
        <div class="wifi-value" data-field="pw-view">
          <span id="wifi-pw-display">••••••••</span>
          <span class="wifi-hint" id="wifi-pw-len">—</span>
          <button class="btn-mini" data-action="edit-pw">편집</button>
        </div>
        <!-- 편집 모드 (숨김) - 이중 입력 -->
        <div class="wifi-edit" id="wifi-pw-edit" style="display:none;">
          <input type="password" id="wifi-pw-input" maxlength="63"
                 placeholder="새 비밀번호 (8-63자, ASCII)"
                 autocomplete="new-password"
                 autocapitalize="off" autocorrect="off" spellcheck="false">
          <input type="password" id="wifi-pw-confirm" maxlength="63"
                 placeholder="비밀번호 확인"
                 autocomplete="new-password"
                 autocapitalize="off" autocorrect="off" spellcheck="false">
          <div class="wifi-edit-actions">
            <button class="btn-secondary" data-action="cancel-pw">취소</button>
            <button class="btn-primary"   data-action="save-pw">저장</button>
          </div>
          <div class="local-msg" id="wifi-pw-msg"></div>
        </div>
      </div>

      <!-- Channel -->
      <div class="wifi-row">
        <div class="wifi-label">채널</div>
        <div class="wifi-value">
          <span id="wifi-channel-display">—</span>
          <span class="wifi-hint">1–13</span>
          <button class="btn-mini" data-action="edit-channel">편집</button>
        </div>
        <div class="wifi-edit" id="wifi-channel-edit" style="display:none;">
          <div class="seg seg-channel" id="wifi-channel-seg">
            <!-- JS로 1~13 버튼 생성 -->
          </div>
          <div class="wifi-edit-actions">
            <button class="btn-secondary" data-action="cancel-channel">취소</button>
            <button class="btn-primary"   data-action="save-channel">저장</button>
          </div>
        </div>
      </div>

      <div class="local-msg" id="wifi-main-msg"></div>
    </div>

    <!-- 스텔스 모드 카드 -->
    <div class="card">
      <h2>스텔스 SSID</h2>
      <div class="card-desc">
        켜면 이 기기가 WiFi 목록에서 사라집니다. SSID를 직접 입력해야 접속 가능.
        <br><span class="wifi-hint">
          ℹ️ 전문 도구로는 여전히 탐지 가능. 일반 사용자 목록에서만 숨깁니다.
        </span>
      </div>

      <div class="stealth-row">
        <span class="stealth-label">현재 상태:</span>
        <span class="stealth-status" id="wifi-stealth-status">—</span>
        <button class="btn-secondary" id="wifi-stealth-btn">변경</button>
      </div>

      <!-- 인라인 확인 영역 (스텔스 ON 시) -->
      <div class="confirm-box" id="wifi-stealth-confirm" style="display:none;">
        <div class="confirm-title">⚠️ 확인 필요</div>
        <div class="confirm-body">
          스텔스 ON 시 이 기기가 WiFi 목록에서 사라집니다.
          <br>SSID <b id="wifi-stealth-ssid">—</b> 를 기억하세요 —
          잊으면 USB CLI 또는 Factory Reset만이 복구 수단입니다.
        </div>
        <div class="confirm-actions">
          <button class="btn-secondary" data-action="stealth-cancel">취소</button>
          <button class="btn-danger"    data-action="stealth-enable">활성화</button>
        </div>
      </div>

      <div class="local-msg" id="wifi-stealth-msg"></div>
    </div>

    <!-- WiFi 초기화 (Factory의 WiFi 버전) -->
    <div class="card danger-card">
      <h2>WiFi 설정 초기화</h2>
      <div class="danger-desc">
        WiFi 설정만 공장 기본값으로 되돌립니다. BLE 기기는 유지됩니다.
        <br>현재 SSID/비밀번호를 잃어버렸을 때의 복구 수단.
      </div>

      <div class="danger-actions">
        <button class="btn-danger" id="wifi-reset-btn">WiFi 초기화</button>
      </div>

      <div class="confirm-box" id="wifi-reset-confirm" style="display:none;">
        <div class="confirm-title">⚠️ WiFi 설정을 초기화할까요?</div>
        <div class="confirm-body">
          SSID·비밀번호·채널·스텔스 모두 공장 기본값으로 복원됩니다.
          <br>기본 SSID는 <b id="wifi-reset-default">FABLE-XXXXXXXX</b>
          이며 비밀번호는 <b>1234567890</b>.
        </div>
        <div class="confirm-actions">
          <button class="btn-secondary" data-action="wifi-reset-cancel">취소</button>
          <button class="btn-danger"    data-action="wifi-reset-yes">초기화</button>
        </div>
      </div>
      <div class="local-msg" id="wifi-reset-msg"></div>
    </div>
  </section>

</main>

<footer>
  <span id="f-info">자동 갱신 1초</span> ·
  <span>FABLE Door Proximity</span>
</footer>

<script>
/* ═══════════════════════════════════════════════════════
   테마 전환 — localStorage에 저장하여 새로고침 후에도 유지
   ═══════════════════════════════════════════════════════ */
(function() {
  const LS_KEY = 'fable_theme';  // 'dark' | 'light'
  const btn = document.getElementById('theme-btn');

  function apply(theme) {
    if (theme === 'light') {
      document.body.classList.add('theme-light');
      // html에도 붙임 — iOS 관성 스크롤 시 빈 배경색이 body와 일치하도록
      document.documentElement.classList.add('theme-light');
      btn.textContent = '☀️';
      btn.title = '라이트 → 다크 전환';
    } else {
      document.body.classList.remove('theme-light');
      document.documentElement.classList.remove('theme-light');
      btn.textContent = '🌙';
      btn.title = '다크 → 라이트 전환';
    }
    // meta theme-color도 갱신 (iOS Safari 주소창 색)
    const meta = document.querySelector('meta[name="theme-color"]');
    if (meta) meta.content = (theme === 'light') ? '#f8fafc' : '#0f172a';
  }

  // 초기 로드 — 저장된 테마 적용 (기본은 다크)
  let current = 'dark';
  try {
    const saved = localStorage.getItem(LS_KEY);
    if (saved === 'light' || saved === 'dark') current = saved;
  } catch (e) { /* Captive Portal이 localStorage 막는 경우도 있음 */ }
  apply(current);

  btn.addEventListener('click', () => {
    current = (current === 'dark') ? 'light' : 'dark';
    apply(current);
    try { localStorage.setItem(LS_KEY, current); } catch (e) {}
  });
})();

/* ═══════════════════════════════════════════════════════
   탭 전환 — localStorage에 마지막 탭 저장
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

  // 초기 — 저장된 탭 복원 (기본은 status)
  let initial = 'status';
  try {
    const saved = localStorage.getItem(LS_KEY);
    if (saved) initial = saved;
  } catch (e) {}
  activate(initial);
})();

/* ═══════════════════════════════════════════════════════
   상태 폴링 — 1초마다 /api/status
   
   [iOS 스크롤 튐 완화]
   상태 탭이 아니면 폴링 중지. 로그 탭에서는 이미 300ms마다 로그 폴링이
   돌고 있는데 상태 폴링까지 1초마다 동시에 돌면 DOM 업데이트가 중첩되어
   iOS가 레이아웃 재계산을 자주 하게 됨. 각 탭에 필요한 폴링만 돌도록 제한.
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
      // [iOS 스크롤 튐 완화] 헤더의 sub-ssid는 변하지 않는 값이므로
      // 처음 한 번만 설정. 매초 같은 값을 재설정하면 iOS가 DOM 변경으로
      // 인식하여 레이아웃 재검사를 트리거할 수 있음.
      const subEl = document.getElementById('sub-ssid');
      if (subEl && !subEl._filled) {
        subEl.textContent = j.ssid;
        subEl._filled = true;
      }
    } catch (e) { /* 다음 틱에 재시도 */ }
  }

  function isStatusTabActive() {
    return document.querySelector('.tab.active')?.dataset.tab === 'status';
  }

  function start() {
    if (pollTimer) return;
    update();  // 즉시 한 번
    pollTimer = setInterval(update, 1000);
  }
  function stop() {
    if (pollTimer) { clearInterval(pollTimer); pollTimer = null; }
  }

  // 초기 탭이 상태면 바로 시작, 아니면 대기
  if (isStatusTabActive()) start();

  // 탭 전환 시 상태 탭 여부에 따라 시작/중지
  document.querySelectorAll('.tab').forEach(t => {
    t.addEventListener('click', () => {
      if (t.dataset.tab === 'status') start();
      else                             stop();
    });
  });

  // 페이지 가시성 변화도 반영
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) stop();
    else if (isStatusTabActive()) start();
  });
})();

/* ═══════════════════════════════════════════════════════
   [단계 B] 기기 관리 로직
   ═══════════════════════════════════════════════════════ */
(function() {
  const listEl    = document.getElementById('dev-list');
  const headEl    = document.getElementById('dev-heading');
  const refreshBtn = document.getElementById('dev-refresh');

  // IRK 16바이트 hex → "A4334C74..C24E" 형태 축약
  function shortIrk(hex) {
    if (!hex || hex.length < 16) return hex;
    return hex.substring(0, 8) + '..' + hex.substring(hex.length - 4);
  }

  // HTML 이스케이프 (사용자 레이블에 <, > 섞일 수 있음)
  function esc(s) {
    return String(s ?? '')
      .replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;')
      .replace(/"/g,'&quot;').replace(/'/g,'&#39;');
  }

  // 지역 메시지 표시 — 해당 엘리먼트에 inline. 일정 시간 후 자동 숨김
  function showMsg(el, text, kind /* 'ok'|'err'|'info' */, ttl) {
    el.className = 'local-msg show ' + kind;
    el.textContent = text;
    clearTimeout(el._timer);
    if (ttl) el._timer = setTimeout(() => {
      el.className = 'local-msg';
    }, ttl);
  }

  // 한 기기 카드 렌더링
  function renderDevice(d) {
    const learning = d.learning ? 1 : 0;
    const near = d.near ? 1 : 0;
    const rssiText = learning ? '학습중...' : (d.rssi + ' dBm');
    const nearText = near ? 'Near' : 'Far';
    const nearClass = near ? 'near' : 'far';

    return `
      <div class="dev-item" data-idx="${d.idx}">
        <div class="dev-item-head">
          <span class="dev-idx">#${String(d.idx).padStart(2,'0')}</span>
          <span class="dev-name" data-field="name">${esc(d.label)}</span>
          <button class="dev-edit-btn" data-action="edit">편집</button>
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
          <button class="btn-secondary" data-action="relearn">RSSI 재학습</button>
          <button class="btn-danger"    data-action="delete">삭제</button>
        </div>
        <div class="local-msg" data-role="msg"></div>
      </div>
    `;
  }

  // 목록 불러오기
  async function loadDevices() {
    try {
      refreshBtn.disabled = true;
      const r = await fetch('/api/devices', { cache: 'no-store' });
      const j = await r.json();
      headEl.textContent = `등록 기기 · ${j.count} / ${j.max}`;
      if (j.count === 0) {
        listEl.innerHTML = '<div class="placeholder" style="padding:24px;">' +
                           '<div class="sub">등록된 기기가 없습니다</div>' +
                           '<div class="sub" style="margin-top:4px;font-size:11px;">' +
                           '제어 탭에서 페어링 모드 진입 가능</div></div>';
      } else {
        listEl.innerHTML = j.devices.map(renderDevice).join('');
      }
    } catch (e) {
      listEl.innerHTML = '<div class="placeholder" style="padding:24px;color:var(--err);">' +
                         '<div class="sub">기기 목록 조회 실패</div></div>';
    } finally {
      refreshBtn.disabled = false;
    }
  }

  // 인라인 편집 모드 전환
  function startEdit(item, currentName) {
    // 이미 편집 중이면 무시
    if (item.querySelector('.dev-edit-row')) return;

    const head = item.querySelector('.dev-item-head');
    const editRow = document.createElement('div');
    editRow.className = 'dev-edit-row';
    editRow.innerHTML = `
      <input type="text" maxlength="32" value="${esc(currentName)}">
      <button class="btn-primary"   data-action="save-name">저장</button>
      <button class="btn-secondary" data-action="cancel-edit">취소</button>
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
      showMsg(msgEl, '이름을 입력하세요', 'err', 3000);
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
        showMsg(msgEl, '이름이 변경되었습니다', 'ok', 2000);
        // 목록 다시 불러와서 최신 상태 반영
        setTimeout(loadDevices, 300);
      } else {
        showMsg(msgEl, '실패: ' + (j.error || 'unknown'), 'err', 3000);
      }
    } catch (e) {
      showMsg(msgEl, '네트워크 오류', 'err', 3000);
    }
  }

  // RSSI 재학습
  async function relearnDevice(item) {
    const idx = parseInt(item.dataset.idx, 10);
    const msgEl = item.querySelector('[data-role="msg"]');
    showMsg(msgEl, '요청 전송 중...', 'info');
    try {
      const r = await fetch('/api/device/relearn', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ idx })
      });
      const j = await r.json();
      if (j.ok) {
        showMsg(msgEl, 'RSSI 재학습 시작. iPhone을 근처에 두세요.', 'ok', 4000);
        setTimeout(loadDevices, 500);
      } else {
        showMsg(msgEl, '실패: ' + (j.error || 'unknown'), 'err', 3000);
      }
    } catch (e) {
      showMsg(msgEl, '네트워크 오류', 'err', 3000);
    }
  }

  // 개별 삭제 — 인라인 확인 영역을 같은 카드에 확장
  function showDeleteConfirm(item) {
    // 이미 확인 중이면 스킵
    if (item.querySelector('.confirm-box')) return;

    const actions = item.querySelector('.dev-actions');
    const box = document.createElement('div');
    box.className = 'confirm-box';
    box.innerHTML = `
      <div class="confirm-title">⚠️ 이 기기를 삭제할까요?</div>
      <div class="confirm-body">삭제하면 이 기기는 더 이상 도어를 열 수 없습니다.</div>
      <div class="confirm-actions">
        <button class="btn-secondary" data-action="del-cancel">취소</button>
        <button class="btn-danger"    data-action="del-yes">삭제</button>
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
        showMsg(msgEl, '삭제됨', 'ok', 1500);
        setTimeout(loadDevices, 500);
      } else {
        showMsg(msgEl, '실패: ' + (j.error || 'unknown'), 'err', 3000);
      }
    } catch (e) {
      showMsg(msgEl, '네트워크 오류', 'err', 3000);
    }
  }

  // 기기 리스트 이벤트 위임 (하나의 리스너로 모든 버튼 처리)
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

  // 새로고침 버튼
  refreshBtn.addEventListener('click', loadDevices);

  // 기기 탭 진입 시 자동 로드 (tab 클릭 이벤트 훅)
  document.querySelectorAll('.tab').forEach(t => {
    t.addEventListener('click', () => {
      if (t.dataset.tab === 'devices') loadDevices();
    });
  });

  // 페이지 로드 시 기기 탭이 초기 탭이면 한 번 불러옴
  if (document.querySelector('.tab.active')?.dataset.tab === 'devices') {
    loadDevices();
  }

  /* ─────────────────────────────────────────────
     전체 삭제 플로우 — 인라인 확장 확인 패턴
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
                '✓ 삭제됨. ' + (j.reboot_in_sec || 1) + '초 후 재부팅됩니다...',
                'info');
      } else {
        showMsg(delAllMsg, '실패: ' + (j.error || 'unknown'), 'err', 4000);
        delAllYes.disabled = false;
        delAllCancel.disabled = false;
      }
    } catch (e) {
      showMsg(delAllMsg, '네트워크 오류', 'err', 4000);
      delAllYes.disabled = false;
      delAllCancel.disabled = false;
    }
  });
})();

/* ═══════════════════════════════════════════════════════
   [단계 C] 제어 탭 — 도어, 페어링, 시스템 설정
   ═══════════════════════════════════════════════════════ */
(function() {
  // 공용 헬퍼 — 단계 B와 유사한 지역 메시지 표시
  function showMsg(el, text, kind, ttl) {
    el.className = 'local-msg show ' + kind;
    el.textContent = text;
    clearTimeout(el._timer);
    if (ttl) el._timer = setTimeout(() => {
      el.className = 'local-msg';
    }, ttl);
  }

  // POST JSON 공용 함수
  async function postJson(url, body) {
    const r = await fetch(url, {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body || {})
    });
    return r.json();
  }

  /* ─── 수동 도어 오픈 ─── */
  const unlockBtn = document.getElementById('ctrl-unlock');
  const unlockMsg = document.getElementById('ctrl-unlock-msg');
  unlockBtn.addEventListener('click', async () => {
    unlockBtn.disabled = true;
    try {
      const j = await postJson('/api/control/unlock');
      if (j.ok) {
        showMsg(unlockMsg, '✓ 도어 오픈 신호 전송됨', 'ok', 2500);
      } else {
        showMsg(unlockMsg, '실패: ' + (j.error || 'unknown'), 'err', 3000);
      }
    } catch (e) {
      showMsg(unlockMsg, '네트워크 오류', 'err', 3000);
    } finally {
      setTimeout(() => { unlockBtn.disabled = false; }, 1500);
    }
  });

  /* ─── 페어링 모드 ─── */
  const pairBtn   = document.getElementById('ctrl-pair-btn');
  const pairMsg   = document.getElementById('ctrl-pair-msg');
  const pairCount = document.getElementById('ctrl-pair-count');
  let   pairTimer = null;

  async function startPairing() {
    pairBtn.disabled = true;
    try {
      const j = await postJson('/api/control/pair');
      if (j.ok) {
        showMsg(pairMsg, '✓ 페어링 모드 시작. 폰 BT 설정에서 FABLE-… 탭하세요.', 'ok');
        startCountdown(j.timeout_sec || 60);
      } else {
        showMsg(pairMsg, '실패: ' + (j.error || 'unknown'), 'err', 3000);
        pairBtn.disabled = false;
      }
    } catch (e) {
      showMsg(pairMsg, '네트워크 오류', 'err', 3000);
      pairBtn.disabled = false;
    }
  }
  pairBtn.addEventListener('click', startPairing);

  function startCountdown(seconds) {
    let remaining = seconds;
    if (pairTimer) clearInterval(pairTimer);

    const tick = async () => {
      pairCount.textContent = `⏱ ${remaining}초 남음`;
      remaining--;

      // 주기적으로 상태 확인 — 페어링 완료되면 ESP가 재부팅할 것
      try {
        const r = await fetch('/api/control/pair/status', { cache: 'no-store' });
        const j = await r.json();
        if (!j.pairing) {
          // 페어링 모드 꺼졌음 (완료됨 or 타임아웃)
          clearInterval(pairTimer);
          pairTimer = null;
          pairCount.textContent = '';
          pairBtn.disabled = false;
          showMsg(pairMsg, '페어링 모드 종료', 'info', 3000);
          return;
        }
      } catch (e) { /* 재부팅 중일 수 있음 — 조용히 패스 */ }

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

  /* ─── 재동작 억제 시간 (슬라이더) ─── */
  const slider    = document.getElementById('sys-timeout-slider');
  const sliderVal = document.getElementById('sys-timeout-val');
  const timeoutSave = document.getElementById('sys-timeout-save');
  const timeoutMsg  = document.getElementById('sys-timeout-msg');

  slider.addEventListener('input', () => {
    sliderVal.textContent = slider.value + ' 초';
  });

  timeoutSave.addEventListener('click', async () => {
    timeoutSave.disabled = true;
    try {
      const j = await postJson('/api/sys/timeout', { seconds: parseInt(slider.value, 10) });
      if (j.ok) {
        showMsg(timeoutMsg, '✓ 저장되었습니다', 'ok', 2500);
      } else {
        showMsg(timeoutMsg, '실패: ' + (j.error || 'unknown'), 'err', 3000);
      }
    } catch (e) {
      showMsg(timeoutMsg, '네트워크 오류', 'err', 3000);
    } finally {
      timeoutSave.disabled = false;
    }
  });

  /* ─── 로그 레벨 세그먼트 ─── */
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
          showMsg(logMsg, '✓ 레벨 ' + level + ' 적용', 'ok', 2000);
        } else {
          showMsg(logMsg, '실패: ' + (j.error || 'unknown'), 'err', 3000);
        }
      } catch (e) {
        showMsg(logMsg, '네트워크 오류', 'err', 3000);
      }
    });
  });

  /* ─── 재부팅 (인라인 확인 영역) ─── */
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
                  '✓ 재부팅 중... 약 10초 후 페이지를 새로고침하세요.',
                  'info');
        } else {
          showMsg(rebootMsg, '실패: ' + (j.error || 'unknown'), 'err', 3000);
          btn.disabled = false;
        }
      } catch (e) {
        showMsg(rebootMsg, '네트워크 오류', 'err', 3000);
        btn.disabled = false;
      }
    }
  });

  /* ─── Factory Reset — BLE만 ─── */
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
                  '✓ BLE 기기 초기화. ' + (j.reboot_in_sec || 1) + '초 후 재부팅...',
                  'info');
        } else {
          showMsg(fbleMsg, '실패: ' + (j.error || 'unknown'), 'err', 3000);
          btn.disabled = false;
        }
      } catch (e) {
        showMsg(fbleMsg, '네트워크 오류', 'err', 3000);
        btn.disabled = false;
      }
    }
  });

  /* ─── Factory Reset — 완전 초기화 ─── */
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
                  '✓ 완전 초기화. ' + (j.reboot_in_sec || 1) + '초 후 재부팅...',
                  'info');
        } else {
          showMsg(fallMsg, '실패: ' + (j.error || 'unknown'), 'err', 3000);
          btn.disabled = false;
        }
      } catch (e) {
        showMsg(fallMsg, '네트워크 오류', 'err', 3000);
        btn.disabled = false;
      }
    }
  });

  /* ─── 초기 설정 로드 ─── */
  async function loadSysConfig() {
    try {
      const r = await fetch('/api/sys/config', { cache: 'no-store' });
      const j = await r.json();
      // 슬라이더
      slider.value = j.timeout;
      sliderVal.textContent = j.timeout + ' 초';
      // 로그 레벨 세그먼트 활성화
      segBtns.forEach(b => {
        b.classList.toggle('active', parseInt(b.dataset.loglevel, 10) === j.loglevel);
      });
    } catch (e) { /* 조용히 실패 */ }
  }

  // 제어 탭 진입 시 자동 로드
  document.querySelectorAll('.tab').forEach(t => {
    t.addEventListener('click', () => {
      if (t.dataset.tab === 'control') loadSysConfig();
    });
  });

  // 초기 탭이 control이면 바로 로드
  if (document.querySelector('.tab.active')?.dataset.tab === 'control') {
    loadSysConfig();
  } else {
    // 초기 탭이 아니어도 한 번은 불러둠 (탭 전환 즉시 반영)
    loadSysConfig();
  }
})();

/* ═══════════════════════════════════════════════════════
   [단계 D] 로그 탭 — Long-polling + 링 버퍼 뷰어
   ═══════════════════════════════════════════════════════ */
(function() {
  // [iOS 스크롤 튐 완화] POLL_MS를 300 → 1000으로 완화.
  // 300ms는 체감상 "실시간"처럼 느껴지지만, iOS Safari에서는 매 폴링마다
  // DOM 업데이트 + 레이아웃 재계산이 발생하여 누적적으로 스크롤을 흔듦.
  // 1000ms로 늘려도 로그 스트림 용도로는 충분히 빠름.
  // (고속 디버깅이 필요하면 향후 "자동 갱신 주기" 설정 UI 추가 가능)
  const POLL_MS   = 1000;
  // 클라이언트가 화면에 유지할 최대 줄 수.
  // 서버측 링 버퍼가 64슬롯이므로, 클라이언트는 그보다 약간 여유있게
  // 150줄 정도만 유지. 이 이상 쌓이면 오래된 줄부터 DOM에서 제거.
  const MAX_LINES = 150;

  const viewer      = document.getElementById('log-viewer');
  const statEl      = document.getElementById('log-stat');
  const gapEl       = document.getElementById('log-gap-msg');
  const autoscroll  = document.getElementById('log-autoscroll');
  const pausedBox   = document.getElementById('log-paused');
  const clearBtn    = document.getElementById('log-clear');

  let cursor      = 0;        // 마지막으로 받은 seq
  let pollTimer   = null;
  let lineCount   = 0;        // 화면상 줄 수 (MAX_LINES 관리용)
  let isTabActive = false;    // 로그 탭이 현재 활성인가

  // HTML 이스케이프
  function esc(s) {
    return String(s ?? '')
      .replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;')
      .replace(/"/g,'&quot;').replace(/'/g,'&#39;');
  }

  // ts(ms) → "MM:SS.ms" 형태
  function fmtTs(ms) {
    const total = Math.floor(ms / 1000);
    const mm = String(Math.floor(total / 60) % 60).padStart(2, '0');
    const ss = String(total % 60).padStart(2, '0');
    const ms3 = String(ms % 1000).padStart(3, '0');
    return mm + ':' + ss + '.' + ms3;
  }

  // 로그 내용에서 레벨 추측 (간단한 휴리스틱)
  // 기존 코드베이스의 DBG/DBGE/DBGI 패턴 기반
  function detectLevel(msg) {
    // 대괄호 접두어 다음에 오는 키워드 기준
    // "[MAIN] Error: ..." → err
    // "[API] OK: ..."     → ok
    const lower = msg.toLowerCase();
    if (/\b(error|failed|fail|err)\b/.test(lower)) return 'err';
    if (/\b(warn|warning|timeout)\b/.test(lower)) return 'warn';
    if (/\b(ok|success|complete)\b/.test(lower)) return 'ok';
    // 대괄호로 감싼 모듈 접두어가 있으면 info로 표시
    if (/^\[[A-Z]+\]/.test(msg.trim())) return 'info';
    return '';
  }

  function renderLog(logs) {
    // viewer의 "로그 기다리는 중" empty 메시지 제거
    const empty = viewer.querySelector('.log-empty');
    if (empty && logs.length > 0) empty.remove();

    // [iOS 스크롤 튐 방지 — 핵심 원인 진단]
    // 일시정지 시 튐 사라짐 → 로그 폴링 자체가 원인
    // 범인은 `viewer.scrollTop = viewer.scrollHeight` 할당.
    // iOS Safari는 scrollTop을 JS로 설정하면 내부 scroll 이벤트를
    // 발사하고, 이게 Captive Portal WebView에서 body까지 전파되는
    // 경로가 있음 (일반 Safari에서는 없음).
    //
    // 해결: scrollTop을 "직접 끝값"으로 설정하는 대신,
    //   1) `overflow-anchor`를 활용 (CSS가 자동으로 하단 고정)
    //   2) scrollTop 설정이 필요할 땐 아주 드물게만, 그것도
    //      "끝에 있었을 때만" (사용자가 위로 올린 상태면 손대지 않음)
    //   3) 많은 로그가 한 번에 들어오는 경우엔 scrollTo가 아닌
    //      lastElementChild의 offsetTop으로 부드럽게 이동

    // 끝 근처에 있었는지 기록 (append 전에)
    const wasAtBottom = viewer.scrollTop + viewer.clientHeight >= viewer.scrollHeight - 10;

    // 문서 fragment로 한 번에 append (reflow 줄이기)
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

    // 최대 줄 수 초과 시 오래된 것부터 제거.
    // 한 폴링에 로그 20줄이 들어오면 20번 removeChild를 각각 호출하면
    // iOS 레이아웃이 그때마다 재계산되어 스크롤이 튐. 배치로 묶어 처리.
    const excess = lineCount - MAX_LINES;
    if (excess > 0) {
      for (let i = 0; i < excess; i++) {
        const first = viewer.firstElementChild;
        if (!first) break;
        first.remove();
      }
      lineCount -= excess;
    }

    // 자동 스크롤 — 끝에 있었을 때만, 그리고 scrollTop 직접 대입은 최대한 피함.
    // CSS `overflow-anchor: auto`가 기본값이고, 여기에 기댈 수 있다면
    // 브라우저가 알아서 하단을 유지함. 다만 Safari는 이 동작이 불안정하니
    // 명시적으로 한 번만 설정하되, "사용자가 이미 끝에 있을 때만"
    // (= 건드릴 의미가 있을 때만).
    if (autoscroll.checked && wasAtBottom) {
      // requestAnimationFrame 안에서 설정하면 레이아웃 확정 후 한 프레임에
      // 묶여 처리됨. 중간 값으로 튀는 현상 최소화.
      requestAnimationFrame(() => {
        // 현재 scrollTop이 이미 맞으면 스킵 (iOS scroll 이벤트 트리거 회피)
        const target = viewer.scrollHeight - viewer.clientHeight;
        if (Math.abs(viewer.scrollTop - target) > 1) {
          viewer.scrollTop = target;
        }
      });
    }
    // 사용자가 위로 스크롤한 상태(wasAtBottom=false)면 절대 scrollTop 건드리지 않음
  }

  async function pollOnce() {
    if (pausedBox.checked) return;  // 일시정지 중이면 스킵
    if (!isTabActive) return;       // 로그 탭 아닐 때는 폴링 안 함 (네트워크 절약)

    try {
      const url = '/api/logs/tail?since=' + cursor;
      const r = await fetch(url, { cache: 'no-store' });
      const j = await r.json();

      // gap 감지: cursor가 oldest보다 작으면 일부 로그 놓쳤다는 뜻
      if (cursor > 0 && j.oldest > cursor + 1) {
        const missed = j.oldest - cursor - 1;
        gapEl.textContent = `⚠ ${missed}개 로그 누락 (버퍼 초과)`;
        setTimeout(() => { gapEl.textContent = ''; }, 3000);
      }

      if (j.logs && j.logs.length > 0) {
        renderLog(j.logs);
      }

      if (j.cursor > cursor) {
        cursor = j.cursor;
      } else if (cursor === 0 && j.latest > 0) {
        // 첫 접속 — 최신 위치로 점프 (과거 로그 폭주 방지)
        cursor = j.latest;
      }

      // 상태 표시 — 값이 실제로 바뀐 경우에만 DOM 업데이트
      // (iOS에서 textContent 재할당은 동일 값이어도 레이아웃 검사 트리거 가능)
      const newStat = `seq ${j.latest || 0} · ${lineCount}줄`;
      if (statEl.textContent !== newStat) statEl.textContent = newStat;
    } catch (e) {
      // 네트워크 오류 — 조용히 다음 틱 재시도
      statEl.textContent = '연결 대기...';
    }
  }

  function startPolling() {
    if (pollTimer) return;
    pollOnce();  // 즉시 한 번
    pollTimer = setInterval(pollOnce, POLL_MS);
  }

  function stopPolling() {
    if (pollTimer) {
      clearInterval(pollTimer);
      pollTimer = null;
    }
  }

  // 지우기 버튼 — 화면만 비움 (서버 버퍼는 유지)
  clearBtn.addEventListener('click', () => {
    viewer.innerHTML = '<div class="log-empty">지워졌습니다 (새 로그 대기 중...)</div>';
    lineCount = 0;
  });

  // 탭 진입/이탈 감지 — 로그 탭 아닐 때는 폴링 중지 (WiFi 절약)
  // 또한 탭 전환 시 활성 요소를 blur 시켜 모바일 키보드 숨김 (iOS 버그 대응)
  document.querySelectorAll('.tab').forEach(t => {
    t.addEventListener('click', () => {
      const isLog = t.dataset.tab === 'log';
      isTabActive = isLog;
      if (isLog) startPolling();
      else       stopPolling();
      // 활성 input이 있으면 blur (키보드 내리기)
      if (document.activeElement && document.activeElement.tagName === 'INPUT') {
        document.activeElement.blur();
      }
    });
  });

  // 초기 탭이 로그면 바로 시작
  if (document.querySelector('.tab.active')?.dataset.tab === 'log') {
    isTabActive = true;
    startPolling();
  }

  // 페이지 가시성 변화 (백그라운드 전환 시 폴링 중지)
  document.addEventListener('visibilitychange', () => {
    if (document.hidden) {
      stopPolling();
    } else if (isTabActive) {
      startPolling();
    }
  });
})();

/* ═══════════════════════════════════════════════════════
   [단계 E] CLI 반향 입력창
   ═══════════════════════════════════════════════════════ */
(function() {
  const input      = document.getElementById('cli-input');
  const sendBtn    = document.getElementById('cli-send-btn');
  const chips      = document.querySelectorAll('.cli-chip');

  // ─────────────────────────────────────────────────────
  // [iOS 포커스 탈취 방지] 의도 감지 방식
  //
  // 문제: 로그 탭 진입 후 약 1~2초 뒤 iOS Safari가 input으로 포커스를
  //       강제로 끌어가서 키보드가 자동으로 올라옴.
  //
  // 시도 1: readonly + tabindex="-1" 초기 잠금
  //   → iOS가 readonly input을 "텍스트 선택 요소"로 인식하여
  //     탭 시 선택 메뉴(붙여넣기/자동완성)만 뜨고 키보드는 안 뜸.
  //     부작용이 너무 커서 폐기.
  //
  // 시도 2 (현재): "사용자가 의도적으로 탭했는가" 추적
  //   - userTappedInput 플래그: true일 때만 포커스 허용
  //   - touchstart/mousedown에서 true 설정 (사용자 의도 감지)
  //   - blur 시 false 복귀
  //   - focus 이벤트가 발생하지만 플래그가 false면 강제로 blur
  //     → iOS의 자동 포커스 탈취 차단, 사용자 탭은 정상 동작
  // ─────────────────────────────────────────────────────
  let userTappedInput = false;

  // 사용자가 의도적으로 input을 탭/클릭한 순간
  // touchstart는 iOS에서 focus 이벤트보다 먼저 발생
  input.addEventListener('touchstart', () => {
    userTappedInput = true;
  }, { passive: true });
  input.addEventListener('mousedown', () => {
    userTappedInput = true;
  });

  // iOS가 자동으로 포커스를 걸려고 할 때 차단
  // 사용자가 탭하지 않았는데 focus 이벤트가 왔다면 비정상 → 즉시 blur
  input.addEventListener('focus', () => {
    if (!userTappedInput) {
      // 다음 이벤트 루프에서 blur (focus 이벤트 안에서 blur 호출 시 루프 우려)
      setTimeout(() => input.blur(), 0);
    }
    // 사용자가 탭한 경우엔 여기서 아무것도 안 함 (정상 포커스 유지)
  });

  // blur 시 플래그 리셋 (다음 탭 시도를 위해)
  input.addEventListener('blur', () => {
    userTappedInput = false;
  });

  // 페이지 로드 직후에도 혹시 iOS가 포커스를 잡고 있다면 풀어주기
  // (안전장치 - touchstart/mousedown 없이 들어온 첫 focus는 차단됨)
  setTimeout(() => {
    if (document.activeElement === input) input.blur();
  }, 100);

  // 명령어 히스토리 — 세션 동안만 유지 (새로고침하면 초기화)
  // localStorage는 Captive Portal에서 불안정할 수 있어 메모리 유지
  const history = [];
  let histIdx   = -1;  // -1 = 히스토리에 없는 상태 (현재 입력 중)
  let draft     = ''; // 히스토리 탐색 전 입력값 (↓로 복귀 시 복원)

  // 사용 가능한 명령어 (자동완성용)
  // 기존 CLI 테이블과 동기화 필요 — Phase 추가 시 여기도 갱신
  const COMMANDS = [
    'list', 'irk', 'del', 'rename', 'rssi',
    'status', 'timeout', 'unlock', 'pair',
    'factory', 'reboot', 'loglevel', 'ver', 'help',
    // 약어
    'll', 'ls', 'rb', 'ul', 'pr'
  ];

  async function execCommand(cmd) {
    cmd = cmd.trim();
    if (!cmd) return;

    // 히스토리에 추가 (연속 중복은 제외)
    if (history.length === 0 || history[history.length - 1] !== cmd) {
      history.push(cmd);
      // 너무 많이 쌓이면 오래된 것 제거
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
        // 실패 메시지는 로그 스트림이 아니라 별도 표시가 필요하지만
        // 일관성을 위해 로그 뷰어로 흘림 (서버가 오류 응답만 보낸 경우 대비)
        // 정상 경로에서는 서버가 이미 fable_log로 에코했으므로 이 경로는 드묾
        console.error('CLI error:', j.error);
      }
    } catch (e) {
      console.error('CLI network error:', e);
    } finally {
      sendBtn.disabled = false;
      // [iOS 버그 수정] 여기서 input.focus()를 호출하면 모바일에서
      // 키보드가 강제로 다시 떠서 UX가 나빠짐.
      // 사용자가 원할 때 직접 입력창을 탭하면 됨.
    }
  }

  // 공통 키 단축: Enter, ↑, ↓, Tab
  input.addEventListener('keydown', (ev) => {
    if (ev.key === 'Enter') {
      ev.preventDefault();
      execCommand(input.value);
    } else if (ev.key === 'ArrowUp') {
      // 이전 명령 탐색
      if (history.length === 0) return;
      ev.preventDefault();
      if (histIdx === -1) {
        draft = input.value;       // 현재 입력 임시 저장
        histIdx = history.length - 1;
      } else if (histIdx > 0) {
        histIdx--;
      }
      input.value = history[histIdx];
      // 커서 끝으로
      setTimeout(() => input.setSelectionRange(input.value.length, input.value.length), 0);
    } else if (ev.key === 'ArrowDown') {
      // 다음 명령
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
      // 자동완성 — 접두사 매칭
      ev.preventDefault();
      const cur = input.value.trim();
      if (!cur) return;
      // 명령어 부분만 매칭 (첫 단어)
      const parts = cur.split(/\s+/);
      const head = parts[0];
      const matches = COMMANDS.filter(c => c.startsWith(head));
      if (matches.length === 1) {
        // 유일한 매칭 — 완성
        parts[0] = matches[0];
        input.value = parts.join(' ') + (parts.length === 1 ? ' ' : '');
      } else if (matches.length > 1) {
        // 여러 개 — 로그 스트림에 후보 표시 (fable_log 경로 없으므로 직접 안 됨)
        // 대신 placeholder로 간단히 힌트
        input.placeholder = '후보: ' + matches.slice(0, 5).join(', ');
        setTimeout(() => {
          input.placeholder = '명령 입력 (예: list, help, status) — Enter로 실행';
        }, 2500);
      }
    }
  });

  sendBtn.addEventListener('click', () => execCommand(input.value));

  // 빠른 명령 chip — 탭 후 바로 실행 (input 자체는 사용 안 함)
  chips.forEach(c => {
    c.addEventListener('click', () => {
      execCommand(c.dataset.cmd);
    });
  });

  // 탭 전환 시 활성 input이 있으면 blur (키보드 내리기)
  // 의도 감지 방식에서는 plain input이므로 readonly 토글 불필요.
  // 단계 D의 탭 전환 로직에 이미 blur 호출이 있지만, 여기서 한 번 더
  // 안전망으로 깔아둠 (이벤트 등록 순서에 영향받지 않도록).
  document.querySelectorAll('.tab').forEach(t => {
    t.addEventListener('click', () => {
      if (document.activeElement === input) input.blur();
    });
  });

  // 페이지 가시성 변화 — 백그라운드 전환 시 blur
  document.addEventListener('visibilitychange', () => {
    if (document.hidden && document.activeElement === input) input.blur();
  });
})();

/* ═══════════════════════════════════════════════════════
   [단계 F] 설정 탭 — WiFi AP 설정 관리
   ═══════════════════════════════════════════════════════ */
(function() {
  // ── 공용 헬퍼 ──────────────────────────────────────────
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

  // ── 상태 보관 ──────────────────────────────────────────
  let currentConfig = null;  // 서버에서 로드된 WiFi 설정

  // ── 설정 로드 & 렌더 ───────────────────────────────────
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

    // Password (마스킹만)
    document.getElementById('wifi-pw-display').textContent = '•'.repeat(Math.max(cfg.pw_len, 8));
    document.getElementById('wifi-pw-len').textContent = cfg.pw_len + ' 자';

    // Channel
    document.getElementById('wifi-channel-display').textContent = cfg.channel;

    // Stealth
    const statusEl = document.getElementById('wifi-stealth-status');
    if (cfg.hidden) {
      statusEl.textContent = '● ON (스텔스)';
      statusEl.className = 'stealth-status on';
      document.getElementById('wifi-stealth-btn').textContent = '비활성화';
    } else {
      statusEl.textContent = '○ OFF (표시됨)';
      statusEl.className = 'stealth-status off';
      document.getElementById('wifi-stealth-btn').textContent = '스텔스 ON';
    }

    // Reset 확인 영역에 기본값 표시
    document.getElementById('wifi-reset-default').textContent = cfg.default_ssid;

    // Stealth 확인 영역에 현재 SSID 표시
    document.getElementById('wifi-stealth-ssid').textContent = cfg.ssid;
  }

  // ── 편집 모드 토글 헬퍼 ─────────────────────────────────
  function showEdit(viewId, editId, focusInputId) {
    document.querySelector(`[data-field="${viewId}"]`)?.style.setProperty('display', 'none');
    document.getElementById(editId).style.display = 'block';
    if (focusInputId) {
      const el = document.getElementById(focusInputId);
      if (el) {
        el.value = (viewId === 'ssid-view') ? currentConfig.ssid : '';
        // 사용자가 탭하기 전까지 포커스 안 잡음 (iOS 대응)
      }
    }
  }
  function hideEdit(viewId, editId) {
    document.querySelector(`[data-field="${viewId}"]`)?.style.setProperty('display', '');
    document.getElementById(editId).style.display = 'none';
  }

  // ── SSID 편집 ──────────────────────────────────────────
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
      showMsg(msgEl, 'SSID를 입력하세요', 'err', 3000);
      return;
    }
    if (newSsid === currentConfig.ssid) {
      showMsg(msgEl, '변경사항 없음', 'info', 2000);
      hideEdit('ssid-view', 'wifi-ssid-edit');
      return;
    }
    try {
      const j = await postJson('/api/wifi/config', { ssid: newSsid });
      if (j.ok) {
        showMsg(msgEl,
                `✓ SSID 변경됨. ${j.reboot_in_sec}초 후 재부팅... 새 SSID로 재접속 필요`,
                'info');
      } else {
        showMsg(msgEl, '실패: ' + (j.error || 'unknown'), 'err', 4000);
      }
    } catch (e) {
      showMsg(msgEl, '네트워크 오류', 'err', 3000);
    }
  });

  // ── 비밀번호 편집 (이중 입력) ─────────────────────────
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
      showMsg(msgEl, 'WPA2 비밀번호는 최소 8자', 'err', 3000);
      return;
    }
    if (pw1.length > 63) {
      showMsg(msgEl, '비밀번호는 최대 63자', 'err', 3000);
      return;
    }
    if (pw1 !== pw2) {
      showMsg(msgEl, '두 비밀번호가 일치하지 않습니다', 'err', 3000);
      return;
    }
    try {
      const j = await postJson('/api/wifi/config', { password: pw1 });
      if (j.ok) {
        showMsg(document.getElementById('wifi-main-msg'),
                `✓ 비밀번호 변경됨. ${j.reboot_in_sec}초 후 재부팅... 새 비밀번호로 재접속 필요`,
                'info');
        hideEdit('pw-view', 'wifi-pw-edit');
      } else {
        showMsg(msgEl, '실패: ' + (j.error || 'unknown'), 'err', 4000);
      }
    } catch (e) {
      showMsg(msgEl, '네트워크 오류', 'err', 3000);
    }
  });

  // ── 채널 편집 ──────────────────────────────────────────
  // 채널 버튼 1~13 동적 생성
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
    // 현재 채널을 active로 표시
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
      showMsg(msgEl, '변경사항 없음', 'info', 2000);
      document.getElementById('wifi-channel-edit').style.display = 'none';
      return;
    }
    try {
      const j = await postJson('/api/wifi/config', { channel: pendingChannel });
      if (j.ok) {
        showMsg(msgEl, `✓ 채널 ${pendingChannel} 적용. ${j.reboot_in_sec}초 후 재부팅...`, 'info');
      } else {
        showMsg(msgEl, '실패: ' + (j.error || 'unknown'), 'err', 4000);
      }
    } catch (e) {
      showMsg(msgEl, '네트워크 오류', 'err', 3000);
    }
  });

  // ── 스텔스 모드 토글 ───────────────────────────────────
  const stealthBtn     = document.getElementById('wifi-stealth-btn');
  const stealthConfirm = document.getElementById('wifi-stealth-confirm');
  const stealthMsg     = document.getElementById('wifi-stealth-msg');

  stealthBtn.addEventListener('click', async () => {
    if (!currentConfig) return;
    if (currentConfig.hidden) {
      // 이미 ON — OFF로 바꾸는 건 확인 불필요 (복구 방향)
      try {
        const j = await postJson('/api/wifi/stealth', { enable: 0 });
        if (j.ok) {
          showMsg(stealthMsg, `✓ 스텔스 OFF. ${j.reboot_in_sec}초 후 재부팅...`, 'info');
        } else {
          showMsg(stealthMsg, '실패: ' + (j.error || 'unknown'), 'err', 3000);
        }
      } catch (e) {
        showMsg(stealthMsg, '네트워크 오류', 'err', 3000);
      }
    } else {
      // OFF → ON: 확인 영역 인라인 확장 (§2.1 패턴)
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
                  `✓ 스텔스 ON. ${j.reboot_in_sec}초 후 재부팅... SSID를 기억하세요!`,
                  'info');
        } else {
          showMsg(stealthMsg, '실패: ' + (j.error || 'unknown'), 'err', 4000);
          btn.disabled = false;
        }
      } catch (e) {
        showMsg(stealthMsg, '네트워크 오류', 'err', 3000);
        btn.disabled = false;
      }
    }
  });

  // ── WiFi 초기화 ────────────────────────────────────────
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
                  `✓ WiFi 초기화됨. ${j.reboot_in_sec}초 후 재부팅... 공장 SSID로 재접속`,
                  'info');
        } else {
          showMsg(resetMsg, '실패: ' + (j.error || 'unknown'), 'err', 4000);
          btn.disabled = false;
        }
      } catch (e) {
        showMsg(resetMsg, '네트워크 오류', 'err', 3000);
        btn.disabled = false;
      }
    }
  });

  // ── 탭 진입 시 자동 로드 ────────────────────────────────
  document.querySelectorAll('.tab').forEach(t => {
    t.addEventListener('click', () => {
      if (t.dataset.tab === 'settings') loadConfig();
    });
  });
  // 초기 탭이 설정이면 바로 로드
  if (document.querySelector('.tab.active')?.dataset.tab === 'settings') {
    loadConfig();
  }
})();
</script>
</body>
</html>
)rawliteral";
