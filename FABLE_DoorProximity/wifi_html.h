#pragma once
/*
 * ============================================================
 *  FABLE Door Proximity
 *  wifi_html.h — HTML/CSS/JS 상수 (Phase 2 단계 A)
 *
 *  [이 파일의 역할]
 *    Captive Portal 웹 페이지의 HTML/CSS/JS를 Flash(PROGMEM)에
 *    상주시키는 거대 문자열 상수 보관소. RAM 소비 0.
 *
 *  [왜 .h에 두는가]
 *    R"rawliteral(...)" 문자열이 2000줄 넘게 커질 예정이라
 *    wifi_portal.cpp에 같이 있으면 핸들러 코드가 묻힘.
 *    분리하면 디자이너/퍼블리셔가 이 파일만 봐도 됨.
 *
 *  [수정 방식]
 *    이 파일의 HTML을 수정할 때는 아래 규칙 준수:
 *      1. CSS 변수(--*)로 모든 색상 관리 — 테마 전환 위해 필수
 *      2. alert(), confirm(), prompt() 사용 금지 — Captive Portal 차단
 *      3. 오버레이/모달/토스트 금지 — §2.1 UX 원칙
 *      4. 모든 상호작용은 인라인 확장/편집/지역 메시지만
 *
 *  [Phase 2 단계별 변경 추적]
 *    A: 탭 구조 + 다크/라이트 테마 + 상태 탭 (현재)
 *    B: 기기 관리 탭 추가
 *    C: 도어 제어 + 시스템 설정 탭
 *    D: 로그 탭 (SSE)
 *    E: CLI 반향
 *    F: WiFi 설정 (스텔스/SSID/PW)
 * ============================================================
 */
#include <Arduino.h>

// Flash에 상주하는 HTML 페이지 전체
// wifi_portal.cpp의 handle_root()에서 send_P()로 전송
extern const char HTML_PAGE[] PROGMEM;
