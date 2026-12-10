#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  device_registry.h — NVS 기반 기기 등록소
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 모듈의 역할]
 *    최대 MAX_DEVICE_NUM (기본 30개) 의 iPhone / Apple Watch 를
 *    슬롯 배열로 관리합니다. 각 슬롯에는 IRK, Identity Address,
 *    RSSI 임계값, 사용자 레이블이 저장되어 전원이 꺼져도 유지됩니다.
 *
 *  [NVS vs EEPROM]
 *    ESP32 시리즈는 전용 EEPROM 이 없고 대신 NVS (Non-Volatile Storage)
 *    를 사용합니다. NVS 는 Flash 파티션 위에 구축된 키-값 저장소로:
 *      - Wear leveling (Flash 셀 수명 자동 관리)
 *      - 키 기반 접근 (주소 계산 불필요)
 *      - 원자적 쓰기 (전원 차단에도 일관성 보장)
 *    이 모듈은 Arduino 의 Preferences API 로 NVS 를 감싸 사용합니다.
 *
 *  [NVS 네임스페이스 분리]
 *    이 모듈은 "fable_dp" 네임스페이스 (config.h 의 NVS_NAMESPACE) 만 씁니다.
 *    WiFi 설정은 별도의 "fable_wifi" 네임스페이스 (wifi_config 모듈) 에
 *    저장되어 BLE 와 WiFi 를 독립적으로 초기화할 수 있습니다 —
 *    이것이 2단계 Factory Reset 의 핵심 설계.
 *      - BLE 만 초기화 : fable_dp 영역만 삭제, WiFi 보존
 *      - 완전 초기화   : fable_dp + fable_wifi 둘 다 삭제
 *
 *  [자료구조 이중화]
 *    두 배열을 병렬로 관리합니다:
 *      g_devices[] : NVS 영속 데이터 (IRK, label, threshold, ...)
 *      g_states[]  : 런타임 RAM 상태 (near 플래그, weak 카운터, ...)
 *    재부팅 시 states 는 0 으로 초기화되므로 "미감지" 에서 다시 시작.
 *
 *  [슬롯 할당 전략]
 *    1. 같은 IRK 가 이미 있으면 그 슬롯 반환 (중복 등록 방지)
 *    2. 빈 슬롯 (valid != 0xFF) 우선 사용, 낮은 번호부터
 *    3. 모두 꽉 차면 Ring Buffer 로 g_rpos 위치에 덮어쓰기
 *    → 자주 쓰는 기기는 남아있고 오래 안 쓴 기기가 밀려나는 자연스러운 교체
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include <Preferences.h>
#include "config.h"


// ═══════════════════════════════════════════════════════════
//  기기 슬롯 구조체 — NVS 영속 데이터
// ═══════════════════════════════════════════════════════════
//
// 실측 sizeof(DeviceEntry) ≈ 64~80 bytes (컴파일러 패딩 포함).
// MAX_DEVICE_NUM (30) × DeviceEntry ≈ 2 KB → NVS 파티션 (24 KB) 여유 충분.
//
// [valid 필드가 uint8_t 인 이유]
//   NVS 포맷 직후의 Flash 상태는 모든 바이트가 0xFF 입니다.
//   "valid == 0xFF = 유효" 라고 정한 덕에, 수동 초기화 없이도 빈 슬롯을
//   자동 식별할 수 있습니다.
//   반대로 valid=0x00 은 의도적으로 지운 (delete) 슬롯을 의미.
struct DeviceEntry {
    uint8_t  valid;                 // 0xFF = 유효, 0x00 = 삭제됨 (빈 슬롯)
    uint8_t  irk[16];               // BLE Identity Resolving Key (페어링 시 iPhone 에서 수신)
    uint8_t  id_addr[6];            // Identity Address (IRK 로 resolve 된 실제 MAC)
    int8_t   rssi_threshold;        // Near 판정 임계값 (dBm, 보통 -50 ~ -80)
                                    //   0 = 아직 학습 안 됨 → 다음 스캔에서 자동 학습
    uint32_t last_trigger_ts;       // 마지막 오픈 uptime (초) — 현재 미사용, 향후 확장용
    char     label[LABEL_MAX];      // 사용자 친화적 이름 (예: "Aaron 의 iPhone")
};


// ═══════════════════════════════════════════════════════════
//  런타임 상태 — RAM 전용 (NVS 저장 없음)
// ═══════════════════════════════════════════════════════════
//
// 재부팅 시 전부 0 으로 시작. 즉 전원을 넣는 순간에는 모든 기기가
// "미감지" 상태이고, 다음 광고 수신부터 상태가 형성되기 시작.
struct DeviceState {
    bool     near;          // 현재 근접 상태 (Near/Far)
    uint8_t  weak_cnt;      // 연속 약신호 카운트 (WEAK_SIGNAL_CNT_MAX 도달 시 Far)
    uint32_t miss_timer;    // 스캔에서 안 보인 시간 (초) — MISS_TIMEOUT_SEC 초과 시 강제 Far
    uint32_t loss_timer;    // 장시간 근접 타이머 — LOSS_TIMEOUT_SEC 마다 재오픈 허용
    bool     scan_seen;     // 이번 스캔 주기에 광고를 받았는지 (miss_timer 리셋 용)
};


// ═══════════════════════════════════════════════════════════
//  전역 배열 — 다른 모듈에서 직접 접근
// ═══════════════════════════════════════════════════════════
//
// [왜 직접 노출하는가]
//   ble_scanner 는 스캔 주기마다 g_devices / g_states 를 빠르게 훑어야 합니다.
//   getter 함수를 거치면 호출 오버헤드가 무의미하게 누적됩니다.
//   대신 "수정은 반드시 이 모듈의 함수를 통해" 라는 규율로 NVS 동기화 보장.
//
// [수정 시 주의]
//   g_devices[i] 를 직접 변경한 뒤 putBytes() 호출을 잊으면 재부팅 시 사라집니다.
//   registry_update_rssi / set_label / delete 같은 전용 함수를 쓰세요.
extern DeviceEntry g_devices[MAX_DEVICE_NUM];
extern DeviceState g_states[MAX_DEVICE_NUM];
extern uint8_t     g_rpos;          // Ring buffer 다음 덮어쓸 위치
extern uint8_t     g_valid_count;   // 유효 슬롯 수 캐시 (매번 세지 않음)


// ═══════════════════════════════════════════════════════════
//  공개 API
// ═══════════════════════════════════════════════════════════

// 초기화 — NVS 에서 모든 슬롯 로드 + 매직 검증.
// setup() 에서 한 번 호출하며, 이후 다른 모듈은 g_devices[] 를 그대로 읽음.
// 매직이 불일치하면 (첫 부팅/버전업) NVS 를 포맷하고 매직만 새로 씀.
void     registry_init();

// 새 기기 저장 또는 기존 기기 업데이트.
//   - 같은 IRK 가 이미 있으면 그 슬롯 번호 반환 (재학습 허용)
//   - 없으면 빈 슬롯 or Ring Buffer 로 저장
//   - 저장 직후 NVS 즉시 기록 → 전원이 바로 끊겨도 유지
// 반환 : 저장된 슬롯 번호 (0~MAX_DEVICE_NUM-1)
uint8_t  registry_save_device(const uint8_t* irk, const uint8_t* id_addr);

// RSSI 임계값 갱신 (NVS 즉시 반영).
//   - rssi 0 이면 "재학습 대기" 로 마킹 (다음 스캔에서 평균 샘플 다시 수집)
//   - 플래시 수명을 위해 빈번한 호출은 피할 것
bool     registry_update_rssi(uint8_t idx, int8_t rssi);

// 사용자 레이블 갱신 (UTF-8 안전 잘림).
//   LABEL_MAX - 1 바이트를 넘으면 잘리되, UTF-8 중간 바이트에서 잘리지
//   않도록 자동 보정됩니다 (한글 깨짐 방지).
bool     registry_set_label(uint8_t idx, const char* label);

// 특정 슬롯을 "비어있음" 상태로 돌림. NVS 에도 valid=0 으로 기록.
bool     registry_delete(uint8_t idx);

// 전체 초기화 — NVS 전체 포맷 + NimBLE 본드 삭제 + 즉시 재부팅.
// 일반 delete 와의 차이 : 매직 넘버까지 사라지고 iPhone 측 "내 기기"
// 목록의 찌꺼기 본드 정보도 함께 제거됩니다.
//
// [주의] 이 함수는 리턴하지 않습니다 (utils_reboot 호출).
void     registry_delete_all();

// IRK 로 등록된 슬롯 검색. 선형 검색 (30개 규모는 해시 과함).
// 사용처 : 중복 등록 방지, 연결 시 기기 식별.
bool     registry_find_irk(const uint8_t* irk, uint8_t& idx);

// 전체 목록 디버그 출력. CLI `list` 는 serial_cli 에서 별도 포맷팅하므로
// 이 함수는 직접 진단용입니다.
void     registry_print_all();

// 유효 기기 개수 조회 (캐시된 g_valid_count 를 리턴).
uint8_t  registry_valid_count();

// 모든 슬롯의 scan_seen 플래그를 false 로 초기화.
// 매 스캔 주기 시작 직후 호출하여 "이번 주기에 본 기기" 를 추적.
void     registry_clear_scan_flags();
