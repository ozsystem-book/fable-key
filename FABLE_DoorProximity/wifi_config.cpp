/*
 * ============================================================
 *  FABLE Door Proximity
 *  wifi_config.cpp — WiFi AP 설정 관리 구현
 *
 *  [UTF-8 검증 참고]
 *    SSID에 한글을 허용하므로 멀티바이트 검증이 필요.
 *    완전한 UTF-8 validator는 복잡하지만, 우리는 "제어문자만 금지"
 *    규칙이므로 단순 체크로 충분:
 *    - 각 바이트를 훑으며 0x00~0x1F와 0x7F만 거부
 *    - 그 외 0x80 이상 바이트는 UTF-8 멀티바이트 시퀀스로 간주 허용
 *    - WiFi SoftAP 구현이 잘못된 UTF-8을 알아서 거절함
 *
 *  [기본 SSID 생성 — BLE 이름과 식별자 통일]
 *    중요: `WiFi.macAddress()` 를 쓰면 안 됨.
 *    ESP32-S3는 인터페이스마다 MAC이 다름:
 *      - Base MAC (efuse)       = BT/BLE MAC
 *      - WiFi STA MAC           = Base와 동일
 *      - WiFi AP MAC            = Base + offset (첫 바이트 다름)
 *      - WiFi.macAddress() 반환 = 모드에 따라 AP MAC이 될 수 있음
 *
 *    BLE 이름은 `utils_make_device_name()`에서 `ESP.getEfuseMac()`
 *    (= BT MAC) 기반으로 `FABLE-XXXXXXXX-KEY`를 생성.
 *    WiFi SSID도 사용자 식별성을 위해 "같은 기기는 같은 8자리 식별자"
 *    이어야 하므로 `utils_make_device_name()`을 호출 후 "-KEY" 접미사만
 *    제거. 이러면 BLE 이름 `FABLE-4189E2E0-KEY`와 WiFi SSID
 *    `FABLE-4189E2E0`가 동일 기기임을 사용자가 한눈에 인식 가능.
 * ============================================================
 */
#include "wifi_config.h"
#include "config.h"
#include "utils.h"           // utils_make_device_name() 재사용
#include <Preferences.h>
#include <WiFi.h>

// ── 모듈 내부 상태 ─────────────────────────────────────────
static WifiConfig s_cfg;


// ═══════════════════════════════════════════════════════════
//  기본 SSID 생성 — BLE 이름과 동일 식별자 (BT MAC CRC32 기반)
// ═══════════════════════════════════════════════════════════
// `utils_make_device_name()` 이 만들어주는 `FABLE-XXXXXXXX-KEY` 에서
// "-KEY" 접미사만 떼어낸다. 이렇게 해야 BLE 이름과 WiFi SSID 의 8자리
// 식별자가 100% 일치하여 사용자가 같은 기기임을 한눈에 인식 가능.
void wifi_config_make_default_ssid(char* out, size_t out_size) {
    char ble_name[40];
    utils_make_device_name(ble_name, sizeof(ble_name));  // "FABLE-XXXXXXXX-KEY"

    // out에 복사
    strncpy(out, ble_name, out_size - 1);
    out[out_size - 1] = '\0';

    // 마지막 "-KEY" 제거 (strrchr로 마지막 '-' 찾음)
    char* dash = strrchr(out, '-');
    if (dash && strcmp(dash, "-KEY") == 0) {
        *dash = '\0';
    }
}


// ═══════════════════════════════════════════════════════════
//  유효성 검증
// ═══════════════════════════════════════════════════════════

bool wifi_config_validate_ssid(const char* s, const char** err_msg) {
    if (!s) {
        *err_msg = "SSID is null";
        return false;
    }
    size_t len = strnlen(s, WIFI_SSID_MAX + 2);
    if (len < WIFI_SSID_MIN) {
        *err_msg = "SSID too short (min 1 byte)";
        return false;
    }
    if (len > WIFI_SSID_MAX) {
        *err_msg = "SSID too long (max 32 bytes)";
        return false;
    }
    // 제어문자 금지 (0x00~0x1F, 0x7F). UTF-8 고바이트(0x80+)는 허용.
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c == 0x7F) {
            *err_msg = "SSID contains control character";
            return false;
        }
    }
    return true;
}

bool wifi_config_validate_password(const char* s, const char** err_msg) {
    if (!s) {
        *err_msg = "Password is null";
        return false;
    }
    size_t len = strnlen(s, WIFI_PW_MAX + 2);
    if (len < WIFI_PW_MIN) {
        *err_msg = "Password too short (WPA2 requires min 8 chars)";
        return false;
    }
    if (len > WIFI_PW_MAX) {
        *err_msg = "Password too long (WPA2 max 63 chars)";
        return false;
    }
    // WPA2는 ASCII 0x20~0x7E 권장. UTF-8은 불안정하므로 영숫자+기호만
    // 허용. 한글 비밀번호는 일부 클라이언트에서 접속 안 됨.
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x20 || c > 0x7E) {
            *err_msg = "Password must be ASCII only (no Korean/emoji)";
            return false;
        }
    }
    return true;
}

bool wifi_config_validate_channel(int ch, const char** err_msg) {
    if (ch < WIFI_CH_MIN || ch > WIFI_CH_MAX) {
        *err_msg = "Channel must be 1~13";
        return false;
    }
    return true;
}


// ═══════════════════════════════════════════════════════════
//  초기화 (NVS 로드 또는 기본값 저장)
// ═══════════════════════════════════════════════════════════
//
// [첫 부팅 감지]
//   Preferences.isKey(NVS_KEY_WIFI_SSID) 로 SSID 키 존재 여부 확인.
//   없으면 기본값 생성 + 저장, 있으면 그 값 그대로 로드.
void wifi_config_init() {
    Preferences p;
    bool opened = p.begin(NVS_NS_WIFI, false);  // read-write
    if (!opened) {
        // NVS 접근 실패 — 드물지만 발생 시 메모리 기본값으로 돌아감
        DBGE("[WIFI_CFG] NVS open failed, using defaults\n");
        wifi_config_make_default_ssid(s_cfg.ssid, sizeof(s_cfg.ssid));
        strncpy(s_cfg.password, "1234567890", sizeof(s_cfg.password));
        s_cfg.channel = 6;
        s_cfg.hidden  = 0;
        return;
    }

    // SSID: 기본값은 MAC CRC32 기반으로 매번 동일하게 생성 가능
    char default_ssid[WIFI_SSID_MAX + 1];
    wifi_config_make_default_ssid(default_ssid, sizeof(default_ssid));

    if (p.isKey(NVS_KEY_WIFI_SSID)) {
        String stored = p.getString(NVS_KEY_WIFI_SSID, default_ssid);
        strncpy(s_cfg.ssid, stored.c_str(), sizeof(s_cfg.ssid) - 1);
        s_cfg.ssid[sizeof(s_cfg.ssid) - 1] = '\0';
    } else {
        // 첫 부팅 — 기본값 저장
        strncpy(s_cfg.ssid, default_ssid, sizeof(s_cfg.ssid) - 1);
        s_cfg.ssid[sizeof(s_cfg.ssid) - 1] = '\0';
        p.putString(NVS_KEY_WIFI_SSID, s_cfg.ssid);
        DBGE("[WIFI_CFG] First boot: SSID=%s saved\n", s_cfg.ssid);
    }

    // Password
    if (p.isKey(NVS_KEY_WIFI_PW)) {
        String stored = p.getString(NVS_KEY_WIFI_PW, "1234567890");
        strncpy(s_cfg.password, stored.c_str(), sizeof(s_cfg.password) - 1);
        s_cfg.password[sizeof(s_cfg.password) - 1] = '\0';
    } else {
        strncpy(s_cfg.password, "1234567890", sizeof(s_cfg.password) - 1);
        s_cfg.password[sizeof(s_cfg.password) - 1] = '\0';
        p.putString(NVS_KEY_WIFI_PW, s_cfg.password);
    }

    // Channel
    if (p.isKey(NVS_KEY_WIFI_CH)) {
        s_cfg.channel = (uint8_t)p.getUChar(NVS_KEY_WIFI_CH, 6);
    } else {
        s_cfg.channel = 6;
        p.putUChar(NVS_KEY_WIFI_CH, s_cfg.channel);
    }
    if (s_cfg.channel < WIFI_CH_MIN || s_cfg.channel > WIFI_CH_MAX) {
        // 저장된 값이 범위 벗어났으면 안전한 기본값으로 보정
        s_cfg.channel = 6;
    }

    // Hidden
    if (p.isKey(NVS_KEY_WIFI_HIDE)) {
        s_cfg.hidden = (uint8_t)p.getUChar(NVS_KEY_WIFI_HIDE, 0);
    } else {
        s_cfg.hidden = 0;
        p.putUChar(NVS_KEY_WIFI_HIDE, s_cfg.hidden);
    }
    if (s_cfg.hidden > 1) s_cfg.hidden = 0;

    p.end();

    DBGE("[WIFI_CFG] Loaded: ssid=%s ch=%u hidden=%u pw_len=%u\n",
         s_cfg.ssid, s_cfg.channel, s_cfg.hidden,
         (unsigned)strlen(s_cfg.password));
}


// ═══════════════════════════════════════════════════════════
//  조회 / 저장 / 리셋
// ═══════════════════════════════════════════════════════════

WifiConfig wifi_config_get() {
    return s_cfg;  // 구조체 복사 반환 (약 100바이트, 부담 없음)
}

bool wifi_config_save(const WifiConfig& cfg) {
    const char* err = nullptr;

    // 유효성 검증
    if (!wifi_config_validate_ssid(cfg.ssid, &err)) {
        DBGE("[WIFI_CFG] save failed: %s\n", err);
        return false;
    }
    if (!wifi_config_validate_password(cfg.password, &err)) {
        DBGE("[WIFI_CFG] save failed: %s\n", err);
        return false;
    }
    if (!wifi_config_validate_channel(cfg.channel, &err)) {
        DBGE("[WIFI_CFG] save failed: %s\n", err);
        return false;
    }
    if (cfg.hidden > 1) {
        DBGE("[WIFI_CFG] save failed: hidden flag invalid\n");
        return false;
    }

    // NVS 저장
    Preferences p;
    if (!p.begin(NVS_NS_WIFI, false)) {
        DBGE("[WIFI_CFG] NVS open failed on save\n");
        return false;
    }
    p.putString(NVS_KEY_WIFI_SSID, cfg.ssid);
    p.putString(NVS_KEY_WIFI_PW,   cfg.password);
    p.putUChar (NVS_KEY_WIFI_CH,   cfg.channel);
    p.putUChar (NVS_KEY_WIFI_HIDE, cfg.hidden);
    p.end();

    // 메모리 캐시 갱신 (재부팅 전까지 AP 동작은 기존 값이지만
    // 조회 API는 새 값 반환해야 UI 일관성 유지)
    s_cfg = cfg;

    DBGE("[WIFI_CFG] saved: ssid=%s ch=%u hidden=%u\n",
         cfg.ssid, cfg.channel, cfg.hidden);
    return true;
}

void wifi_config_reset() {
    // fable_wifi 네임스페이스 전체 삭제
    // 재부팅 후 wifi_config_init()가 첫 부팅으로 인식하여 기본값 저장.
    Preferences p;
    if (p.begin(NVS_NS_WIFI, false)) {
        p.clear();
        p.end();
        DBGE("[WIFI_CFG] NVS cleared — defaults will be restored on next boot\n");
    }
}
