/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  device_registry.cpp — NVS 기반 기기 등록소 구현
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [NVS 사용 패턴]
 *
 *    Arduino 의 Preferences 라이브러리로 NVS 를 감쌉니다:
 *      prefs.begin(namespace, false) : 네임스페이스 열기 (rw)
 *      prefs.putBytes / getBytes     : 구조체 단위 저장/로드
 *      prefs.putUInt / getUInt        : 단순 정수
 *      prefs.clear()                  : 이 네임스페이스 내 모든 키 삭제
 *
 *  [각 슬롯을 별도 키로 저장하는 이유]
 *
 *    30개 슬롯을 하나의 큰 배열 (예: "all_devices") 로 저장하지 않고,
 *    "dev00", "dev01", ..., "dev29" 각각 별도 키로 저장합니다.
 *      장점 : 한 슬롯만 바뀌어도 그 키만 재기록 → Flash write 횟수 최소화
 *              (플래시 셀 수명 연장 — NVS 의 wear leveling 효과 극대화)
 *      단점 : 로딩 시 30번의 getBytes 호출 (하지만 부팅에서 1회뿐)
 *    임베디드의 일반적인 트레이드오프 — 드문 일 (로딩) 의 비용을 감수하고
 *    자주 일어나는 일 (개별 수정) 을 최적화.
 *
 *  [매직 넘버 (EEPROM_MAGIC) 의 역할]
 *
 *    NVS 의 첫 값을 읽어 기대한 매직과 비교합니다:
 *      일치     : 기존 데이터 그대로 사용
 *      불일치   : 첫 부팅 또는 구조체 레이아웃 변경 → NVS 전체 포맷
 *    펌웨어 버전 업으로 DeviceEntry 레이아웃이 바뀌면 config.h 의
 *    EEPROM_MAGIC 값을 올려주기만 하면 모든 사용자의 데이터가 자동으로
 *    초기화됩니다 (파편화된 옛 데이터 로드 시도 → crash 예방).
 * ════════════════════════════════════════════════════════════════
 */
#include "device_registry.h"
#include "utils.h"
#include <NimBLEDevice.h>
#include <nvs_flash.h>


// ═══════════════════════════════════════════════════════════
//  전역 변수 정의
// ═══════════════════════════════════════════════════════════
// 다른 모듈이 extern 으로 참조합니다. 단일 스레드 접근이 전제.
DeviceEntry g_devices[MAX_DEVICE_NUM];
DeviceState g_states[MAX_DEVICE_NUM];
uint8_t     g_rpos        = 0;       // Ring buffer 다음 위치
uint8_t     g_valid_count = 0;       // 유효 슬롯 개수 캐시

// Preferences 핸들 — 모듈 공용.
static Preferences prefs;


// ═══════════════════════════════════════════════════════════
//  내부 헬퍼 — NVS 키 생성
// ═══════════════════════════════════════════════════════════
//
// 슬롯 인덱스를 "dev00", "dev01", ..., "dev29" 로 변환.
// NVS 키는 최대 15 bytes 제한이 있으며, 우리는 5 bytes 로 충분.
static void make_key(char* buf, uint8_t idx) {
    snprintf(buf, 8, "%s%02d", NVS_KEY_DEV_PREFIX, idx);
}


// ═══════════════════════════════════════════════════════════
//  초기화 — NVS 에서 모든 슬롯 로드
// ═══════════════════════════════════════════════════════════
//
// setup() 에서 한 번 호출하며, 이 함수가 끝나면 다른 모듈이 바로
// g_devices[] / g_states[] 를 참조할 수 있습니다.
void registry_init() {
    // 네임스페이스 열기 (두 번째 인자 false = read-write).
    // "fable_dp" 네임스페이스는 이 모듈만 사용. WiFi 쪽은 "fable_wifi".
    prefs.begin(NVS_NAMESPACE, false);

    // ── 매직 넘버 검증 ────────────────────────────────────
    // 첫 부팅 또는 펌웨어 버전업으로 레이아웃이 바뀌면 여기서 포맷.
    uint32_t magic = prefs.getUInt(NVS_KEY_MAGIC, 0);
    if (magic != EEPROM_MAGIC) {
        DBG("[REG] Magic mismatch (0x%08X). Initializing NVS...\n", magic);
        prefs.clear();                            // fable_dp 네임스페이스 내 모든 키 삭제
        prefs.putUInt(NVS_KEY_MAGIC, EEPROM_MAGIC); // 새 매직 기록
    }

    // ── Ring buffer 위치 복원 ─────────────────────────────
    g_rpos = (uint8_t)prefs.getUInt(NVS_KEY_RPOS, 0);
    if (g_rpos >= MAX_DEVICE_NUM) g_rpos = 0;     // 방어적 범위 체크

    // ── 모든 슬롯을 RAM 에 로드 ───────────────────────────
    g_valid_count = 0;
    char key[8];
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        make_key(key, i);
        size_t len = prefs.getBytes(key, &g_devices[i], sizeof(DeviceEntry));

        // 키가 없거나 크기 불일치 (옛 구조체 레이아웃) → 0 으로 초기화
        if (len != sizeof(DeviceEntry)) {
            memset(&g_devices[i], 0, sizeof(DeviceEntry));
        }

        // 유효 슬롯 카운트
        if (g_devices[i].valid == 0xFF) g_valid_count++;

        // 런타임 상태는 항상 0 에서 시작 (미감지)
        memset(&g_states[i], 0, sizeof(DeviceState));
    }

    DBGE("[REG] Loaded %d device(s), rpos=%d\n", g_valid_count, g_rpos);
}


// ═══════════════════════════════════════════════════════════
//  신규 기기 저장
// ═══════════════════════════════════════════════════════════
//
// [동작 순서]
//   1) 중복 검사 — 같은 IRK 가 이미 있으면 그 슬롯 반환 (재학습 허용)
//   2) 빈 슬롯 탐색 — 낮은 번호부터 valid != 0xFF 인 곳
//   3) 모두 차면 Ring Buffer — g_rpos 위치 덮어쓰기
//
// 반환 : 슬롯 번호 (0 ~ MAX_DEVICE_NUM-1). 실패 시 MAX_DEVICE_NUM 반환은
//        현재 구현에서는 절대 발생하지 않음 (Ring Buffer 로 fallback).
uint8_t registry_save_device(const uint8_t* irk, const uint8_t* id_addr) {
    // ── 1) 중복 확인 ──────────────────────────────────────
    // 이미 등록된 iPhone 을 다시 페어링하는 경우 = RSSI 재학습 목적.
    // 새 슬롯을 만들지 않고 기존 슬롯을 반환하여 레이블 등을 보존.
    uint8_t dup_idx;
    if (registry_find_irk(irk, dup_idx)) {
        DBGE("[REG] Already registered at slot %d → return existing\n", dup_idx);
        return dup_idx;
    }

    // ── 2) 빈 슬롯 탐색 ───────────────────────────────────
    uint8_t slot = MAX_DEVICE_NUM;   // 못 찾으면 MAX 유지
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) {
            slot = i;
            break;
        }
    }

    // ── 3) 빈 슬롯 없으면 Ring Buffer 로 덮어쓰기 ────────
    if (slot == MAX_DEVICE_NUM) {
        slot = g_rpos % MAX_DEVICE_NUM;
        DBGE("[REG] Full! Overwrite slot %d (ring buffer)\n", slot);
    }

    // ── 슬롯 데이터 구성 ──────────────────────────────────
    memset(&g_devices[slot], 0, sizeof(DeviceEntry));  // 잔여 데이터 완전 제거
    g_devices[slot].valid          = 0xFF;             // 유효 플래그
    g_devices[slot].rssi_threshold = 0;                // 재부팅 후 자동 학습 대기
    memcpy(g_devices[slot].irk, irk, 16);
    if (id_addr) memcpy(g_devices[slot].id_addr, id_addr, 6);
    // 기본 레이블 "DEV00", "DEV01", ... — 사용자가 CLI/웹에서 변경 가능
    snprintf(g_devices[slot].label, sizeof(g_devices[slot].label),
             "DEV%02d", slot);

    // ── NVS 즉시 기록 ─────────────────────────────────────
    char key[8];
    make_key(key, slot);
    prefs.putBytes(key, &g_devices[slot], sizeof(DeviceEntry));

    // Ring buffer 포인터 전진 — 다음 꽉 찬 상태에서 이 위치를 덮어씀
    g_rpos = (slot + 1) % MAX_DEVICE_NUM;
    prefs.putUInt(NVS_KEY_RPOS, g_rpos);

    g_valid_count++;

    DBGE("[REG] Saved new device at slot %d (total=%d)\n", slot, g_valid_count);
    return slot;
}


// ═══════════════════════════════════════════════════════════
//  RSSI 임계값 갱신
// ═══════════════════════════════════════════════════════════
//
// 학습 완료 시 자동 호출, 또는 사용자가 "재학습 요청" 시 rssi=0 으로 호출.
// 매번 NVS 쓰기가 발생하므로 고주파 호출은 피해야 합니다 (Flash 수명).
bool registry_update_rssi(uint8_t idx, int8_t rssi) {
    if (idx >= MAX_DEVICE_NUM) return false;
    if (g_devices[idx].valid != 0xFF) return false;

    g_devices[idx].rssi_threshold = rssi;

    char key[8];
    make_key(key, idx);
    prefs.putBytes(key, &g_devices[idx], sizeof(DeviceEntry));

    DBG("[REG] RSSI updated slot %d → %d dBm\n", idx, rssi);
    return true;
}


// ═══════════════════════════════════════════════════════════
//  기기 레이블 갱신 (UTF-8 안전)
// ═══════════════════════════════════════════════════════════
//
// UTF-8 인코딩 규칙 :
//   0xxxxxxx                                  — ASCII (1 byte)
//   110xxxxx 10xxxxxx                         — 2-byte (라틴 확장)
//   1110xxxx 10xxxxxx 10xxxxxx                — 3-byte (한글, CJK)
//   11110xxx 10xxxxxx 10xxxxxx 10xxxxxx       — 4-byte (이모지 등)
//
//   10xxxxxx 로 시작하는 바이트는 "continuation byte" (연속 바이트) 로,
//   문자의 중간 부분입니다. 여기서 자르면 글자 깨짐.
//
// 알고리즘 :
//   len 이 LABEL_MAX-1 (null 위한 1 byte 확보) 을 초과하면 len = LABEL_MAX-1 로.
//   그 다음 (label[len] & 0xC0) == 0x80 이 참이면 len 을 한 바이트씩 감소.
//   → continuation 바이트에서 벗어나 "문자 경계" 로 물러남.
bool registry_set_label(uint8_t idx, const char* label) {
    if (idx >= MAX_DEVICE_NUM) return false;
    if (g_devices[idx].valid != 0xFF) return false;
    if (!label || !*label) return false;

    // 1) 우선 단순 길이 제한 적용 (null 자리 1 byte 확보)
    size_t len = strlen(label);
    if (len > LABEL_MAX - 1) len = LABEL_MAX - 1;

    // 2) UTF-8 문자 경계로 후퇴
    //    0xC0 = 11000000, 0x80 = 10000000 → continuation 비트 패턴 검사
    while (len > 0 && (label[len] & 0xC0) == 0x80) len--;

    // 3) 버퍼 전체 클리어 후 len 바이트 복사 (null 자동 보장)
    memset(g_devices[idx].label, 0, LABEL_MAX);
    memcpy(g_devices[idx].label, label, len);

    // 4) NVS 반영
    char key[8];
    make_key(key, idx);
    prefs.putBytes(key, &g_devices[idx], sizeof(DeviceEntry));

    DBGE("[REG] Label set slot %d → '%s'\n", idx, g_devices[idx].label);
    return true;
}


// ═══════════════════════════════════════════════════════════
//  특정 슬롯 삭제
// ═══════════════════════════════════════════════════════════
//
// 해당 슬롯의 RAM + NVS 를 모두 초기화. valid 는 0x00 으로 설정되어
// "삭제됨" 상태로 남습니다 (빈 슬롯과 구분 필요 없으므로 사실상 동일).
bool registry_delete(uint8_t idx) {
    if (idx >= MAX_DEVICE_NUM) return false;
    if (g_devices[idx].valid != 0xFF) return false;

    memset(&g_devices[idx], 0, sizeof(DeviceEntry));
    memset(&g_states[idx],  0, sizeof(DeviceState));

    char key[8];
    make_key(key, idx);
    prefs.putBytes(key, &g_devices[idx], sizeof(DeviceEntry));

    if (g_valid_count > 0) g_valid_count--;
    DBG("[REG] Deleted slot %d\n", idx);
    return true;
}


// ═══════════════════════════════════════════════════════════
//  전체 초기화 (NVS 포맷 + NimBLE 본드 삭제 + 재부팅)
// ═══════════════════════════════════════════════════════════
//
// [registry_delete(모든 슬롯) 과의 차이]
//   - nvs_flash_erase() 로 NVS *파티션 전체* 포맷 → 매직 넘버까지 사라짐
//   - NimBLE::deleteAllBonds 까지 함께 호출하면 iPhone 측 "내 기기"
//     목록의 잔여 본드 정보도 정리됩니다
//   - 재부팅 시 registry_init 가 "첫 부팅" 으로 인식 → 깨끗한 초기 상태
//
// [호출 경로]
//   - CLI `factory` 명령 (관리자 수동)
//   - 웹 API /api/sys/factory_all (Phase 2)
//   - 물리 학습키 10초 장눌림 (LONGKEY_SEC)
//
// [주의] 이 함수는 리턴하지 않습니다 (utils_reboot 호출).
void registry_delete_all() {
    DBGE("[REG] NVS 전체 포맷 → 재부팅\n");
    delay(200);                // 비동기 로그 플러시 대기
    nvs_flash_erase();         // NVS 파티션 포맷
    nvs_flash_init();          // 재초기화 (다음 부팅 대비)
    utils_reboot("del all");   // 여기서 종료 (return 안 함)
}


// ═══════════════════════════════════════════════════════════
//  IRK 로 슬롯 찾기 (선형 검색)
// ═══════════════════════════════════════════════════════════
//
// 30개 규모라 선형 검색으로 충분 (해시 테이블은 과함).
// 사용처:
//   - registry_save_device() : 중복 등록 방지
//   - ble_server 의 onAuthenticationComplete() : 연결 후 기기 식별
bool registry_find_irk(const uint8_t* irk, uint8_t& idx) {
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) continue;
        if (memcmp(g_devices[i].irk, irk, 16) == 0) {
            idx = i;
            return true;
        }
    }
    return false;
}


// ═══════════════════════════════════════════════════════════
//  디버그 목록 출력
// ═══════════════════════════════════════════════════════════
//
// CLI 의 `list` 명령은 serial_cli 에서 별도 포맷팅합니다.
// 이 함수는 순수 디버그용 (registry 내부 덤프 확인).
void registry_print_all() {
    DBGE("[REG] ── Device List (%d registered) ──\n", g_valid_count);
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) continue;
        DBGE("[REG] [%02d] IRK:%02X%02X..%02X%02X "
             "ID:%02X:%02X:%02X:%02X:%02X:%02X "
             "RSSI:%3ddBm Label:%s\n",
             i,
             g_devices[i].irk[0],  g_devices[i].irk[1],
             g_devices[i].irk[14], g_devices[i].irk[15],
             // id_addr 은 little-endian 저장 → 사람이 읽는 순서로 뒤집어 출력
             g_devices[i].id_addr[5], g_devices[i].id_addr[4],
             g_devices[i].id_addr[3], g_devices[i].id_addr[2],
             g_devices[i].id_addr[1], g_devices[i].id_addr[0],
             g_devices[i].rssi_threshold,
             g_devices[i].label);
    }
}


// ═══════════════════════════════════════════════════════════
//  스캔 플래그 초기화
// ═══════════════════════════════════════════════════════════
//
// 매 스캔 주기 시작 직전에 호출. 이번 주기에 보이는 기기만 scan_seen
// = true 로 업데이트되고, 주기 종료 시점에 false 인 기기는 "이번에 못 봤다"
// 로 판단해 miss_timer 를 증가시킵니다.
void registry_clear_scan_flags() {
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        g_states[i].scan_seen = false;
    }
}


// ═══════════════════════════════════════════════════════════
//  유효 기기 수 조회
// ═══════════════════════════════════════════════════════════
uint8_t registry_valid_count() {
    return g_valid_count;
}
