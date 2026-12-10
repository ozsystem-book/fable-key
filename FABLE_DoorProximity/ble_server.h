#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  ble_server.h — BLE GATT Server (HID Keyboard + HRS 위장)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 모듈의 역할]
 *    ble_scanner 가 BLE Central (관찰자) 역할이라면 이 모듈은 BLE
 *    Peripheral (피연결자) 역할을 합니다. iPhone / Apple Watch 의
 *    "BT 설정 메뉴" 에서 이 기기를 탭해 연결할 수 있게 광고하고,
 *    연결이 들어오면 Just Works 페어링을 수행해 IRK 를 교환합니다.
 *
 *  [왜 HID Keyboard + Heart Rate Service 를 동시에?]
 *    iPhone BT 설정은 HID / 오디오 등 사용자가 쓸만한 프로파일만 선별
 *    표시합니다. HID Keyboard (UUID 0x1812) 는 iPhone 이 확실히
 *    "탭해서 연결 가능한 기기" 로 인식하는 확실한 선택.
 *
 *    반면 Apple Watch 의 설정 메뉴는 일반 HID 를 보여주지 않고
 *    "Health Devices" 섹션만 노출합니다. 여기에 나타나려면 Heart
 *    Rate Service (UUID 0x180D) 로 광고해야 합니다.
 *
 *    → 페어링 모드에서는 두 서비스를 동시에 광고하고, Appearance 를
 *      500 ms 마다 HID ⇄ HRS 로 토글합니다. 이 "플립 광고" 기법으로
 *      iPhone 과 Apple Watch 양쪽 메뉴에 동시에 나타납니다.
 *
 *  [광고 정책]
 *    - 평상시 (Normal)   : 광고 OFF → 기기 은폐
 *    - 페어링 (Pairing)  : 20~30 ms fast adv + Appearance 500 ms 교차
 *    - 페어링 타임아웃   : 60초 → 자동 재부팅
 *
 *  [장치 이름]
 *    항상 "FABLE-XXXXXXXX-KEY" (8자리 XXXXXXXX = BT MAC 의 CRC32).
 *    "-KEY" 접미사가 HID Keyboard 임을 명시합니다.
 *    이름은 Scan Response 에만 포함 (Adv Data 의 31 bytes 를 UUID 에게 양보).
 *
 *  [페어링 진입 경로 — 3 가지 모두 동일 함수로 수렴]
 *    물리 학습키 / USB CLI / 웹 UI "페어링 시작" 버튼 — 세 경로 모두
 *    ble_server_start_pairing() 으로 수렴합니다. 즉 모든 진입 경로에서
 *    동일한 FSM 전이가 일어나며, 로그 메시지도 통일됩니다.
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include <NimBLEDevice.h>
#include "config.h"


// ═══════════════════════════════════════════════════════════
//  HID UUID (Bluetooth SIG 표준 UUID)
// ═══════════════════════════════════════════════════════════
// Human Interface Device 서비스 및 Characteristic UUID.
// 이 값들은 Bluetooth SIG에서 지정한 고정 16-bit UUID.
#define HID_SVC_UUID        ((uint16_t)0x1812)   // HID Service
#define HID_INFO_UUID       ((uint16_t)0x2A4A)   // HID Information
#define HID_CTRL_UUID       ((uint16_t)0x2A4C)   // HID Control Point
#define HID_REPORT_MAP_UUID ((uint16_t)0x2A4B)   // Report Map (Descriptor)
#define HID_REPORT_UUID     ((uint16_t)0x2A4D)   // Report (실제 입력 데이터)


// ═══════════════════════════════════════════════════════════
//  HRS UUID (Apple Watch "Health Devices" 카테고리 노출용)
// ═══════════════════════════════════════════════════════════
// Heart Rate Service — 페어링 모드 동안만 광고에 포함시켜
// Apple Watch의 블루투스 설정 "Health Devices" 섹션에 이 기기를 노출.
// GATT 서비스 자체는 상주하지만 notify는 절대 보내지 않음
// → Watch의 건강 앱은 "데이터 없는 기기"로만 인식하여 기록하지 않음.
#define HRS_SVC_UUID        ((uint16_t)0x180D)   // Heart Rate Service
#define HRS_MEAS_UUID       ((uint16_t)0x2A37)   // Heart Rate Measurement


// ═══════════════════════════════════════════════════════════
//  Appearance (페어링 모드 교차 광고용)
// ═══════════════════════════════════════════════════════════
// Appearance는 광고 한 패킷에 하나만 실을 수 있음.
// 페어링 모드에서 500ms마다 토글하여 iPhone / Apple Watch 양쪽이
// 각자 선호하는 카테고리에서 이 기기를 발견하도록 함.
//   - iPhone      : 0x03C1 → "Keyboards & Pointers" 에 표시
//   - Apple Watch : 0x0340 → "Health Devices" 에 표시
#define APPEARANCE_HID_KBD  0x03C1               // HID Keyboard
#define APPEARANCE_HRS_GEN  0x0340               // Generic Heart Rate Sensor


// ═══════════════════════════════════════════════════════════
//  외부 참조 상태
// ═══════════════════════════════════════════════════════════
extern bool g_device_connected;   // 현재 BT 연결 중인지 (ble_scanner, serial_cli에서 참조)
extern bool g_pairing_mode;       // 페어링 모드 진행 중 (60초 제한)
extern int  g_connected_rssi;     // 연결된 기기의 RSSI (미사용, 향후 확장용)


// ═══════════════════════════════════════════════════════════
//  API
// ═══════════════════════════════════════════════════════════

// 초기화 (setup에서 한 번 호출)
// dev_name: "FABLE-XXXXXXXX-KEY" (utils_make_device_name으로 생성)
void server_init(const char* dev_name);

// 광고 시작/중지 (모드 진입 시 사용)
void server_start_advertising();
void server_stop_advertising();

// 페어링 모드 진입
// true 전달 시: fast adv 시작 + g_pairing_mode = true
// (학습키 짧게 누름 또는 CLI `pr` 명령에서 호출)
void server_set_pairing_mode(bool enable);

// 광고 파라미터 전환
// fast_adv=true  → Pairing Mode (20~30ms, 빠른 발견)
// fast_adv=false → Normal Mode   (100~200ms, 저전력)
void server_set_pairing_adv(bool fast_adv);

// 메인 loop에서 매번 호출 (콜백에서 예약된 작업 수행)
// 구현: disconnect/재부팅 예약 처리
void server_task();

// 현재 연결 강제 해제 (CLI 또는 내부 사용)
void server_disconnect();
