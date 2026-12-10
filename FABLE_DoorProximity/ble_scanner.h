#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  ble_scanner.h — Passive BLE Scanner + IRK 기반 신원 해석
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 모듈이 책의 핵심]
 *    이 프로젝트의 가장 중요한 기능이 여기에 있습니다 —
 *    "iPhone 의 수시로 변하는 MAC 주소를 IRK 로 해석하여 기기 식별".
 *
 *  [배경 지식 — iPhone 의 RPA]
 *    iPhone 은 프라이버시 보호를 위해 약 15분마다 BLE 광고 주소
 *    (MAC) 를 바꿉니다. 이 주소를 RPA (Resolvable Private Address)
 *    라고 부르며 다음 형식을 가집니다:
 *
 *        [ prand (3 bytes) | hash (3 bytes) ]
 *
 *      - prand : 상위 2비트가 "01" 인 24 비트 랜덤 값
 *      - hash  : AES-128(IRK, prand) 결과의 하위 24 비트
 *
 *    즉 "이 iPhone 의 IRK 를 알고 있다" 면 hash 를 재계산하여 RPA 가
 *    그 iPhone 의 것인지 검증할 수 있습니다. IRK 를 모르는 공격자에게는
 *    어떤 RPA 도 그저 랜덤한 숫자로만 보입니다.
 *
 *  [우리의 전략 — Passive Scan]
 *    1. 스캔에서 들어오는 모든 광고의 주소 (RPA) 를 수신
 *    2. 각 RPA 에 대해 등록된 기기들의 IRK 로 RPA 를 재계산
 *    3. 일치하면 "이 RPA 는 슬롯 N번 기기의 것" 으로 식별
 *    4. 해당 기기의 RSSI 가 임계값 이상이면 Near 판정 → 도어 오픈
 *
 *  [Passive vs Active Scan]
 *    - Passive Scan : 들어오는 광고만 수신 (조용히 관찰)
 *    - Active Scan  : Scan Request 를 보내 Scan Response 요구
 *
 *    우리가 Passive 를 선택한 이유:
 *      - Scan Request 는 우리 MAC 을 송신하여 프라이버시 노출
 *      - iPhone 의 광고 RSSI 를 그대로 측정 (요청 왕복 지연 없이)
 *      - iPhone 측 배터리에도 전혀 부담을 주지 않음
 *
 *  [Role 분리]
 *    ble_scanner : BLE Central (주변 광고 관찰)
 *    ble_server  : BLE Peripheral (연결 수락)
 *    ESP32-S3 는 이 두 역할을 동시에 수행합니다 (Dual Role).
 *
 *  [WiFi Coex 와의 관계]
 *    이 프로젝트는 WiFi AP 를 상시 운영하므로 스캔 듀티를 30% 로 제한
 *    합니다 (SCAN_WINDOW=30ms / INTERVAL=100ms). iPhone 의 WPA2
 *    핸드셰이크에 BLE 가 대역을 양보하기 위함이며, 자세한 근거는
 *    config.h 의 SCAN_WINDOW 주석을 참조하세요. iPhone 광고 주기가
 *    충분히 촘촘하기 때문에 감지 지연은 체감되지 않습니다.
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include <NimBLEDevice.h>
#include "config.h"
#include "device_registry.h"


// ═══════════════════════════════════════════════════════════
//  스캐너 제어 API
// ═══════════════════════════════════════════════════════════
void scanner_init();      // 초기화 (NimBLE scan 시작)
void scanner_start();     // 스캔 재시작 (연결 해제 후 등)
void scanner_tick();      // 1초 주기 호출 (타이머, 로그)


// ═══════════════════════════════════════════════════════════
//  상태 조회 / 제어
// ═══════════════════════════════════════════════════════════
bool scanner_any_near();           // 근접 상태 기기 있는지
void scanner_clear_near();         // 모든 Near 초기화 (페어링 모드 진입 시)
void scanner_rssi_learn_reset();   // RSSI 학습 버퍼 전체 리셋


// ═══════════════════════════════════════════════════════════
//  RSSI 조회 (ble_server에서 참조)
// ═══════════════════════════════════════════════════════════
int8_t scanner_get_last_rssi();           // 마지막 본 RPA의 RSSI (참고용)
int8_t scanner_get_slot_rssi(uint8_t slot); // 특정 슬롯의 최근 RSSI


// ═══════════════════════════════════════════════════════════
//  RPA / IRK 검증 (ble_server에서 사용)
// ═══════════════════════════════════════════════════════════
// 특정 RPA가 주어진 IRK로부터 생성된 것인지 확인
// 사용처: 페어링 시 OTA 주소의 진위 검증
bool scanner_rpa_check(const uint8_t* addr_le, const uint8_t* irk);

// 최근 캐시된 RPA들 중 이 IRK와 매칭되는 것이 몇 개인지
// 사용처: 페어링 직후 "이 IRK가 진짜 최근 iPhone 광고에서 나온 것인가" 검증
int scanner_verify_irk_with_recent(const uint8_t* irk);


// ═══════════════════════════════════════════════════════════
//  고급 설정
// ═══════════════════════════════════════════════════════════
void scanner_set_duplicates(bool enable);  // 중복 광고 허용 on/off
bool scanner_get_duplicates();


// ═══════════════════════════════════════════════════════════
//  NimBLE 스택 내부 연동
// ═══════════════════════════════════════════════════════════
// ble_sm.c 패치로 페어링 시 자동으로 채워지는 peer의 IRK.
// 이 프로젝트는 NimBLE 라이브러리의 ble_sm.c에 약간의 패치를
// 가해서 peer_keys.irk가 생성되는 순간 이 전역에 복사되도록 함.
// (원본 NimBLE은 peer_keys를 내부에만 두고 외부에 노출하지 않음)
extern uint8_t g_nimble_peer_irk[16];
