/*
 * ============================================================
 *  FABLE Door Proximity
 *  wifi_portal.cpp — WiFi AP + Captive Portal 구현
 *
 *  [Phase 1] WiFi AP + BLE 동시 동작 + 단일 상태 페이지
 *  [Phase 2 단계 A] HTML을 wifi_html.cpp로 분리, 탭/테마 구조 추가
 *
 *  [이 파일의 구조]
 *    1. SSID 생성 (BLE 이름과 동일 CRC32 기반)
 *    2. HTTP 핸들러: "/" 단일 페이지, "/api/status" JSON, "/generate_204" 등
 *    3. DNS 하이재킹: 모든 도메인을 192.168.4.1로 응답 → Captive Portal 트리거
 *    4. setup/loop 공개 API
 *
 *  [관련 파일]
 *    - wifi_portal.h / .cpp : 본 파일 (네트워크 + API 로직)
 *    - wifi_html.h   / .cpp : HTML/CSS/JS 상수 (Phase 2 단계 A 이후)
 *
 *  [사용 라이브러리]
 *    전부 ESP32 Arduino Core 내장 (추가 설치 불필요)
 *      - WiFi.h       : Soft-AP 제어
 *      - WebServer.h  : 간단한 HTTP 서버
 *      - DNSServer.h  : Captive Portal용 DNS
 *
 *  [메모리 고려]
 *    WebServer는 요청이 들어올 때만 버퍼를 할당하므로 idle 시 작음.
 *    HTML은 PROGMEM의 R"rawliteral"로 Flash에 상주 (RAM 소비 0).
 *    JSON 응답은 snprintf로 스택 버퍼에 조립 (heap 할당 없음).
 * ============================================================
 */
#include "wifi_portal.h"
#include "wifi_html.h"   // [Phase 2 단계 A] HTML_PAGE 상수 분리
#include "config.h"
#include "utils.h"
#include "device_registry.h"  // [Phase 2 단계 B] 기기 관리 API
#include "door_ctrl.h"        // [Phase 2 단계 C] 도어 제어
#include "ble_server.h"       // [Phase 2 단계 C] g_pairing_mode, server_set_pairing_mode
#include "sys_state.h"        // [Phase 2 단계 C] sys_event / EVT_PAIRING_START
#include "log_sse.h"          // [Phase 2 단계 D] 웹 로그 뷰어 링 버퍼
#include "serial_cli.h"       // [Phase 2 단계 E] 웹 CLI 반향
#include "wifi_config.h"      // [Phase 2 단계 F] WiFi AP 설정 관리

#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <NimBLEDevice.h>     // [Phase 2 단계 B] deleteAllBonds() 용
#include <Preferences.h>      // [Phase 2 단계 C] NVS_KEY_TIMEOUT 저장


// ═══════════════════════════════════════════════════════════
//  모듈 내부 상태
// ═══════════════════════════════════════════════════════════
static WebServer  s_http(80);      // HTTP 서버 (포트 80)
static DNSServer  s_dns;           // DNS 서버 (포트 53)
static char       s_ssid[32] = {0}; // 생성된 SSID 저장 버퍼

// 상수
static const byte     DNS_PORT    = 53;
static const IPAddress AP_IP      (192, 168, 4, 1);
static const IPAddress AP_GATEWAY (192, 168, 4, 1);
static const IPAddress AP_SUBNET  (255, 255, 255, 0);

// [Phase 2 단계 F] AP 비밀번호와 SSID는 이제 NVS에 저장됨 (wifi_config 모듈).
// 따라서 여기서는 실행 중 표시/로그용 캐시만 s_ssid에 유지.
// 예전의 AP_PASSWORD 상수와 build_ssid() 함수는 제거되었으며,
// wifi_portal_init()에서 wifi_config_get()으로 한 번에 읽어옴.




// ═══════════════════════════════════════════════════════════
//  HTTP 핸들러
// ═══════════════════════════════════════════════════════════

// 메인 페이지 — Flash의 HTML을 그대로 전송
// HTML_PAGE[] 실체는 wifi_html.cpp에 있음 (Phase 2에서 모듈 분리)
static void handle_root() {
    s_http.send_P(200, "text/html; charset=UTF-8", HTML_PAGE);
}

// 상태 JSON — 1초마다 front-end에서 polling
// 스택 버퍼로 조립하여 heap 할당 제로
static void handle_status() {
    uint32_t uptime_sec = millis() / 1000;
    uint32_t days  = uptime_sec / 86400;
    uint32_t hrs   = (uptime_sec % 86400) / 3600;
    uint32_t mins  = (uptime_sec % 3600) / 60;
    uint32_t secs  = uptime_sec % 60;

    char uptime_str[24];
    snprintf(uptime_str, sizeof(uptime_str), "%lud %02lu:%02lu:%02lu",
             (unsigned long)days, (unsigned long)hrs,
             (unsigned long)mins, (unsigned long)secs);

    char json[320];
    snprintf(json, sizeof(json),
        "{"
        "\"heap\":%u,"
        "\"min_heap\":%u,"
        "\"uptime\":\"%s\","
        "\"fw\":\"%s\","
        "\"clients\":%u,"
        "\"ssid\":\"%s\""
        "}",
        (unsigned)ESP.getFreeHeap(),
        (unsigned)ESP.getMinFreeHeap(),
        uptime_str,
        FW_VERSION,
        (unsigned)WiFi.softAPgetStationNum(),
        s_ssid);

    s_http.send(200, "application/json", json);
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2 단계 B] 기기 관리 핸들러
// ═══════════════════════════════════════════════════════════

// GET /api/devices — 등록된 기기 목록 전체 반환
//
// [응답 구조]
//   {
//     "count": 2,
//     "max": 30,
//     "devices": [
//       {"idx":0, "label":"iPhone","irk":"A4334C74...","rssi":-72,"near":1,"learning":0},
//       ...
//     ]
//   }
//
// [메모리 전략]
//   30개 × 슬롯당 약 180바이트 = 최대 약 5.4KB JSON. 스택 버퍼로 처리하면
//   Stack overflow 위험 있으므로 chunked 전송 방식 사용.
//   구체적 패턴은 아래 함수 주석 참조.
//
// [IRK 포맷]
//   16바이트 전체를 32자 hex로 표시. 프론트엔드에서 앞/뒤 8자만 표시하고
//   탭하면 전체 보이도록 처리할 수 있게 함.
//
// [청크 전송 방식 — Arduino-ESP32 WebServer 표준 패턴]
//   1. setContentLength(CONTENT_LENGTH_UNKNOWN)으로 길이 미정 선언
//   2. send(200, type, "") — 빈 body → 자동 Transfer-Encoding: chunked 헤더
//   3. sendContent() 여러 번 호출해 스트리밍
//   4. sendContent("") — 빈 내용으로 청크 종료 신호
//   (※ ESP32Async/AsyncWebServer의 chunkedResponseModeStart와 혼동 주의)
static void handle_devices_list() {
    s_http.sendHeader("Cache-Control", "no-store");
    s_http.setContentLength(CONTENT_LENGTH_UNKNOWN);
    s_http.send(200, "application/json", "");

    // 헤더 + 카운트
    char buf[128];
    snprintf(buf, sizeof(buf),
        "{\"count\":%u,\"max\":%u,\"devices\":[",
        (unsigned)g_valid_count, (unsigned)MAX_DEVICE_NUM);
    s_http.sendContent(buf);

    // 각 슬롯 순회
    bool first = true;
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) continue;

        // 쉼표 구분 (첫 항목 앞에는 찍지 않기)
        if (!first) s_http.sendContent(",");
        first = false;

        // IRK 16바이트 → 32자 hex 문자열
        char irk_hex[33];
        for (uint8_t k = 0; k < 16; k++) {
            snprintf(&irk_hex[k*2], 3, "%02X", g_devices[i].irk[k]);
        }

        // 레이블은 JSON 이스케이프 필요
        // 사용자 레이블에 따옴표/역슬래시가 있으면 JSON 깨짐 → 필터링
        // 간단한 이스케이프: \ → \\, " → \"
        char label_esc[LABEL_MAX * 2 + 4] = {0};
        size_t li = 0;
        for (size_t k = 0; k < LABEL_MAX && g_devices[i].label[k] && li < sizeof(label_esc)-2; k++) {
            char c = g_devices[i].label[k];
            if (c == '\\' || c == '"') label_esc[li++] = '\\';
            label_esc[li++] = c;
        }
        label_esc[li] = '\0';

        // 한 슬롯 JSON 조립
        char slot[512];
        snprintf(slot, sizeof(slot),
            "{"
              "\"idx\":%u,"
              "\"label\":\"%s\","
              "\"irk\":\"%s\","
              "\"rssi\":%d,"
              "\"near\":%u,"
              "\"learning\":%u"
            "}",
            (unsigned)i,
            label_esc,
            irk_hex,
            (int)g_devices[i].rssi_threshold,
            (unsigned)(g_states[i].near ? 1 : 0),
            (unsigned)(g_devices[i].rssi_threshold == 0 ? 1 : 0));
        s_http.sendContent(slot);
    }

    s_http.sendContent("]}");
    // 빈 content로 청크 종료 신호 → Transfer-Encoding: chunked 0\r\n\r\n
    s_http.sendContent("");
}

// [공용 헬퍼] POST body에서 간단한 JSON 값 추출
// 실제 JSON parser 링크하면 코드 크기 + heap 부담. Phase 2는 자체 구현.
// 형태: "키":숫자 또는 "키":"문자열"
//   - key로 찾아서 : 다음의 값을 반환
//   - 문자열은 따옴표 제거
// 제약: 중첩 객체, 이스케이프, 공백 처리 단순화. 내부 통신용이라 OK.
static bool json_get_int(const char* body, const char* key, long* out) {
    char needle[32];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char* p = strstr(body, needle);
    if (!p) return false;
    p = strchr(p + strlen(needle), ':');
    if (!p) return false;
    p++;  // ':' 다음
    while (*p == ' ' || *p == '\t') p++;  // 공백 skip
    if (*p == '"') p++;  // 따옴표는 스킵 (숫자가 문자열로 싸여 있어도 허용)
    *out = strtol(p, nullptr, 10);
    return true;
}

static bool json_get_str(const char* body, const char* key, char* out, size_t out_size) {
    char needle[32];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char* p = strstr(body, needle);
    if (!p) return false;
    p = strchr(p + strlen(needle), ':');
    if (!p) return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return false;  // 문자열 아니면 실패
    p++;  // 여는 따옴표 건너뛰기
    size_t i = 0;
    while (*p && *p != '"' && i < out_size - 1) {
        // 간단한 이스케이프: \" , \\ , \n
        if (*p == '\\' && *(p+1)) {
            char n = *(p+1);
            if (n == '"')       out[i++] = '"';
            else if (n == '\\') out[i++] = '\\';
            else if (n == 'n')  out[i++] = '\n';
            else if (n == 't')  out[i++] = '\t';
            else                out[i++] = n;
            p += 2;
        } else {
            out[i++] = *p++;
        }
    }
    out[i] = '\0';
    return true;
}

// [공용 헬퍼] JSON 응답 포맷팅
static void reply_json(int code, const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    s_http.send(code, "application/json", buf);
}
static void reply_ok()  { reply_json(200, "{\"ok\":true}"); }
static void reply_err(const char* msg) {
    // 에러 메시지에 따옴표/역슬래시 없다고 가정 (내부 통신)
    reply_json(400, "{\"ok\":false,\"error\":\"%s\"}", msg);
}


// POST /api/device/rename
//   요청: {"idx": 0, "name": "홍길동의 iPhone"}
static void handle_device_rename() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    long idx_l;
    if (!json_get_int(body.c_str(), "idx", &idx_l)) { reply_err("missing idx"); return; }
    if (idx_l < 0 || idx_l >= MAX_DEVICE_NUM) { reply_err("idx out of range"); return; }

    char name[LABEL_MAX + 4] = {0};
    if (!json_get_str(body.c_str(), "name", name, sizeof(name))) {
        reply_err("missing name"); return;
    }
    if (name[0] == '\0') { reply_err("empty name"); return; }

    if (g_devices[idx_l].valid != 0xFF) { reply_err("slot empty"); return; }

    if (!registry_set_label((uint8_t)idx_l, name)) {
        reply_err("rename failed"); return;
    }
    DBGE("[API] rename[%ld] = '%s'\n", idx_l, name);
    reply_ok();
}

// POST /api/device/relearn
//   요청: {"idx": 0}
//   효과: rssi_threshold = 0 으로 설정 → 스캐너가 다시 학습 시작
static void handle_device_relearn() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    long idx_l;
    if (!json_get_int(body.c_str(), "idx", &idx_l)) { reply_err("missing idx"); return; }
    if (idx_l < 0 || idx_l >= MAX_DEVICE_NUM) { reply_err("idx out of range"); return; }
    if (g_devices[idx_l].valid != 0xFF) { reply_err("slot empty"); return; }

    if (!registry_update_rssi((uint8_t)idx_l, 0)) {
        reply_err("relearn failed"); return;
    }
    DBGE("[API] relearn[%ld] triggered\n", idx_l);
    reply_ok();
}

// POST /api/device/delete
//   요청: {"idx": 0}
static void handle_device_delete() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    long idx_l;
    if (!json_get_int(body.c_str(), "idx", &idx_l)) { reply_err("missing idx"); return; }
    if (idx_l < 0 || idx_l >= MAX_DEVICE_NUM) { reply_err("idx out of range"); return; }

    if (!registry_delete((uint8_t)idx_l)) { reply_err("slot was empty"); return; }
    DBGE("[API] delete[%ld]\n", idx_l);
    reply_ok();
}

// POST /api/device/delete_all
//   요청: {"confirm":"RESET_DEVICES"}
//   주의: registry_delete_all()은 재부팅하므로 응답을 먼저 보내고 호출.
//        하지만 WebServer.send()는 동기적이라 해도 TCP 전송 완료를 보장
//        하지 않을 수 있음. 2초 delay 후 재부팅하여 응답 전달을 확실히 함.
//        (registry_delete_all() 내부에서 이미 reboot 호출하지만 시점 조정 필요)
//
// [설계 결정]
//   registry_delete_all()은 즉시 재부팅하는 함수라 응답 전송이 꼬일 수 있음.
//   그래서 여기서는 직접 본드 삭제 + NVS 삭제 + 재부팅 예약 플래그만 세팅.
//   재부팅은 loop에서 처리 (1초 후 utils_reboot). 이렇게 하면 응답 깔끔.
static volatile bool s_pending_reboot_devreset = false;

static void handle_device_delete_all() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    char confirm[32] = {0};
    json_get_str(body.c_str(), "confirm", confirm, sizeof(confirm));
    if (strcmp(confirm, "RESET_DEVICES") != 0) {
        reply_err("confirm mismatch"); return;
    }

    DBGE("[API] delete_all triggered — reboot in 1s\n");
    // 응답 먼저 전송 (클라이언트가 받을 수 있도록)
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":1}");
    // 재부팅 예약 (loop에서 처리)
    s_pending_reboot_devreset = true;
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2 단계 C] 도어 제어 + 시스템 설정 핸들러
// ═══════════════════════════════════════════════════════════

// .ino에 정의된 페어링 타이머 리셋 함수
extern void pairing_timer_reset();

// 재부팅 예약 플래그 (단계 B의 devreset과 별도 관리)
// - sys_reboot      : 단순 재부팅 (NVS 손대지 않음)
// - sys_factory_all : BLE + door_tmout 전부 NVS 포맷 후 재부팅
static volatile bool s_pending_reboot_sys     = false;
static volatile bool s_pending_reboot_factory = false;


// POST /api/control/unlock
//   수동 도어 오픈 (쿨다운 무시 = force 버전 사용)
static void handle_ctrl_unlock() {
    door_ctrl_open_force();
    DBGE("[API] Manual unlock\n");
    reply_ok();
}

// POST /api/control/pair
//   페어링 모드 진입. 이미 진행 중이거나 연결 중이면 에러.
static void handle_ctrl_pair() {
    if (g_pairing_mode) {
        reply_err("already in pairing mode");
        return;
    }
    if (g_device_connected) {
        reply_err("cannot pair while connected");
        return;
    }

    pairing_timer_reset();
    g_pairing_mode = true;
    server_set_pairing_mode(true);
    sys_event(EVT_PAIRING_START);

    DBGE("[API] Pairing Mode ON (timeout=%ds)\n", PAIRING_TIMEOUT_SEC);
    reply_json(200, "{\"ok\":true,\"timeout_sec\":%d}", PAIRING_TIMEOUT_SEC);
}

// GET /api/control/pair/status
//   페어링 모드 진행 중인지 폴링용
static void handle_ctrl_pair_status() {
    char buf[64];
    snprintf(buf, sizeof(buf),
             "{\"pairing\":%u,\"connected\":%u}",
             (unsigned)(g_pairing_mode ? 1 : 0),
             (unsigned)(g_device_connected ? 1 : 0));
    s_http.send(200, "application/json", buf);
}


// GET /api/sys/config
//   현재 시스템 설정 반환 (timeout, log level 등)
static void handle_sys_config() {
    char buf[128];
    snprintf(buf, sizeof(buf),
        "{\"timeout\":%u,\"loglevel\":%u,\"max_loglevel\":%u}",
        (unsigned)door_ctrl_get_timeout(),
        (unsigned)g_fable_log_level,
        (unsigned)LOG_LEVEL_ALL);
    s_http.send(200, "application/json", buf);
}

// POST /api/sys/timeout
//   {"seconds": 5}
//   도어 재동작 억제 시간 (쿨다운) 변경. NVS에 영구 저장.
static void handle_sys_timeout() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    long sec;
    if (!json_get_int(body.c_str(), "seconds", &sec)) {
        reply_err("missing seconds");
        return;
    }
    if (sec < 1 || sec > 3600) {
        reply_err("out of range (1-3600)");
        return;
    }

    door_ctrl_set_timeout((uint8_t)sec);

    // NVS에도 저장 → 재부팅 후에도 유지 (기존 cmd_timeout과 동일)
    Preferences p;
    p.begin(NVS_NAMESPACE, false);
    p.putUInt(NVS_KEY_TIMEOUT, (uint32_t)sec);
    p.end();

    DBGE("[API] Door retry timeout → %ld sec\n", sec);
    reply_ok();
}

// POST /api/sys/loglevel
//   {"level": 2}
//   런타임 로그 레벨 변경. 0=NONE, 1=ERR, 2=INFO, 3=DEBUG, 4=VERBOSE, 5=ALL
static void handle_sys_loglevel() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    long lv;
    if (!json_get_int(body.c_str(), "level", &lv)) {
        reply_err("missing level");
        return;
    }
    if (lv < 0 || lv > LOG_LEVEL_ALL) {
        reply_err("out of range (0-5)");
        return;
    }

    g_fable_log_level = (uint8_t)lv;
    DBGE("[API] Log level → %ld\n", lv);
    reply_ok();
}

// POST /api/sys/reboot
//   {"delay_sec": 3}
//   단순 재부팅. 카운트다운은 프론트엔드가 표시.
static void handle_sys_reboot() {
    // delay_sec은 선택적 — 없으면 1초
    long delay_sec = 1;
    if (s_http.hasArg("plain")) {
        const String& body = s_http.arg("plain");
        json_get_int(body.c_str(), "delay_sec", &delay_sec);
    }
    if (delay_sec < 0) delay_sec = 0;
    if (delay_sec > 10) delay_sec = 10;

    DBGE("[API] Reboot scheduled in %lds\n", delay_sec);
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":%ld}", delay_sec);

    // 플래그 세팅하고 loop에서 처리.
    // 카운트는 loop에서 100ms × N 방식이라 delay_sec 무시하고 일단 1초 고정으로 재부팅
    // (클라이언트가 보여주는 카운트는 UX용이지 서버 동기 아님)
    s_pending_reboot_sys = true;
}

// POST /api/sys/factory_ble
//   {"confirm":"RESET_DEVICES"}
//   BLE 기기만 초기화하는 "선택적" Factory Reset.
//   - BLE 등록 기기 전체 삭제 (registry)
//   - NimBLE 본딩 정보 삭제 (deleteAllBonds)
//   - WiFi 설정은 보존 → 사용자가 커스터마이즈한 SSID/비밀번호는 유지
//
//   2단계 Factory Reset 설계의 한 축 (다른 한 축은 factory_all).
//   "기기만 바꾸고 싶다"는 사용자 의도를 단순 삭제(/api/device/delete_all)
//   보다 명확한 의미로 표현하기 위해 별도 엔드포인트로 분리.
static void handle_sys_factory_ble() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");
    char confirm[32] = {0};
    json_get_str(body.c_str(), "confirm", confirm, sizeof(confirm));
    if (strcmp(confirm, "RESET_DEVICES") != 0) {
        reply_err("confirm mismatch");
        return;
    }

    DBGE("[API] factory_ble triggered — reboot in 1s\n");
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":1}");
    s_pending_reboot_devreset = true;  // 기존 플래그 재사용
}

// POST /api/sys/factory_all
//   {"confirm":"FACTORY_RESET"}
//   완전 초기화 — 공장 출하 상태로 완전 복귀.
//   - BLE 등록 기기 + 본딩 삭제 (factory_ble와 동일)
//   - WiFi NVS 삭제 (fable_wifi namespace) → SSID/PW/채널/스텔스 전부 기본값
//
//   실제 삭제는 즉시 수행하지 않고 플래그만 세움. loop()의 reboot 처리기가
//   카운트다운 후 registry_delete_all + deleteAllBonds + wifi_config_reset 순으로
//   수행. 응답을 먼저 보내야 브라우저가 "곧 재부팅" 메시지를 받을 수 있음.
static void handle_sys_factory_all() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");
    char confirm[32] = {0};
    json_get_str(body.c_str(), "confirm", confirm, sizeof(confirm));
    if (strcmp(confirm, "FACTORY_RESET") != 0) {
        reply_err("confirm mismatch");
        return;
    }

    DBGE("[API] factory_all triggered — full reset in 1s\n");
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":1}");
    s_pending_reboot_factory = true;
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2 단계 D] 로그 스트리밍 (long-polling)
// ═══════════════════════════════════════════════════════════

// GET /api/logs/tail?since=<seq>
//   since_seq 이후의 로그를 JSON 배열로 반환.
//   클라이언트는 300ms마다 이 엔드포인트를 호출하며 cursor 갱신.
//
// [응답 구조]
//   {
//     "cursor": 127,         // 이 응답에서 가장 큰 seq (다음 요청 since에 사용)
//     "count":  3,           // 이번에 반환한 로그 수
//     "latest": 127,         // 서버가 가진 가장 최근 seq (gap 감지용)
//     "oldest": 64,          // 서버가 가진 가장 오래된 seq
//     "logs": [ {seq,ts,msg}, ... ]
//   }
//
// [gap 감지]
//   클라이언트의 since가 서버의 oldest보다 작으면 일부 로그가 유실됨.
//   프론트엔드가 이를 감지하여 UI에 "... N개 로그 누락" 표시 가능.
//
// [메모리 전략]
//   응답 버퍼: 스택 3KB — 최대 20개 로그 × 평균 150B = 3KB 예상.
//   heap 할당 0.
static void handle_logs_tail() {
    // since 쿼리 파라미터 파싱
    uint32_t since_seq = 0;
    if (s_http.hasArg("since")) {
        since_seq = (uint32_t)strtoul(s_http.arg("since").c_str(), nullptr, 10);
    }

    // 로그 배열 조립 버퍼
    // 슬롯 1개 약 250자(JSON 이스케이프 포함), 20개 = 5000자
    // 여유 있게 6000B로.
    static char log_json[6000];
    uint32_t new_cursor = log_sse_fetch_json(since_seq, log_json, sizeof(log_json), 20);

    // 메타데이터 포함한 최종 JSON 응답
    // log_json은 "[...]" 형태로 이미 배열 조립되어 있음
    // 이를 객체로 감싸기 위해 Chunked Transfer 사용
    s_http.sendHeader("Cache-Control", "no-store");
    s_http.setContentLength(CONTENT_LENGTH_UNKNOWN);
    s_http.send(200, "application/json", "");

    char head[160];
    snprintf(head, sizeof(head),
        "{\"cursor\":%u,\"latest\":%u,\"oldest\":%u,\"logs\":",
        (unsigned)new_cursor,
        (unsigned)log_sse_latest_seq(),
        (unsigned)log_sse_oldest_seq());
    s_http.sendContent(head);
    s_http.sendContent(log_json);
    s_http.sendContent("}");
    s_http.sendContent("");  // 청크 종료
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2 단계 E] CLI 반향 — 웹에서 명령 실행
// ═══════════════════════════════════════════════════════════

// POST /api/cli/exec
//   요청: {"cmd": "list"}
//   응답: {"ok": true}  (실제 결과는 SSE 로그 스트림으로 비동기 전달)
//
// [동작 흐름]
//   1. 요청 body에서 cmd 문자열 추출
//   2. serial_cli_exec_from_web() 호출
//      → 내부적으로 dispatch_command 실행
//      → cli_send/sendf가 fable_log로 리디렉션
//      → fable_log가 Serial + SSE 링 버퍼에 추가
//      → 웹의 log-polling이 자동으로 받아감
//   3. 즉시 {ok:true} 응답 반환
//
// [안전 고려]
//   - cmd 문자열 길이 제한 (64자) — CLI 버퍼 오버플로우 방지
//   - 동시 요청 없음 (WebServer는 단일 요청 처리, 같은 Core에서 serial_cli도 동작)
//   - reboot/factory 등은 명령 내부에서 재부팅 → 응답은 나가지만 클라이언트가 연결 유지 못 함
//     (이건 정상 동작 — 사용자는 SSE 로그로 진행 상황 봄)
static void handle_cli_exec() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    char cmd[64] = {0};
    if (!json_get_str(body.c_str(), "cmd", cmd, sizeof(cmd))) {
        reply_err("missing cmd"); return;
    }
    if (cmd[0] == '\0') { reply_err("empty cmd"); return; }

    // 응답 먼저 전송 (CLI 실행이 블로킹이어도 HTTP는 일단 수락)
    reply_ok();

    // CLI 실행 — 출력은 SSE 로그 스트림으로 흘러감
    serial_cli_exec_from_web(cmd);
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2 단계 F] WiFi 설정 API
// ═══════════════════════════════════════════════════════════

// GET /api/wifi/config
//   현재 WiFi 설정 조회. 비밀번호는 보안상 반환하지 않고 길이만 알려줌.
//
// [응답]
//   {
//     "ssid": "FABLE-4189E2E0",
//     "pw_len": 10,
//     "channel": 6,
//     "hidden": 0,
//     "default_ssid": "FABLE-4189E2E0"  — 현재 SSID가 기본값과 같은지 판단용
//   }
static void handle_wifi_get() {
    WifiConfig cfg = wifi_config_get();

    // 기본 SSID (MAC CRC32 기반)
    char def_ssid[WIFI_SSID_MAX + 1];
    wifi_config_make_default_ssid(def_ssid, sizeof(def_ssid));

    // SSID/default_ssid는 UTF-8 한글/이모지 가능 → JSON 이스케이프 필요
    // 간단 이스케이프 (제어문자는 이미 NVS에서 차단됨 → " 와 \ 만)
    auto esc_json_str = [](const char* in, char* out, size_t out_size) {
        size_t oi = 0;
        for (size_t i = 0; in[i] && oi < out_size - 2; i++) {
            char c = in[i];
            if (c == '\\' || c == '"') {
                if (oi >= out_size - 3) break;
                out[oi++] = '\\';
            }
            out[oi++] = c;
        }
        out[oi] = '\0';
    };

    char ssid_esc[WIFI_SSID_MAX * 2 + 4];
    char def_esc[WIFI_SSID_MAX * 2 + 4];
    esc_json_str(cfg.ssid, ssid_esc, sizeof(ssid_esc));
    esc_json_str(def_ssid, def_esc,  sizeof(def_esc));

    char buf[256];
    snprintf(buf, sizeof(buf),
        "{"
          "\"ssid\":\"%s\","
          "\"pw_len\":%u,"
          "\"channel\":%u,"
          "\"hidden\":%u,"
          "\"default_ssid\":\"%s\""
        "}",
        ssid_esc,
        (unsigned)strlen(cfg.password),
        (unsigned)cfg.channel,
        (unsigned)cfg.hidden,
        def_esc);
    s_http.send(200, "application/json", buf);
}

// POST /api/wifi/config
//   SSID/비밀번호/채널 변경 (스텔스는 별도 엔드포인트).
//   모든 필드 선택적 — 제공된 것만 변경.
//
// [요청]
//   { "ssid": "현관", "password": "newpass123", "channel": 11 }
//
// [응답]
//   성공: { "ok": true, "reboot_in_sec": 3 }
//         → AP 파라미터 변경은 재부팅 필요
//   실패: { "ok": false, "error": "reason" }
//
// [동작]
//   1. 현재 설정 로드
//   2. 제공된 필드만 덮어쓰기
//   3. 유효성 검증 → 실패 시 에러 반환
//   4. NVS 저장 + 3초 후 재부팅 예약
static void handle_wifi_set() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    // 현재 설정에서 시작
    WifiConfig cfg = wifi_config_get();
    bool changed = false;

    // SSID (선택적)
    char new_ssid[WIFI_SSID_MAX + 4] = {0};
    if (json_get_str(body.c_str(), "ssid", new_ssid, sizeof(new_ssid))) {
        if (strncmp(cfg.ssid, new_ssid, WIFI_SSID_MAX) != 0) {
            const char* err = nullptr;
            if (!wifi_config_validate_ssid(new_ssid, &err)) {
                reply_err(err); return;
            }
            strncpy(cfg.ssid, new_ssid, WIFI_SSID_MAX);
            cfg.ssid[WIFI_SSID_MAX] = '\0';
            changed = true;
        }
    }

    // Password (선택적)
    char new_pw[WIFI_PW_MAX + 4] = {0};
    if (json_get_str(body.c_str(), "password", new_pw, sizeof(new_pw))) {
        if (strncmp(cfg.password, new_pw, WIFI_PW_MAX) != 0) {
            const char* err = nullptr;
            if (!wifi_config_validate_password(new_pw, &err)) {
                reply_err(err); return;
            }
            strncpy(cfg.password, new_pw, WIFI_PW_MAX);
            cfg.password[WIFI_PW_MAX] = '\0';
            changed = true;
        }
    }

    // Channel (선택적)
    long new_ch;
    if (json_get_int(body.c_str(), "channel", &new_ch)) {
        if ((int)cfg.channel != (int)new_ch) {
            const char* err = nullptr;
            if (!wifi_config_validate_channel((int)new_ch, &err)) {
                reply_err(err); return;
            }
            cfg.channel = (uint8_t)new_ch;
            changed = true;
        }
    }

    if (!changed) {
        // 변경할 내용이 없음 → 재부팅 없이 성공만 응답
        reply_json(200, "{\"ok\":true,\"reboot_in_sec\":0,\"message\":\"no change\"}");
        return;
    }

    if (!wifi_config_save(cfg)) {
        reply_err("save failed");
        return;
    }

    DBGE("[API] WiFi config changed — reboot in 3s\n");
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":3}");
    s_pending_reboot_sys = true;  // 단순 재부팅 (기존 플래그 재사용)
}

// POST /api/wifi/stealth
//   스텔스 모드 토글. 별도 엔드포인트로 분리한 이유:
//     - UI에서 확인 플로우가 명시적으로 분리됨 (인라인 확장 패턴)
//     - 실수로 일반 설정 변경 시 스텔스가 함께 켜지지 않도록
//
// [요청]
//   { "enable": true, "confirm": "ENABLE_STEALTH" }  — 켤 때
//   { "enable": false }                               — 끌 때 (confirm 불필요)
//
// [응답]
//   성공: { "ok": true, "reboot_in_sec": 3 }
static void handle_wifi_stealth() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    long enable_val;
    if (!json_get_int(body.c_str(), "enable", &enable_val)) {
        // enable이 없거나 boolean으로 왔을 수도 있으니 문자열로도 시도
        char enable_str[8] = {0};
        if (!json_get_str(body.c_str(), "enable", enable_str, sizeof(enable_str))) {
            reply_err("missing enable");
            return;
        }
        enable_val = (strcmp(enable_str, "true") == 0) ? 1 : 0;
    }

    WifiConfig cfg = wifi_config_get();

    if (enable_val) {
        // 활성화 — confirm 필수
        char confirm[32] = {0};
        json_get_str(body.c_str(), "confirm", confirm, sizeof(confirm));
        if (strcmp(confirm, "ENABLE_STEALTH") != 0) {
            reply_err("confirm required: ENABLE_STEALTH");
            return;
        }
        if (cfg.hidden == 1) {
            reply_json(200, "{\"ok\":true,\"reboot_in_sec\":0,\"message\":\"already enabled\"}");
            return;
        }
        cfg.hidden = 1;
    } else {
        // 비활성화 — confirm 불필요 (복구 방향이라 위험 낮음)
        if (cfg.hidden == 0) {
            reply_json(200, "{\"ok\":true,\"reboot_in_sec\":0,\"message\":\"already disabled\"}");
            return;
        }
        cfg.hidden = 0;
    }

    if (!wifi_config_save(cfg)) {
        reply_err("save failed");
        return;
    }

    DBGE("[API] Stealth mode → %s, reboot in 3s\n",
         cfg.hidden ? "ON" : "OFF");
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":3}");
    s_pending_reboot_sys = true;
}

// POST /api/wifi/reset
//   WiFi 설정만 공장값으로 초기화 (BLE 기기는 유지).
//   factory_ble가 BLE만 초기화하는 것과 대칭.
//
// [요청]
//   { "confirm": "RESET_WIFI" }
static void handle_wifi_reset() {
    if (!s_http.hasArg("plain")) { reply_err("no body"); return; }
    const String& body = s_http.arg("plain");

    char confirm[32] = {0};
    json_get_str(body.c_str(), "confirm", confirm, sizeof(confirm));
    if (strcmp(confirm, "RESET_WIFI") != 0) {
        reply_err("confirm mismatch");
        return;
    }

    wifi_config_reset();  // fable_wifi namespace만 clear

    DBGE("[API] WiFi reset — reboot in 2s\n");
    reply_json(200, "{\"ok\":true,\"reboot_in_sec\":2}");
    s_pending_reboot_sys = true;
}

// Captive Portal 리다이렉트 핸들러
// iPhone/Android가 인터넷 검사 용도로 호출하는 URL들을 가로채
// 메인 페이지로 302 리다이렉트 → 폰이 "로그인 페이지"로 인식하여
// 자동으로 브라우저/팝업이 뜸
static void handle_captive_redirect() {
    s_http.sendHeader("Location", "http://192.168.4.1/", true);
    s_http.send(302, "text/plain", "");
}

// 404 fallback — 존재하지 않는 경로도 메인 페이지로 리다이렉트
// (Captive Portal UX 향상 + 실수 방지)
static void handle_not_found() {
    s_http.sendHeader("Location", "http://192.168.4.1/", true);
    s_http.send(302, "text/plain", "");
}


// ═══════════════════════════════════════════════════════════
//  WiFi 이벤트 핸들러 (디버깅용)
// ═══════════════════════════════════════════════════════════
// [왜 필요한가]
//   polyfill 성격의 Serial 로그. softAP만 쓰면 "연결 실패" 원인이
//   Serial에 전혀 안 찍혀서 원인 추적이 어려움. 이벤트를 구독하면
//   iPhone이 "실패한 연결 시도"조차도 로그에 남길 수 있음.
//
// [주의]
//   이벤트 콜백은 WiFi 내부 Task에서 호출되므로 무거운 작업 금지.
//   DBGE 매크로는 비동기 Queue로 보내므로 안전.
static void wifi_event_handler(WiFiEvent_t event, WiFiEventInfo_t info) {
    switch (event) {
        case ARDUINO_EVENT_WIFI_AP_START:
            DBGE("[PORTAL] AP started\n");
            break;

        case ARDUINO_EVENT_WIFI_AP_STOP:
            DBGE("[PORTAL] AP stopped\n");
            break;

        case ARDUINO_EVENT_WIFI_AP_STACONNECTED: {
            // 클라이언트 연결 성공 (WPA2 handshake 완료)
            const uint8_t* mac = info.wifi_ap_staconnected.mac;
            DBGE("[PORTAL] Client connected: %02X:%02X:%02X:%02X:%02X:%02X (n=%u)\n",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                 (unsigned)WiFi.softAPgetStationNum());
            break;
        }

        case ARDUINO_EVENT_WIFI_AP_STADISCONNECTED: {
            const uint8_t* mac = info.wifi_ap_stadisconnected.mac;
            DBGE("[PORTAL] Client disconnected: %02X:%02X:%02X:%02X:%02X:%02X (n=%u)\n",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                 (unsigned)WiFi.softAPgetStationNum());
            break;
        }

        case ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED:
            // DHCP로 IP 할당 완료 — 이 시점부터 HTTP 접속 가능
            DBGE("[PORTAL] DHCP assigned IP to client\n");
            break;

        case ARDUINO_EVENT_WIFI_AP_PROBEREQRECVED:
            // Probe request — 너무 자주 찍혀서 DBGV 레벨로
            DBGV("[PORTAL] Probe request\n");
            break;

        default:
            // 기타 이벤트는 번호만 찍음 (디버깅 시 단서)
            DBGV("[PORTAL] WiFi event: %d\n", (int)event);
            break;
    }
}


// ═══════════════════════════════════════════════════════════
//  초기화
// ═══════════════════════════════════════════════════════════
void wifi_portal_init() {
    DBGE("[PORTAL] Initializing WiFi AP...\n");

    // ── 1) WiFi 설정 로드 (NVS) ─────────────────────────
    // [Phase 2 단계 F] 하드코딩 대신 NVS에서 읽음.
    // 첫 부팅이면 wifi_config_init()가 자동으로 기본값 저장.
    wifi_config_init();
    WifiConfig cfg = wifi_config_get();

    // 런타임 표시용 — 예전엔 build_ssid()가 채우던 버퍼
    strncpy(s_ssid, cfg.ssid, sizeof(s_ssid) - 1);
    s_ssid[sizeof(s_ssid) - 1] = '\0';

    // ── 2) WiFi 이벤트 핸들러 등록 (softAP 전에!) ───────
    WiFi.onEvent(wifi_event_handler);

    // ── 3) Soft-AP 모드 설정 ────────────────────────────
    // STA 모드는 쓰지 않으므로 WIFI_AP 단독. 이러면 WiFi 스택이
    // STA 스캔을 돌리지 않아 BLE와의 coex 부담이 줄어듦.
    WiFi.mode(WIFI_AP);

    // AP IP/subnet 설정은 softAP() 이전에 해야 함
    WiFi.softAPConfig(AP_IP, AP_GATEWAY, AP_SUBNET);

    // [채널 선택]
    //   기본 채널 6. BLE 광고 채널 37/39와의 coex 간섭 최소화.
    //   사용자가 WiFi 설정에서 다른 채널로 변경 가능 (1~13).
    //
    // [TX Power: 11dBm]
    //   기본 19.5dBm의 약 절반. 전력 피크 감소로 BLE coex 안정성 향상.
    //   실내 20m 이상 커버되어 현관 설치에 부족하지 않음.
    //
    // [스텔스 모드]
    //   cfg.hidden == 1 이면 beacon frame에 SSID 미포함 → WiFi 목록 숨김.
    //   전문 도구로는 여전히 탐지 가능 (보안 강화가 아닌 편의).
    //
    // [softAP 인자]
    //   (ssid, password, channel=N, ssid_hidden=bool, max_connection=4)
    bool ok = WiFi.softAP(cfg.ssid, cfg.password, cfg.channel,
                          cfg.hidden ? 1 : 0, 4);
    if (!ok) {
        DBGE("[PORTAL] softAP() FAILED\n");
        return;
    }

    // AP가 완전히 올라올 시간 (beacon 송출, DHCP 준비 등)
    // 이 delay가 없으면 softAPConfig의 IP 설정이 반영되기 전에
    // softAP가 돌아가서 엉뚱한 IP(192.168.4.1 아님)가 튀어나올 수 있음
    delay(500);

    // TX Power 낮춤 (coex 안정성 향상)
    WiFi.setTxPower(WIFI_POWER_11dBm);

    DBGE("[PORTAL] SSID     : %s\n", cfg.ssid);
    DBGE("[PORTAL] Password : %s (%u chars)\n",
         cfg.password, (unsigned)strlen(cfg.password));
    DBGE("[PORTAL] Channel  : %u\n", cfg.channel);
    DBGE("[PORTAL] Hidden   : %s\n", cfg.hidden ? "YES (stealth)" : "NO");
    DBGE("[PORTAL] TX Power : 11 dBm\n");
    DBGE("[PORTAL] IP       : %s\n", WiFi.softAPIP().toString().c_str());

    // ── 4) DNS 서버 (Captive Portal) ────────────────────
    // "*" 와일드카드로 모든 도메인 질의를 AP_IP로 응답
    // iPhone은 captive.apple.com, Android는 connectivitycheck.gstatic.com
    // 둘 다 192.168.4.1로 해석되면 포털 페이지로 자동 이동
    s_dns.setErrorReplyCode(DNSReplyCode::NoError);
    s_dns.start(DNS_PORT, "*", AP_IP);

    // ── 5) HTTP 라우팅 ──────────────────────────────────
    s_http.on("/",            HTTP_GET, handle_root);
    s_http.on("/api/status",  HTTP_GET, handle_status);

    // [Phase 2 단계 B] 기기 관리 API
    s_http.on("/api/devices",           HTTP_GET,  handle_devices_list);
    s_http.on("/api/device/rename",     HTTP_POST, handle_device_rename);
    s_http.on("/api/device/relearn",    HTTP_POST, handle_device_relearn);
    s_http.on("/api/device/delete",     HTTP_POST, handle_device_delete);
    s_http.on("/api/device/delete_all", HTTP_POST, handle_device_delete_all);

    // [Phase 2 단계 C] 도어 제어 + 시스템 설정
    s_http.on("/api/control/unlock",       HTTP_POST, handle_ctrl_unlock);
    s_http.on("/api/control/pair",         HTTP_POST, handle_ctrl_pair);
    s_http.on("/api/control/pair/status",  HTTP_GET,  handle_ctrl_pair_status);
    s_http.on("/api/sys/config",           HTTP_GET,  handle_sys_config);
    s_http.on("/api/sys/timeout",          HTTP_POST, handle_sys_timeout);
    s_http.on("/api/sys/loglevel",         HTTP_POST, handle_sys_loglevel);
    s_http.on("/api/sys/reboot",           HTTP_POST, handle_sys_reboot);
    s_http.on("/api/sys/factory_ble",      HTTP_POST, handle_sys_factory_ble);
    s_http.on("/api/sys/factory_all",      HTTP_POST, handle_sys_factory_all);

    // [Phase 2 단계 D] 로그 스트리밍
    s_http.on("/api/logs/tail",            HTTP_GET,  handle_logs_tail);

    // [Phase 2 단계 E] 웹 CLI 반향
    s_http.on("/api/cli/exec",             HTTP_POST, handle_cli_exec);

    // [Phase 2 단계 F] WiFi 설정
    s_http.on("/api/wifi/config",          HTTP_GET,  handle_wifi_get);
    s_http.on("/api/wifi/config",          HTTP_POST, handle_wifi_set);
    s_http.on("/api/wifi/stealth",         HTTP_POST, handle_wifi_stealth);
    s_http.on("/api/wifi/reset",           HTTP_POST, handle_wifi_reset);

    // iPhone / macOS Captive Portal 검사 URL
    s_http.on("/hotspot-detect.html",     HTTP_GET, handle_captive_redirect);
    s_http.on("/library/test/success.html", HTTP_GET, handle_captive_redirect);

    // Android Captive Portal 검사 URL
    s_http.on("/generate_204",            HTTP_GET, handle_captive_redirect);
    s_http.on("/gen_204",                 HTTP_GET, handle_captive_redirect);
    s_http.on("/connecttest.txt",         HTTP_GET, handle_captive_redirect);
    s_http.on("/redirect",                HTTP_GET, handle_captive_redirect);

    // Windows Captive Portal 검사 URL
    s_http.on("/ncsi.txt",                HTTP_GET, handle_captive_redirect);

    // 기타 모든 경로 fallback
    s_http.onNotFound(handle_not_found);

    s_http.begin();

    DBGE("[PORTAL] HTTP server started on port 80\n");
    DBGE("[PORTAL] DNS  server started on port 53 (captive hijack)\n");
    DBGE("[PORTAL] Free Heap after init: %u bytes\n", (unsigned)ESP.getFreeHeap());
}


// ═══════════════════════════════════════════════════════════
//  루프 (매 순회 호출)
// ═══════════════════════════════════════════════════════════
// processNextRequest() / handleClient() 둘 다 non-blocking.
// 대기 중인 요청 없으면 즉시 리턴.
void wifi_portal_task() {
    s_dns.processNextRequest();
    s_http.handleClient();

    // [Phase 2 단계 B/C/F] 재부팅 예약 처리
    // 웹 응답을 먼저 보내고 나서 재부팅해야 클라이언트가 결과를 받음.
    // 1초 정도 여유를 두고 실행. 100ms 루프 × 10회 카운트.
    //
    // 3가지 플래그를 각각 처리:
    //   1) s_pending_reboot_devreset : BLE 기기만 초기화 (WiFi 보존)
    //   2) s_pending_reboot_factory  : 완전 초기화 (BLE + WiFi NVS 포함)
    //   3) s_pending_reboot_sys      : 단순 재부팅 (모든 NVS 보존)
    //
    // 여러 플래그가 동시에 세팅되면 우선순위 factory > devreset > sys
    // (더 파괴적인 것을 우선 처리)
    static uint8_t countdown = 10;
    if (s_pending_reboot_factory || s_pending_reboot_devreset || s_pending_reboot_sys) {
        if (countdown-- == 0) {
            if (s_pending_reboot_factory) {
                DBGE("[API] Executing FACTORY RESET (all)...\n");
                registry_delete_all();                  // BLE 기기 NVS 삭제
                NimBLEDevice::deleteAllBonds();         // BT 본드 삭제
                // [Phase 2 단계 F] WiFi NVS도 삭제 → 공장 출하 상태 완전 복원
                // 재부팅 후 wifi_config_init이 첫 부팅으로 인식하여 기본값 저장.
                wifi_config_reset();
                utils_reboot("api factory all");
            } else if (s_pending_reboot_devreset) {
                DBGE("[API] Executing device reset...\n");
                registry_delete_all();
                NimBLEDevice::deleteAllBonds();
                // WiFi는 보존 — 사용자가 설정한 SSID/PW 유지
                utils_reboot("api device reset");
            } else {
                DBGE("[API] Executing reboot...\n");
                utils_reboot("api reboot");
            }
        }
    } else {
        // 플래그 모두 꺼져 있으면 카운트다운 리셋 (재사용 대비)
        countdown = 10;
    }
}


// ═══════════════════════════════════════════════════════════
//  현재 접속 클라이언트 수
// ═══════════════════════════════════════════════════════════
uint8_t wifi_portal_client_count() {
    return WiFi.softAPgetStationNum();
}
