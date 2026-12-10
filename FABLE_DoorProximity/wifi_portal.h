#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  wifi_portal.h — WiFi AP + Captive Portal 모듈
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 모듈의 역할]
 *    BLE Passive Scan 이 동작 중인 상태에서 WiFi AP 를 상시 운영하고,
 *    Captive Portal 로 브라우저가 자동 팝업되게 하여 폰으로 기기 설정
 *    을 할 수 있게 합니다. DNS Hijacking + HTTP 80 포트 + 내부 웹 UI
 *    의 조합.
 *
 *  [설계 원칙]
 *    - 다른 모듈에 최소 침습 : .ino 에서 init/loop 호출 한 줄씩만 추가
 *    - WiFi 이벤트는 비동기 — loop 에서 HTTP/DNS 요청을 폴링
 *    - SSID 는 BLE 이름과 동일 CRC32 식별자를 공유 → "FABLE-XXXXXXXX"
 *
 *  [네트워크 스펙]
 *    - Mode      : WIFI_AP (Soft-AP, Station 모드 OFF)
 *    - SSID      : FABLE-<MAC CRC32 8자리>
 *    - Password  : 1234567890 (WPA2-PSK, 10자리 — NVS 에서 변경 가능)
 *    - IP        : 192.168.4.1 (ESP32 기본 AP IP)
 *    - DNS       : Captive Portal 용 DNS 서버 (모든 도메인 → 192.168.4.1)
 *    - HTTP Port : 80
 *
 *  [Captive Portal 동작 원리]
 *    폰이 WiFi 에 연결하면 OS 가 자동으로 http://captive.apple.com /
 *    http://connectivitycheck.gstatic.com 같은 URL 에 접속하여 인터넷
 *    여부를 확인합니다. 이때 DNS 를 하이재킹하여 모든 응답을
 *    192.168.4.1 로 돌려보내면 폰이 "로그인 페이지" 로 인식하여 브라우저
 *    가 자동 팝업됩니다. iPhone 과 Android 모두 동일하게 동작.
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>

// ═══════════════════════════════════════════════════════════
//  공개 API
// ═══════════════════════════════════════════════════════════

// WiFi AP + DNS + HTTP 서버 초기화. setup() 에서 한 번만 호출.
// BLE 초기화보다 먼저 호출하는 것을 권장 (coex 스케줄러가 WiFi 를
// 먼저 인지하고 BLE 듀티를 양보하도록).
void wifi_portal_init();

// HTTP 요청 + DNS 요청 처리. loop() 에서 매 순회 호출.
// 블로킹 없음 (내부적으로 handleClient() / processNextRequest() 폴링).
void wifi_portal_task();

// 현재 접속된 클라이언트 수 (0 ~ 최대 4).
uint8_t wifi_portal_client_count();
