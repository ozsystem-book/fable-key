/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  serial_cli.cpp — USB Serial 기반 CLI 구현
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [설계 패턴 — 명령 테이블 + 디스패처]
 *    명령마다 별도 함수를 두고, 명령 테이블에 "문자열 → 함수 포인터"
 *    매핑을 저장합니다. 새 명령 추가가 쉽고 가독성이 뛰어남.
 *
 *  [입력 처리 — Line Editor]
 *    Serial.available() 을 폴링하며 한 글자씩 s_buf[] 에 누적.
 *    Backspace 로 문자 삭제 지원. 엔터 만나면 완성된 라인을 dispatch.
 *
 *  [출력 전략 — CLI 응답은 즉각 반응]
 *    일반 로그는 FreeRTOS Queue 를 거쳐 비동기 출력하지만, CLI 응답은
 *    사용자 입력에 대한 즉각적 반응이 필요하므로 Serial.print 를 직접
 *    호출합니다 (cli_send / cli_sendf 함수).
 *
 *  [첫 입력 감지]
 *    USB 연결 직후 자동으로 배너를 쏟지 않고, 사용자가 처음 키를
 *    누를 때 배너 + 프롬프트를 표시. 평상시 로그 스트림에 방해되지 않도록.
 *
 *  [웹 CLI 와의 출력 리디렉션]
 *    serial_cli_exec_from_web() 이 호출되면 모듈 내부의 출력 함수
 *    포인터를 "web mode" 로 전환합니다. 이 상태에서는 cli_send /
 *    cli_sendf 가 Serial 대신 fable_log() 로 나가서 SSE 로그 스트림을
 *    통해 웹 UI 에 반향됩니다. 명령 종료 시 원복되므로 USB CLI 동작에
 *    는 영향 없음.
 *
 *  [wifi 명령군]
 *    `wifi` 명령 하나 아래에 하위 명령을 둬서 WiFi AP 설정을 CLI 에서
 *    완전 제어할 수 있게 했습니다. wifi_config 모듈의 API 를 직접 호출.
 *    자세한 문법은 cmd_wifi() 함수 주석 참조.
 * ════════════════════════════════════════════════════════════════
 */
#include "serial_cli.h"
#include "config.h"
#include "device_registry.h"
#include "ble_server.h"
#include "door_ctrl.h"
#include "utils.h"
#include "sys_state.h"
#include "wifi_config.h"   // wifi 명령 구현용
#include <NimBLEDevice.h>
#include <Preferences.h>


// ═══════════════════════════════════════════════════════════
//  전역 로그 레벨 (config.h에서 extern 선언, 여기서 정의)
// ═══════════════════════════════════════════════════════════
uint8_t g_fable_log_level = LOG_LEVEL_DEFAULT;


// ═══════════════════════════════════════════════════════════
//  명령 테이블
// ═══════════════════════════════════════════════════════════

// 각 명령 처리 함수의 시그니처. args는 명령 이름을 제외한 나머지 문자열.
// 예: "rename 0 내iPhone" → args = "0 내iPhone"
typedef void (*CliFunc)(const char* args);

struct CliCommand {
    const char* cmd;   // 명령 문자열
    CliFunc     func;  // 처리 함수
    const char* help;  // 도움말 (help 명령에서 표시)
};


// 각 명령 함수의 전방 선언 (아래에 구현)
static void cmd_list    (const char* args);
static void cmd_irk     (const char* args);
static void cmd_del     (const char* args);
static void cmd_rename  (const char* args);
static void cmd_rssi    (const char* args);
static void cmd_status  (const char* args);
static void cmd_timeout (const char* args);
static void cmd_unlock  (const char* args);
static void cmd_pair    (const char* args);
static void cmd_factory (const char* args);
static void cmd_reboot  (const char* args);
static void cmd_ver     (const char* args);
static void cmd_help    (const char* args);
static void cmd_loglevel(const char* args);
static void cmd_wifi    (const char* args);  // [Phase 2 단계 F]


// 명령 테이블 본체
// 마지막은 {nullptr, nullptr, nullptr}로 끝 표시
static const CliCommand s_commands[] = {
    { "list",     cmd_list,     "등록 기기 목록" },
    { "irk",      cmd_irk,      "irk <idx> — IRK 전체 출력 (디버그)" },
    { "del",      cmd_del,      "del <idx> | del all" },
    { "rename",   cmd_rename,   "rename <idx> <new_name> — 기기 이름 변경" },
    { "rssi",     cmd_rssi,     "rssi <idx> [value]" },
    { "status",   cmd_status,   "시스템 상태" },
    { "timeout",  cmd_timeout,  "timeout <sec>" },
    { "unlock",   cmd_unlock,   "수동 도어 오픈" },
    { "pair",     cmd_pair,     "페어링 모드 진입 (약어: pr)" },
    { "factory",  cmd_factory,  "factory confirm — 전체 초기화" },
    { "reboot",   cmd_reboot,   "장치 재시작 (약어: rb)" },
    { "loglevel", cmd_loglevel, "loglevel [0-5] (약어: ll)" },
    { "wifi",     cmd_wifi,     "wifi [show pw|ssid <s>|pw <s>|channel <N>|stealth on|off|reset]" },
    { "ver",      cmd_ver,      "펌웨어 버전" },
    { "help",     cmd_help,     "명령 목록" },
    { nullptr, nullptr, nullptr }
};


// ═══════════════════════════════════════════════════════════
//  입력 버퍼 상태
// ═══════════════════════════════════════════════════════════
static bool   s_active   = false;   // 첫 입력 감지 후 true
static char   s_buf[128] = {0};     // 입력 라인 버퍼
static size_t s_len      = 0;       // 현재 입력 길이


// ═══════════════════════════════════════════════════════════
//  CLI 응답 출력 헬퍼
// ═══════════════════════════════════════════════════════════
//  CLI 응답 출력 헬퍼
// ═══════════════════════════════════════════════════════════
// 일반 로그는 fable_log() 통해 Queue로 가지만, CLI 응답은
// 즉각성이 중요하므로 Serial.print 직접 호출.
//
// [Phase 2 단계 E] 웹 모드 지원
//   웹에서 호출된 명령의 출력은 Serial이 아닌 fable_log()로 리디렉션하여
//   SSE 로그 스트림에 섞여 나오게 함. s_web_mode 플래그로 전환.
//   fable_log()는 log_sse_push도 트리거하므로 자동으로 웹에 전달됨.
static bool s_web_mode = false;

static void cli_send(const char* msg) {
    if (s_web_mode) {
        // 웹 모드: fable_log 경유 → Serial + SSE 모두에 전달됨
        // 원본에 \r\n이 있으면 그대로, 없으면 \n 추가
        size_t len = strlen(msg);
        if (len > 0 && msg[len-1] != '\n') {
            fable_log("%s\n", msg);
        } else {
            fable_log("%s", msg);
        }
    } else {
        Serial.print(msg);
    }
}

static void cli_sendf(const char* fmt, ...) {
    char buf[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (s_web_mode) {
        size_t len = strlen(buf);
        if (len > 0 && buf[len-1] != '\n') {
            fable_log("%s\n", buf);
        } else {
            fable_log("%s", buf);
        }
    } else {
        Serial.print(buf);
    }
}


// ═══════════════════════════════════════════════════════════
//  명령 디스패처 (문자열 → 함수 포인터 호출)
// ═══════════════════════════════════════════════════════════
static void dispatch_command(const char* line) {
    if (!line || !*line) return;

    // 원본 보존을 위해 로컬 버퍼에 복사 (strtok이 원본을 변형하므로)
    char cmd_buf[128];
    strncpy(cmd_buf, line, sizeof(cmd_buf) - 1);
    cmd_buf[sizeof(cmd_buf) - 1] = '\0';

    // 첫 공백 전까지 = 명령, 나머지 = 인자
    char* cmd  = strtok(cmd_buf, " ");
    char* args = strtok(nullptr, "");       // 두 번째 호출은 빈 구분자 = 나머지 전체
    if (!cmd) return;
    if (!args) args = (char*)"";

    // 약어 처리 (2글자 약어를 풀네임으로 치환)
    if      (strcmp(cmd, "ll") == 0) cmd = (char*)"loglevel";
    else if (strcmp(cmd, "ls") == 0) cmd = (char*)"list";
    else if (strcmp(cmd, "rb") == 0) cmd = (char*)"reboot";
    else if (strcmp(cmd, "ul") == 0) cmd = (char*)"unlock";
    else if (strcmp(cmd, "pr") == 0) cmd = (char*)"pair";

    // 테이블 선형 검색 (14개 명령이라 충분히 빠름)
    for (int i = 0; s_commands[i].cmd; i++) {
        if (strcmp(cmd, s_commands[i].cmd) == 0) {
            s_commands[i].func(args);
            return;
        }
    }
    cli_sendf("Unknown command: '%s'. Type 'help'.\r\n", cmd);
}


// ═══════════════════════════════════════════════════════════
//  초기화 / 입력 루프
// ═══════════════════════════════════════════════════════════
void serial_cli_init() {
    // NVS 복원 등 초기 작업은 .ino의 setup()에서 처리됨
    DBG("[CLI] Serial CLI init OK\n");
}

// loop()에서 매 순회마다 호출.
// Serial 버퍼의 문자들을 비블로킹으로 하나씩 처리.
void serial_cli_task() {
    while (Serial.available()) {
        char c = (char)Serial.read();

        // ── 첫 입력 감지 ──────────────────────────────────
        // 부팅 후 첫 문자가 들어오면 배너+프롬프트 표시
        if (!s_active) {
            s_active = true;
            Serial.print("\r\n[USB] FABLE-DP v" FW_VERSION
                         " (USB Serial CLI)\r\nFABLE-DP > ");
            s_len = 0;
            memset(s_buf, 0, sizeof(s_buf));

            // 첫 문자가 엔터가 아니면 버퍼에 넣고 화면에 에코
            if (c != '\r' && c != '\n') {
                Serial.write(c);
                if (s_len < sizeof(s_buf) - 1)
                    s_buf[s_len++] = c;
            }
            continue;
        }

        // ── 엔터: 명령 실행 ──────────────────────────────
        if (c == '\r' || c == '\n') {
            Serial.print("\r\n");
            s_buf[s_len] = '\0';

            if (s_len > 0) dispatch_command(s_buf);

            // 다음 명령을 위해 버퍼 리셋
            s_len = 0;
            memset(s_buf, 0, sizeof(s_buf));
            cli_send("\r\nFABLE-DP > ");
        }
        // ── Backspace: 한 글자 삭제 ─────────────────────
        else if (c == '\b' || c == 0x7F) {
            if (s_len > 0) {
                s_len--;
                Serial.print("\b \b");   // 커서 뒤로, 공백, 커서 뒤로
            }
        }
        // ── 일반 문자: 버퍼에 추가 + 에코 ────────────────
        else {
            if (s_len < sizeof(s_buf) - 1) {
                s_buf[s_len++] = c;
                Serial.write(c);
            }
        }
    }
}


// ═══════════════════════════════════════════════════════════
//  명령 구현들
// ═══════════════════════════════════════════════════════════

// ── loglevel [0-5] : 로그 레벨 조정 ──────────────────────
static void cmd_loglevel(const char* args) {
    const char* names[] = {"없음", "에러", "정보", "디버그", "상세", "전체"};
    if (strlen(args) == 0) {
        // 인자 없으면 현재 값 표시
        cli_sendf("현재 로그 레벨: %d (%s)\r\n",
                  g_fable_log_level,
                  g_fable_log_level <= 5 ? names[g_fable_log_level] : "?");
        cli_send("  0=없음  1=에러  2=정보  3=디버그  4=상세  5=전체(NON-RPA포함)\r\n");
        return;
    }
    int lv = atoi(args);
    if (lv < 0 || lv > 5) {
        cli_send("범위: 0~5\r\n");
        return;
    }
    g_fable_log_level = (uint8_t)lv;
    cli_sendf("로그 레벨 → %d (%s)\r\n", lv, names[lv]);
}

// ── irk <idx> : IRK 전체 바이트 출력 (디버그용) ──────────
static void cmd_irk(const char* args) {
    int idx = atoi(args);
    if (idx < 0 || idx >= MAX_DEVICE_NUM ||
        g_devices[idx].valid != 0xFF) {
        cli_send("Invalid slot.\r\n");
        return;
    }
    cli_sendf("\r\n[%02d] IRK (16 bytes, little-endian):\r\n", idx);
    for (int i = 0; i < 16; i++) {
        cli_sendf("%02X ", g_devices[idx].irk[i]);
        if (i == 7) cli_send("\r\n");   // 8바이트마다 줄바꿈
    }
    cli_send("\r\n");
    // Identity Address (Little-Endian → 역순 출력)
    cli_sendf("ID Addr: %02X:%02X:%02X:%02X:%02X:%02X\r\n",
              g_devices[idx].id_addr[5], g_devices[idx].id_addr[4],
              g_devices[idx].id_addr[3], g_devices[idx].id_addr[2],
              g_devices[idx].id_addr[1], g_devices[idx].id_addr[0]);
    cli_sendf("RSSI threshold: %d dBm\r\n", g_devices[idx].rssi_threshold);
    cli_sendf("Label: %s\r\n", g_devices[idx].label);
}

// ── list : 등록 기기 목록 (가장 자주 쓰는 명령) ──────────
static void cmd_list(const char* args) {
    cli_sendf("\r\n── Device List (%d/%d) ──\r\n",
              g_valid_count, MAX_DEVICE_NUM);

    bool any = false;
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) continue;
        any = true;

        // 2줄 포맷: 이름 강조 + 세부 정보 들여쓰기
        cli_sendf("[%02d] %s\r\n", i, g_devices[i].label);

        // RSSI 임계값 == 0 이면 "학습중" 표시
        if (g_devices[i].rssi_threshold == 0) {
            cli_sendf("     IRK:%02X%02X..%02X%02X  RSSI:학습중..  Near:%d\r\n",
                      g_devices[i].irk[0], g_devices[i].irk[1],
                      g_devices[i].irk[14], g_devices[i].irk[15],
                      g_states[i].near);
        } else {
            cli_sendf("     IRK:%02X%02X..%02X%02X  RSSI:%3ddBm  Near:%d\r\n",
                      g_devices[i].irk[0], g_devices[i].irk[1],
                      g_devices[i].irk[14], g_devices[i].irk[15],
                      g_devices[i].rssi_threshold,
                      g_states[i].near);
        }
    }
    if (!any) cli_send("(empty)\r\n");
}

// ── del <idx> / del all : 기기 삭제 ──────────────────────
static void cmd_del(const char* args) {
    if (strcmp(args, "all") == 0) {
        registry_delete_all();            // 이 함수는 재부팅함 (리턴 안 함)
        NimBLEDevice::deleteAllBonds();
        cli_send("All devices deleted.\r\n");
    } else {
        int idx = atoi(args);
        if (idx < 0 || idx >= MAX_DEVICE_NUM) {
            cli_send("Invalid index.\r\n");
            return;
        }
        if (registry_delete((uint8_t)idx))
            cli_sendf("Slot %d deleted.\r\n", idx);
        else
            cli_sendf("Slot %d is empty.\r\n", idx);
    }
}

// ── rename <idx> <name> : 기기 레이블 변경 ──────────────
// 한글 UTF-8 지원. 공백 포함 이름 가능.
static void cmd_rename(const char* args) {
    if (!args || !*args) {
        cli_send("Usage: rename <idx> <new_name>\r\n");
        return;
    }

    // 첫 공백 위치로 idx와 name 분리
    const char* space = strchr(args, ' ');
    if (!space) {
        cli_send("Usage: rename <idx> <new_name>\r\n");
        return;
    }

    int idx = atoi(args);
    if (idx < 0 || idx >= MAX_DEVICE_NUM ||
        g_devices[idx].valid != 0xFF) {
        cli_send("Invalid slot.\r\n");
        return;
    }

    // 공백 건너뛰어 실제 이름 시작 위치 찾기
    const char* new_name = space + 1;
    while (*new_name == ' ') new_name++;
    if (!*new_name) {
        cli_send("Name cannot be empty.\r\n");
        return;
    }

    if (registry_set_label((uint8_t)idx, new_name))
        cli_sendf("Slot %d renamed to '%s'\r\n", idx, g_devices[idx].label);
    else
        cli_send("Rename failed.\r\n");
}

// ── rssi <idx> [value] : RSSI 임계값 조회/설정 ──────────
// 값 생략 시 현재값 표시, 지정 시 수동 설정
static void cmd_rssi(const char* args) {
    char buf[32];
    strncpy(buf, args, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char* idx_s = strtok(buf, " ");
    char* val_s = strtok(nullptr, "");

    if (!idx_s) {
        cli_send("Usage: rssi <idx> [value]\r\n");
        return;
    }

    int idx = atoi(idx_s);
    if (idx < 0 || idx >= MAX_DEVICE_NUM ||
        g_devices[idx].valid != 0xFF) {
        cli_send("Invalid slot.\r\n");
        return;
    }

    if (val_s) {
        int v = atoi(val_s);
        registry_update_rssi((uint8_t)idx, (int8_t)v);
        cli_sendf("Slot %d RSSI threshold → %d dBm\r\n", idx, v);
    } else {
        cli_sendf("Slot %d RSSI threshold = %d dBm\r\n",
                  idx, g_devices[idx].rssi_threshold);
    }
}

// ── status : 시스템 상태 대시보드 ──────────────────────
static void cmd_status(const char* args) {
    // 로그 큐 상태는 외부 extern (순환 의존 피하기 위함)
    extern uint32_t log_queue_waiting();
    extern uint32_t log_queue_dropped();

    cli_sendf("\r\n── System Status ──\r\n");
    cli_sendf("FW      : %s (%s)\r\n", FW_VERSION, FW_DATE);
    cli_sendf("Uptime  : %lu sec\r\n", utils_uptime_sec());
    cli_sendf("Devices : %d / %d\r\n", g_valid_count, MAX_DEVICE_NUM);
    cli_sendf("Heap    : %d bytes free\r\n", ESP.getFreeHeap());
    cli_sendf("Door    : %s\r\n",
              door_ctrl_is_locked() ? "LOCKED(cooldown)" : "READY");
    cli_sendf("Timeout : %d sec\r\n", door_ctrl_get_timeout());

    // 어느 슬롯이든 Near 상태인지 빠르게 체크
    bool any_near = false;
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid == 0xFF && g_states[i].near) {
            any_near = true;
            break;
        }
    }
    cli_sendf("Near    : %s\r\n", any_near ? "YES" : "NO");
    cli_sendf("LogQ    : %lu waiting, %lu dropped\r\n",
              log_queue_waiting(), log_queue_dropped());
}

// ── timeout <sec> : 도어 쿨다운 시간 설정 (NVS 저장) ────
static void cmd_timeout(const char* args) {
    if (strlen(args) == 0) {
        cli_sendf("timeout = %d sec\r\n", door_ctrl_get_timeout());
        return;
    }
    int v = atoi(args);
    if (v < 1 || v > 3600) {
        cli_send("Range: 1~3600 sec\r\n");
        return;
    }
    door_ctrl_set_timeout((uint8_t)v);

    // NVS에도 저장 → 재부팅 후에도 유지
    Preferences p;
    p.begin(NVS_NAMESPACE, false);
    p.putUInt(NVS_KEY_TIMEOUT, (uint32_t)v);
    p.end();
    cli_sendf("Door retry timeout → %d sec\r\n", v);
}

// ── unlock : 수동 도어 오픈 (쿨다운 무시) ──────────────
static void cmd_unlock(const char* args) {
    cli_send("Door OPEN (forced)\r\n");
    door_ctrl_open_force();
}

// ── pair : 페어링 모드 진입 (CLI로 트리거) ─────────────
static void cmd_pair(const char* args) {
    if (g_pairing_mode) {
        cli_send("이미 Pairing Mode 중입니다.\r\n");
        return;
    }
    if (g_device_connected) {
        cli_send("연결 중에는 페어링 모드 진입 불가.\r\n");
        return;
    }

    // .ino의 페어링 타이머 리셋
    extern void pairing_timer_reset();
    pairing_timer_reset();

    g_pairing_mode = true;
    server_set_pairing_mode(true);
    sys_event(EVT_PAIRING_START);

    cli_sendf("Pairing Mode ON (timeout=%ds)\r\n", PAIRING_TIMEOUT_SEC);
    DBGE("[CLI] Pairing Mode ON\n");
}

// ── factory confirm : 공장 초기화 (3단계 확인) ──────────
static void cmd_factory(const char* args) {
    if (strcmp(args, "confirm") == 0) {
        // 3단계 순차 실행
        cli_send("\r\n[1/3] Deleting device list...  ");
        registry_delete_all();            // NVS 전체 포맷 + 재부팅 (이 함수는 리턴 안 함)
        cli_send("OK\r\n");

        cli_send("[2/3] Removing BLE bonds...     ");
        NimBLEDevice::deleteAllBonds();
        cli_send("OK\r\n");

        cli_send("[3/3] Restoring parameters...   ");
        Preferences p;
        p.begin(NVS_NAMESPACE, false);
        p.putUInt(NVS_KEY_TIMEOUT, DOOR_RETRY_TIMEOUT);
        p.end();
        cli_send("OK\r\n");

        cli_send("\r\nFactory Reset complete. Rebooting in 3s...\r\n");
        delay(3000);
        utils_reboot("factory reset");
    } else {
        cli_send("\r\n[!] WARNING: All devices & RSSI will be erased.\r\n");
        cli_send("    Type 'factory confirm' to proceed.\r\n");
    }
}

// ── reboot : 단순 재부팅 ────────────────────────────────
static void cmd_reboot(const char* args) {
    cli_send("Rebooting...\r\n");
    delay(300);
    utils_reboot("CLI reboot command");
}

// ── ver : 펌웨어 버전 ───────────────────────────────────
static void cmd_ver(const char* args) {
    cli_sendf("FABLE-DP v%s (%s)\r\n", FW_VERSION, FW_DATE);
}

// ── help : 전체 명령 목록 ───────────────────────────────
static void cmd_help(const char* args) {
    cli_send("\r\n── Commands ──\r\n");
    for (int i = 0; s_commands[i].cmd; i++) {
        cli_sendf("  %-10s %s\r\n",
                  s_commands[i].cmd, s_commands[i].help);
    }
    cli_send("\r\nAliases: ll=loglevel, ls=list, rb=reboot, ul=unlock, pr=pair\r\n");
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2 단계 F] wifi 명령 — WiFi AP 설정 관리
// ═══════════════════════════════════════════════════════════
//
// 서브커맨드:
//   wifi                    — 현재 설정 표시 (비밀번호는 마스킹)
//   wifi show pw            — 비밀번호 노출 (복구용)
//   wifi ssid <new>         — SSID 변경 (재부팅 필요)
//   wifi pw <new>           — 비밀번호 변경
//   wifi channel <1-13>     — 채널 변경
//   wifi stealth on|off     — 스텔스 토글
//   wifi reset              — WiFi NVS만 초기화 → 재부팅
//
// [설계 결정]
//   웹 UI에서 SSID를 분실한 경우 복구 경로가 이 USB CLI.
//   "show pw" 가 없으면 비밀번호 분실 시 factory reset밖에 방법이 없음.
//   USB 접근은 물리 접근이 전제이므로 별도 인증 불요.
static void cmd_wifi(const char* args) {
    WifiConfig cfg = wifi_config_get();

    // ── 서브커맨드 없음: 현재 설정 표시 ──────────────────
    if (!args || !*args) {
        cli_send("\r\n── WiFi Config ──\r\n");
        cli_sendf("  SSID     : %s\r\n", cfg.ssid);
        // 비밀번호는 기본적으로 마스킹
        size_t pwlen = strlen(cfg.password);
        char masked[WIFI_PW_MAX + 1];
        for (size_t i = 0; i < pwlen && i < WIFI_PW_MAX; i++) masked[i] = '*';
        masked[pwlen > WIFI_PW_MAX ? WIFI_PW_MAX : pwlen] = '\0';
        cli_sendf("  Password : %s (%u chars)\r\n", masked, (unsigned)pwlen);
        cli_sendf("  Channel  : %u\r\n", cfg.channel);
        cli_sendf("  Hidden   : %s\r\n", cfg.hidden ? "YES (stealth)" : "NO");

        // 기본값 힌트
        char def_ssid[WIFI_SSID_MAX + 1];
        wifi_config_make_default_ssid(def_ssid, sizeof(def_ssid));
        if (strcmp(cfg.ssid, def_ssid) == 0) {
            cli_send("\r\n  (SSID is default)\r\n");
        }
        cli_send("\r\nTip: 'wifi show pw' to reveal password.\r\n");
        return;
    }

    // ── 서브커맨드 파싱 ────────────────────────────────
    // args를 복사해서 strtok (원본 파괴 방지)
    char buf[128];
    strncpy(buf, args, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char* sub = strtok(buf, " ");
    char* val = strtok(nullptr, "");   // 나머지 전체 (공백 포함 가능)
    if (!sub) return;

    // ── show pw : 비밀번호 노출 ────────────────────────
    if (strcmp(sub, "show") == 0 && val && strcmp(val, "pw") == 0) {
        cli_sendf("Password: %s\r\n", cfg.password);
        return;
    }

    // ── ssid <new> ─────────────────────────────────────
    if (strcmp(sub, "ssid") == 0) {
        if (!val || !*val) {
            cli_send("Usage: wifi ssid <new_ssid>\r\n");
            return;
        }
        const char* err = nullptr;
        if (!wifi_config_validate_ssid(val, &err)) {
            cli_sendf("Invalid SSID: %s\r\n", err);
            return;
        }
        strncpy(cfg.ssid, val, WIFI_SSID_MAX);
        cfg.ssid[WIFI_SSID_MAX] = '\0';
        if (wifi_config_save(cfg)) {
            cli_sendf("SSID updated → '%s'. Rebooting in 3s...\r\n", cfg.ssid);
            delay(3000);
            utils_reboot("cli wifi ssid");
        } else {
            cli_send("Save failed.\r\n");
        }
        return;
    }

    // ── pw <new> ───────────────────────────────────────
    if (strcmp(sub, "pw") == 0) {
        if (!val || !*val) {
            cli_send("Usage: wifi pw <new_password>  (8-63 chars, ASCII)\r\n");
            return;
        }
        const char* err = nullptr;
        if (!wifi_config_validate_password(val, &err)) {
            cli_sendf("Invalid password: %s\r\n", err);
            return;
        }
        strncpy(cfg.password, val, WIFI_PW_MAX);
        cfg.password[WIFI_PW_MAX] = '\0';
        if (wifi_config_save(cfg)) {
            cli_send("Password updated. Rebooting in 3s...\r\n");
            delay(3000);
            utils_reboot("cli wifi pw");
        } else {
            cli_send("Save failed.\r\n");
        }
        return;
    }

    // ── channel <1-13> ─────────────────────────────────
    if (strcmp(sub, "channel") == 0) {
        if (!val || !*val) {
            cli_send("Usage: wifi channel <1-13>\r\n");
            return;
        }
        int ch = atoi(val);
        const char* err = nullptr;
        if (!wifi_config_validate_channel(ch, &err)) {
            cli_sendf("%s\r\n", err);
            return;
        }
        cfg.channel = (uint8_t)ch;
        if (wifi_config_save(cfg)) {
            cli_sendf("Channel → %d. Rebooting in 3s...\r\n", ch);
            delay(3000);
            utils_reboot("cli wifi channel");
        } else {
            cli_send("Save failed.\r\n");
        }
        return;
    }

    // ── stealth on|off ─────────────────────────────────
    if (strcmp(sub, "stealth") == 0) {
        if (!val) {
            cli_send("Usage: wifi stealth on|off\r\n");
            return;
        }
        if (strcmp(val, "on") == 0) {
            cfg.hidden = 1;
        } else if (strcmp(val, "off") == 0) {
            cfg.hidden = 0;
        } else {
            cli_send("Usage: wifi stealth on|off\r\n");
            return;
        }
        if (wifi_config_save(cfg)) {
            cli_sendf("Stealth → %s. Rebooting in 3s...\r\n", val);
            if (cfg.hidden) {
                cli_sendf("  (Remember SSID '%s' — WiFi list will not show it)\r\n",
                          cfg.ssid);
            }
            delay(3000);
            utils_reboot("cli wifi stealth");
        } else {
            cli_send("Save failed.\r\n");
        }
        return;
    }

    // ── reset ──────────────────────────────────────────
    if (strcmp(sub, "reset") == 0) {
        cli_send("Resetting WiFi config to defaults...\r\n");
        wifi_config_reset();
        cli_send("Done. Rebooting in 2s...\r\n");
        delay(2000);
        utils_reboot("cli wifi reset");
        return;
    }

    // ── unknown ────────────────────────────────────────
    cli_sendf("Unknown wifi subcommand: '%s'\r\n", sub);
    cli_send("Try: wifi | wifi show pw | wifi ssid <s> | wifi pw <s> |\r\n");
    cli_send("     wifi channel <N> | wifi stealth on|off | wifi reset\r\n");
}


// ═══════════════════════════════════════════════════════════
//  [Phase 2 단계 E] 웹 CLI 진입점 구현
// ═══════════════════════════════════════════════════════════
//
// wifi_portal의 /api/cli/exec 핸들러가 호출.
// dispatch_command()를 재사용하면서 출력만 SSE 방향으로 리디렉션.
//
// [주의]
//   dispatch_command() 실행 중에 cli_send/cli_sendf가 호출되면
//   s_web_mode 플래그를 보고 분기. 명령 실행이 동기적이므로
//   중첩 호출이나 경쟁 상태 걱정 없음.
//
//   단, 명령 중에 utils_reboot()가 호출되면 (factory, reboot 명령 등)
//   리턴 안 하고 바로 재부팅 → s_web_mode 복구 못 하지만 어차피 재부팅
//   하므로 문제 없음.
void serial_cli_exec_from_web(const char* line) {
    if (!line || !*line) return;

    // 입력 에코 — 웹 터미널에서 사용자가 뭘 입력했는지 확인하기 위함
    // "> " 접두어로 일반 로그와 구분
    fable_log("> %s\n", line);

    // 웹 모드로 전환 → cli_send/sendf가 fable_log 경로로
    s_web_mode = true;
    dispatch_command(line);
    s_web_mode = false;
}
