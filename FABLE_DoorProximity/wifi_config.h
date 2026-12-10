#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  wifi_config.h — WiFi AP 설정 관리
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 모듈의 역할]
 *    WiFi AP 의 SSID, 비밀번호, 채널, 스텔스 여부를 NVS 에 영속 저장
 *    하고 런타임에 조회/변경할 수 있게 합니다. 사용자가 웹 UI 나 USB
 *    CLI 에서 바꾼 값이 재부팅 후에도 유지되도록 하는 것이 임무.
 *
 *  [NVS 네임스페이스 분리 이유]
 *    "fable_dp"   — BLE 기기 목록, 도어 설정
 *    "fable_wifi" — WiFi AP 설정 (이 모듈이 관리)
 *
 *    이렇게 분리하면 2단계 Factory Reset 이 가능합니다:
 *      - BLE 만 초기화 : fable_dp 삭제 + NimBLE bonds 삭제, WiFi 유지
 *      - 완전 초기화   : 모든 네임스페이스 삭제
 *    "공유기 모델" 의 철학 — 사용자가 한 번 설정한 네트워크 정보는
 *    공장 초기화 전에는 유지된다는 기대에 부합합니다.
 *
 *  [기본값]
 *    SSID     = "FABLE-<MAC CRC32 8자리>" (예: FABLE-4189E2E0)
 *    Password = "1234567890"
 *    Channel  = 6
 *    Hidden   = false
 *
 *    첫 부팅 시 NVS 가 비어있으면 이 기본값으로 자동 초기화 + 저장.
 *    사용자가 변경한 후에는 계속 그 값 유지 (공유기 모델).
 *
 *  [경계 검증]
 *    - SSID     : 1~32 bytes (WiFi 표준), UTF-8 유효, 제어문자 금지
 *    - Password : 8~63 bytes (WPA2-PSK 표준)
 *    - Channel  : 1~13 (대한민국 기준)
 *    - Hidden   : 0 또는 1
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>

// NVS 키
#define NVS_NS_WIFI         "fable_wifi"
#define NVS_KEY_WIFI_SSID   "ssid"
#define NVS_KEY_WIFI_PW     "password"
#define NVS_KEY_WIFI_CH     "channel"
#define NVS_KEY_WIFI_HIDE   "hidden"

// 경계 상수
#define WIFI_SSID_MIN        1
#define WIFI_SSID_MAX        32
#define WIFI_PW_MIN          8
#define WIFI_PW_MAX          63
#define WIFI_CH_MIN          1
#define WIFI_CH_MAX          13


// ═══════════════════════════════════════════════════════════
//  WiFi 설정 구조체
// ═══════════════════════════════════════════════════════════
// 각 필드는 NVS에서 로드되며, 웹/CLI에서 변경 시 즉시 NVS에 반영.
// 실제 AP 동작에 반영되려면 재부팅 필요 (WiFi.softAP는 런타임 변경
// 불가한 파라미터가 있음).
struct WifiConfig {
    char     ssid[WIFI_SSID_MAX + 1];   // null 종료 포함
    char     password[WIFI_PW_MAX + 1]; // null 종료 포함
    uint8_t  channel;                    // 1~13
    uint8_t  hidden;                     // 0=visible, 1=stealth
};


// ═══════════════════════════════════════════════════════════
//  공개 API
// ═══════════════════════════════════════════════════════════

// 초기화: NVS에서 설정 로드. 첫 부팅이면 기본값 저장.
// setup()의 WiFi 시작 직전에 호출되어야 함.
// wifi_portal_init() 내부에서 이미 이 함수를 호출하므로
// .ino에서 별도 호출 불필요.
void wifi_config_init();

// 현재 메모리에 로드된 설정 반환 (복사).
// NVS 재조회 없이 RAM에서 반환 → 빠름.
WifiConfig wifi_config_get();

// 설정 전체 저장 (유효성 검증 포함).
// 반환: true = 저장 성공, false = 유효성 실패
//   (필드별 검증은 wifi_config_validate_* 로 먼저 확인 권장)
bool wifi_config_save(const WifiConfig& cfg);

// NVS 삭제 → 재부팅 시 기본값으로 복원
void wifi_config_reset();

// ── 필드별 유효성 검증 (웹 API 응답 에러 메시지 용) ─────────
bool wifi_config_validate_ssid(const char* s, const char** err_msg);
bool wifi_config_validate_password(const char* s, const char** err_msg);
bool wifi_config_validate_channel(int ch, const char** err_msg);

// ── 기본값 생성 (MAC CRC32 기반) ───────────────────────────
// 같은 하드웨어는 항상 같은 기본 SSID를 생성 → 예측 가능.
void wifi_config_make_default_ssid(char* out, size_t out_size);
