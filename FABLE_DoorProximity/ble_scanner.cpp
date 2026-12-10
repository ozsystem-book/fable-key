/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  ble_scanner.cpp — Passive BLE Scanner + IRK 기반 신원 해석
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 *
 *  Target: NimBLE-Arduino 2.5.0, Arduino-ESP32 3.3.x
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 파일의 핵심 — RPA 해석 알고리즘]
 *
 *    BLE Spec v5.x 의 Resolvable Private Address 정의:
 *
 *        RPA  = [ prand (3 bytes) || hash (3 bytes) ]
 *        hash = AES-128(IRK, padding || prand) 의 하위 24 비트
 *
 *    여기서:
 *      - IRK     : 16 바이트 비밀 키. iPhone 이 페어링 시 우리에게 공유.
 *      - padding : 0 으로 채운 13 바이트
 *      - prand   : RPA 의 상위 3 바이트
 *
 *    검증 과정:
 *      1) RPA 의 prand 3 바이트 추출
 *      2) 해당 기기의 IRK 로 AES-128 계산
 *      3) 결과의 하위 24 비트가 RPA 의 hash 3 바이트와 일치하면 "내 기기"
 *
 *  [엔디안 주의]
 *    BLE 주소는 Little-Endian, AES 키는 Big-Endian 순서로 주입해야 합니다.
 *    아래 구현은 irk_be[] 변수로 16 바이트를 역순으로 뒤집어 사용합니다.
 *    이 한 줄을 놓치면 아무리 코드가 맞아도 resolve 가 실패합니다.
 *
 *  [NimBLE 2.x API 특이점 — 구버전과 혼동 주의]
 *    이 프로젝트는 NimBLE-Arduino 2.5.0 을 사용합니다. 다른 책/튜토리얼
 *    에서 본 1.x API 를 그대로 쓰면 컴파일 에러가 납니다. 주요 차이점:
 *      - NimBLEAdvertisedDeviceCallbacks → NimBLEScanCallbacks
 *      - onResult(NimBLEAdvertisedDevice) → onResult(NimBLEAdvertisedDevice*)
 *        (인자가 포인터로 변경 → 메서드 호출 시 `->` 사용)
 *      - setAdvertisedDeviceCallbacks → setScanCallbacks
 *
 *  [WiFi Coex — 듀티 설계 근거]
 *    이 프로젝트는 WiFi AP 를 상시 운영합니다. BLE 가 2.4 GHz 를
 *    독점하면 iPhone 의 WPA2 핸드셰이크 (수십~수백 ms) 가 타임아웃
 *    되므로, SCAN_WINDOW 를 30 ms (전체 주기의 30%) 로 제한해 WiFi
 *    에게 창을 양보합니다. 자세한 근거는 config.h 의 SCAN_WINDOW
 *    주석 참조.
 * ════════════════════════════════════════════════════════════════
 */
#include "ble_scanner.h"
#include "ble_server.h"
#include "door_ctrl.h"
#include "sys_state.h"
#include "do_led.h"
#include "mbedtls/aes.h"    // ESP-IDF 내장 AES-128 구현


// ═══════════════════════════════════════════════════════════
//  RPA ↔ IRK 검증 (핵심 알고리즘)
// ═══════════════════════════════════════════════════════════

// BLE Spec: hash = ah(IRK, prand)
//   ah()는 AES-128의 특수 변형으로, ECB 모드에서
//   padding(0x00 × 13) || prand(3 bytes)를 암호화한 후
//   결과의 하위 24비트를 취하는 함수.
//
// [NimBLE IRK 바이트 순서 주의]
//   NimBLE의 ble_store에 저장된 IRK는 이미 내부적으로 swap_buf를
//   거쳐 있습니다. 하지만 AES 키로 쓰기 전에는 Big-Endian으로 뒤집어야
//   올바른 결과가 나옵니다. (BLE Spec의 ah 함수가 BE 기반)
//
// [반환값]
//   true  : 이 RPA는 주어진 IRK로부터 생성된 것
//   false : 관계 없는 RPA
static bool rpa_matches_irk(const uint8_t* addr_le,
                             const uint8_t* irk) {
    // BLE 주소는 Little-Endian으로 전달됨
    // addr_le[0..2] = hash (하위 3 bytes)
    // addr_le[3..5] = prand (상위 3 bytes)
    uint8_t prand[3] = { addr_le[3], addr_le[4], addr_le[5] };

    // prand의 상위 2비트가 "01" (= 0x40)인지 확인
    // 이게 RPA의 마크. 다른 값이면 RPA 아님 → 즉시 실패
    if ((prand[2] & 0xC0) != 0x40) return false;

    // ── AES 입력 평문 구성 ────────────────────────────────
    // 16바이트 블록: [0 padding × 13] [prand 3 bytes (big-endian)]
    // BLE Spec 기준: prand[2]가 MSB, prand[0]이 LSB (big-endian)
    uint8_t plaintext[16] = {0};
    plaintext[13] = prand[2];   // MSB
    plaintext[14] = prand[1];
    plaintext[15] = prand[0];   // LSB

    // ── IRK 엔디안 변환 ───────────────────────────────────
    // 저장된 IRK (Little-Endian) → AES 입력 (Big-Endian)
    uint8_t irk_be[16];
    for (int i = 0; i < 16; i++) irk_be[i] = irk[15-i];

    // ── AES-128 ECB 암호화 ────────────────────────────────
    // mbedtls의 AES는 ESP-IDF에 내장 (하드웨어 가속 사용 가능)
    uint8_t ciphertext[16];
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    mbedtls_aes_setkey_enc(&ctx, irk_be, 128);
    mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT,
                          plaintext, ciphertext);
    mbedtls_aes_free(&ctx);

    // ── hash 비교 ─────────────────────────────────────────
    // RPA의 하위 3 bytes (addr_le[0..2]) = ciphertext의 마지막 3 bytes
    // ciphertext는 big-endian 출력이므로 ciphertext[15]가 LSB
    return (addr_le[0] == ciphertext[15] &&
            addr_le[1] == ciphertext[14] &&
            addr_le[2] == ciphertext[13]);
}


// ═══════════════════════════════════════════════════════════
//  RSSI 학습 버퍼 (슬롯별)
// ═══════════════════════════════════════════════════════════
// 각 슬롯마다 5개 샘플을 모아서, min/max 제외한 3개의 평균을
// 임계값으로 저장. 이상치 제거 효과 있음.
struct RssiLearnBuf {
    int     buf[RSSI_LEARN_COUNT];   // 수집 중인 샘플
    uint8_t cnt;                      // 현재 수집 개수
    bool    done;                     // 학습 완료 플래그
};
static RssiLearnBuf s_learn[MAX_DEVICE_NUM];


// ═══════════════════════════════════════════════════════════
//  슬롯별 1초 캐시 (로그 폭주 방지)
// ═══════════════════════════════════════════════════════════
// 스캔 콜백은 초당 수십~수백 번 호출. 매번 로그 찍으면 터미널 도배.
// 대신 이 캐시에 최근값만 저장하고, scanner_tick()에서 1초마다
// 한 번 출력.
static struct {
    bool   seen;   // 이번 1초 내에 본 적 있는지
    int8_t rssi;   // 가장 최근 RSSI
} s_slot_cache[MAX_DEVICE_NUM];


// ═══════════════════════════════════════════════════════════
//  학습 버퍼 전체 리셋
// ═══════════════════════════════════════════════════════════
void scanner_rssi_learn_reset() {
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        s_learn[i].cnt  = 0;
        s_learn[i].done = false;
        memset(s_learn[i].buf, 0, sizeof(s_learn[i].buf));
    }
    DBG("[SCAN] RSSI learn buffer reset\n");
}


// ble_server.cpp의 페어링 모드 플래그 참조
extern bool g_pairing_mode;


// RSSI가 유효 범위 내인지 (노이즈 필터)
static bool rssi_is_valid(int rssi) {
    return (rssi >= RSSI_MIN_VALID && rssi <= RSSI_MAX_VALID);
}


// ═══════════════════════════════════════════════════════════
//  학습 샘플 추가 & 완료 시 평균 계산
// ═══════════════════════════════════════════════════════════

// [절차]
//   1) 유효 범위 체크
//   2) 버퍼에 추가
//   3) 5개 모이면 min/max 찾고, 나머지 3개 평균 계산
//   4) 임계값으로 등록 + done 플래그
//
// [min/max 제외 평균의 이점]
//   - 일시적 반사파로 생긴 이상치를 자동 배제
//   - 단순 평균보다 노이즈에 강함
//   - 중앙값(median)보다 계산 간단
static void rssi_learn_add(uint8_t slot, int rssi) {
    if (s_learn[slot].done) return;              // 이미 학습 완료

    if (!rssi_is_valid(rssi)) {
        DBG("[SCAN] RSSI %d out of range [%d~%d], skip\n",
            rssi, RSSI_MIN_VALID, RSSI_MAX_VALID);
        return;
    }

    s_learn[slot].buf[s_learn[slot].cnt++] = rssi;
    DBG("[SCAN] learn slot %d: [%d/%d] = %d dBm\n",
        slot, s_learn[slot].cnt, RSSI_LEARN_COUNT, rssi);

    // 샘플 5개 모임 → 평균 계산
    if (s_learn[slot].cnt >= RSSI_LEARN_COUNT) {
        // min, max, sum을 한 번의 패스로 계산
        int mn = s_learn[slot].buf[0];
        int mx = s_learn[slot].buf[0];
        int sum = 0;
        for (uint8_t j = 0; j < RSSI_LEARN_COUNT; j++) {
            int v = s_learn[slot].buf[j];
            if (v < mn) mn = v;
            if (v > mx) mx = v;
            sum += v;
        }

        // min, max 제외한 나머지 3개의 평균
        // 5 - 2 = 3 으로 나눔
        int avg = (sum - mn - mx) / (RSSI_LEARN_COUNT - 2);

        DBGE("[SCAN] 🎯 학습 완료 슬롯 %d: 샘플=[%d,%d,%d,%d,%d] "
             "min=%d max=%d → 평균(min/max제외)=%d dBm\n",
             slot,
             s_learn[slot].buf[0], s_learn[slot].buf[1],
             s_learn[slot].buf[2], s_learn[slot].buf[3],
             s_learn[slot].buf[4],
             mn, mx, avg);

        registry_update_rssi(slot, (int8_t)avg);   // NVS 저장
        s_learn[slot].done = true;
    }
}


// ═══════════════════════════════════════════════════════════
//  외부 API: RSSI 조회
// ═══════════════════════════════════════════════════════════

// 마지막으로 본 어떤 RPA(등록 여부 무관)의 RSSI
// 주의: 옆집 iPhone의 값으로 오염될 수 있음. 디버그 참고용.
static int8_t s_last_rpa_rssi = 0;
int8_t scanner_get_last_rssi() { return s_last_rpa_rssi; }

// 특정 슬롯(=특정 등록 기기)의 최근 RSSI
// 이 값은 해당 슬롯의 IRK로 매칭된 광고에서만 갱신되므로 오염 없음.
int8_t scanner_get_slot_rssi(uint8_t slot) {
    if (slot >= MAX_DEVICE_NUM) return 0;
    return s_slot_cache[slot].rssi;
}

// 외부에서 직접 RPA+IRK 검증 (ble_server가 OTA 주소 검증에 사용)
bool scanner_rpa_check(const uint8_t* addr_le, const uint8_t* irk) {
    return rpa_matches_irk(addr_le, irk);
}


// ═══════════════════════════════════════════════════════════
//  최근 스캔된 RPA 캐시 (IRK 역검증용)
// ═══════════════════════════════════════════════════════════
// 페어링 완료 직후 "방금 받은 IRK가 정말 방금까지 광고하던 iPhone
// 것인가?"를 검증하기 위한 캐시. 주변 BLE 기기가 많을 수 있으므로
// 여유 있게 100개 유지.
#define RPA_CACHE_SIZE  100
static struct {
    uint8_t addr[6];   // Little-Endian
    bool    valid;
} s_rpa_cache[RPA_CACHE_SIZE];
static uint8_t s_rpa_cache_idx = 0;

// 캐시에 새 RPA 추가 (Ring buffer)
static void rpa_cache_add(const uint8_t* addr_le) {
    memcpy(s_rpa_cache[s_rpa_cache_idx].addr, addr_le, 6);
    s_rpa_cache[s_rpa_cache_idx].valid = true;
    s_rpa_cache_idx = (s_rpa_cache_idx + 1) % RPA_CACHE_SIZE;
}

// 이 IRK가 캐시된 RPA들과 몇 개나 매칭되는지
// 정상 페어링: 1개 이상 매칭 (방금 그 iPhone이 광고 중이었음)
// 비정상 : 0개 (이상한 IRK, 거부해야 함)
int scanner_verify_irk_with_recent(const uint8_t* irk) {
    int cnt = 0;
    for (int i = 0; i < RPA_CACHE_SIZE; i++) {
        if (!s_rpa_cache[i].valid) continue;
        if (rpa_matches_irk(s_rpa_cache[i].addr, irk)) {
            DBG("[SCAN] 캐시 RPA %02X:%02X:%02X:%02X:%02X:%02X"
                " → IRK 매칭!\n",
                s_rpa_cache[i].addr[5], s_rpa_cache[i].addr[4],
                s_rpa_cache[i].addr[3], s_rpa_cache[i].addr[2],
                s_rpa_cache[i].addr[1], s_rpa_cache[i].addr[0]);
            cnt++;
        }
    }
    return cnt;
}


// ═══════════════════════════════════════════════════════════
//  스캔 콜백 (NimBLE 2.x 시그니처)
// ═══════════════════════════════════════════════════════════
// 주변에서 광고 하나를 수신할 때마다 onResult() 호출됨.
// 초당 수십~수백 번 호출 가능. 빠르게 처리해야 함.
class FableScanCallbacks : public NimBLEScanCallbacks {
public:
    void onResult(const NimBLEAdvertisedDevice* adv) override {

        // ── 연결 중이면 스캔 결과 무시 ───────────────────
        // 연결 중에는 BLE 스택 리소스 절약 + 연결 안정성 유지
        if (NimBLEDevice::getServer() &&
            NimBLEDevice::getServer()->getConnectedCount() > 0) return;

        NimBLEAddress addr  = adv->getAddress();
        uint8_t addr_type   = addr.getType();
        const uint8_t* raw  = addr.getVal();   // 6바이트 주소 (LE)
        int cur_rssi        = adv->getRSSI();

        // ── 주소 타입 분석 ──────────────────────────────────
        // BLE 주소 타입:
        //   PUBLIC (0x00)     : 제조사 할당 MAC
        //   RANDOM (0x01)     : iPhone의 RPA 포함
        //   PUBLIC_ID (0x02)  : NimBLE이 자동 해석한 주소
        //   RANDOM_ID (0x03)  : 같음
        //
        // RPA 판별: RANDOM 타입 + 상위 2비트가 "01"
        bool is_rpa = (addr_type == BLE_ADDR_RANDOM) &&
                      ((raw[5] & 0xC0) == 0x40);

        // NimBLE이 이미 RPA를 본드된 IRK로 자동 해석한 경우
        // 이때 주소는 원래 Identity Address로 변환되어 있음
        bool is_resolved = (addr_type == BLE_ADDR_PUBLIC_ID ||
                            addr_type == BLE_ADDR_RANDOM_ID);

        // ══════════════════════════════════════════════════════
        //  경로 1: NimBLE 자동 해석 (이미 Identity Address)
        // ══════════════════════════════════════════════════════
        if (is_resolved) {
            DBGV("[SCAN] Resolved ID(type=%d): %02X:%02X:%02X:%02X:%02X:%02X RSSI=%d\n",
                addr_type, raw[5],raw[4],raw[3],raw[2],raw[1],raw[0], cur_rssi);

            // 등록된 모든 슬롯과 Identity Address 비교
            for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
                if (g_devices[i].valid != 0xFF) continue;
                if (memcmp(raw, g_devices[i].id_addr, 6) != 0) continue;

                // ── 매칭 성공 ─────────────────────────────
                g_states[i].scan_seen  = true;
                g_states[i].miss_timer = 0;

                s_slot_cache[i].seen = true;
                s_slot_cache[i].rssi = (int8_t)cur_rssi;

                if (rssi_is_valid(cur_rssi))
                    s_last_rpa_rssi = (int8_t)cur_rssi;

                DBGV("[SCAN] ✅ ID match slot %d | RSSI=%d dBm (thr=%d)\n",
                    i, cur_rssi, g_devices[i].rssi_threshold);

                // 페어링 모드에서는 근접 판정 안 함 (도어 오픈 금지)
                if (g_pairing_mode) break;

                // RSSI 학습 (임계값 == 0일 때만)
                if (g_devices[i].rssi_threshold == 0 && !s_learn[i].done) {
                    rssi_learn_add(i, (int)cur_rssi);
                }

                // ── Near 판정 ─────────────────────────────
                // 학습 완료된 기기만 판정 (threshold != 0)
                if (g_devices[i].rssi_threshold != 0 &&
                    !g_states[i].near &&
                    rssi_is_valid(cur_rssi) &&
                    cur_rssi >= g_devices[i].rssi_threshold) {
                    DBGV("[SCAN] NEAR! slot %d (S:%d C:%d)\n",
                        i, g_devices[i].rssi_threshold, cur_rssi);
                    g_states[i].near       = true;
                    g_states[i].weak_cnt   = 0;
                    g_states[i].loss_timer = 0;
                    sys_event(EVT_SCAN_NEAR);
                    door_ctrl_open();   // 도어 오픈!
                }

                // ── 히스테리시스: Near → Far 전환 ─────────
                // 임계값보다 HYSTERESIS_DB(10dBm) 낮은 신호가
                // WEAK_SIGNAL_CNT_MAX(5회) 연속 들어오면 Far
                if (g_devices[i].rssi_threshold != 0 && g_states[i].near) {
                    if (cur_rssi < (g_devices[i].rssi_threshold - HYSTERESIS_DB)) {
                        g_states[i].weak_cnt++;
                        if (g_states[i].weak_cnt >= WEAK_SIGNAL_CNT_MAX) {
                            DBGV("[SCAN] FAR slot %d\n", i);
                            g_states[i].near     = false;
                            g_states[i].weak_cnt = 0;

                            if (!scanner_any_near())
                                sys_event(EVT_SCAN_FAR);
                        }
                    } else {
                        // 다시 강한 신호 들어옴 → 카운트 리셋
                        g_states[i].weak_cnt = 0;
                    }
                }
                break;   // 매칭 성공했으므로 루프 종료
            }
            return;   // is_resolved 처리 끝
        }

        // ══════════════════════════════════════════════════════
        //  경로 2: RPA (직접 IRK 매칭 필요)
        // ══════════════════════════════════════════════════════

        // RPA면 캐시에 저장 (페어링 시 역검증용)
        if (is_rpa) {
            if (rssi_is_valid(cur_rssi))
                s_last_rpa_rssi = (int8_t)cur_rssi;
            rpa_cache_add(raw);
        }

        // iPhone 주변 감지 (Apple Manufacturer Data = 0x004C)
        // "Nearby" 서비스로 오는 광고. 디버그 로그용.
        if (is_rpa && adv->haveManufacturerData()) {
            std::string mfr = adv->getManufacturerData();
            if (mfr.size() >= 3 &&
                (uint8_t)mfr[0] == 0x4C &&   // Apple Inc. (little-endian)
                (uint8_t)mfr[1] == 0x00 &&
                (uint8_t)mfr[2] == 0x10) {   // Nearby Action type
                // MFR 데이터를 hex 문자열로 조합 (한 번에 출력)
                char buf[80] = {0};
                int pos = 0;
                for (size_t i = 0; i < mfr.size() && pos < 60; i++)
                    pos += snprintf(buf+pos, sizeof(buf)-pos,
                                    " %02X", (uint8_t)mfr[i]);
                DBGV("[iPhone] %02X:%02X:%02X:%02X:%02X:%02X"
                    " RSSI=%d MFR(%d):%s\n",
                    raw[5],raw[4],raw[3],raw[2],raw[1],raw[0],
                    cur_rssi, (int)mfr.size(), buf);
            }
        }

        // RPA가 아니면 관심 없음 (public 주소 기기는 이 프로젝트 대상 아님)
        if (!is_rpa) {
            DBGA("[SCAN] NON-RPA type=%d: %02X:%02X:%02X:%02X:%02X:%02X RSSI=%d\n",
                addr_type,
                raw[5],raw[4],raw[3],raw[2],raw[1],raw[0],
                cur_rssi);
            return;
        }

        // ── RPA에 대해 등록된 모든 IRK로 매칭 시도 ───────
        bool any_match = false;
        for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
            if (g_devices[i].valid != 0xFF) continue;
            if (!rpa_matches_irk(raw, g_devices[i].irk)) continue;

            any_match = true;

            // ── 매칭 성공: 이 슬롯의 iPhone이 광고 중 ──
            g_states[i].scan_seen  = true;
            g_states[i].miss_timer = 0;

            s_slot_cache[i].seen = true;
            s_slot_cache[i].rssi = (int8_t)cur_rssi;

            DBGV("[SCAN] ✅ Resolved slot %d | RSSI=%d dBm (thr=%d)\n",
                i, cur_rssi, g_devices[i].rssi_threshold);

            if (g_pairing_mode) break;

            // RSSI 학습
            if (g_devices[i].rssi_threshold == 0 && !s_learn[i].done) {
                rssi_learn_add(i, (int)cur_rssi);
            }

            // Near 판정 (학습 완료된 기기만)
            if (g_devices[i].rssi_threshold != 0 &&
                !g_states[i].near &&
                cur_rssi >= g_devices[i].rssi_threshold) {
                DBGV("[SCAN] NEAR! slot %d (S:%d C:%d)\n",
                    i, g_devices[i].rssi_threshold, cur_rssi);
                g_states[i].near       = true;
                g_states[i].weak_cnt   = 0;
                g_states[i].loss_timer = 0;
                sys_event(EVT_SCAN_NEAR);
                door_ctrl_open();
            }

            // 히스테리시스 (위 경로 1과 동일 로직)
            if (g_devices[i].rssi_threshold != 0 && g_states[i].near) {
                if (cur_rssi < (g_devices[i].rssi_threshold - HYSTERESIS_DB)) {
                    g_states[i].weak_cnt++;
                    if (g_states[i].weak_cnt >= WEAK_SIGNAL_CNT_MAX) {
                        DBGV("[SCAN] FAR slot %d\n", i);
                        g_states[i].near     = false;
                        g_states[i].weak_cnt = 0;

                        if (!scanner_any_near())
                            sys_event(EVT_SCAN_FAR);
                    }
                } else {
                    if (g_states[i].weak_cnt > 0) {
                        g_states[i].weak_cnt = 0;
                    }
                }
            }
            break;   // 매칭 성공 시 나머지 슬롯 체크 불필요
        }

        // ── 등록된 기기 있는데 매칭 실패 ─────────────────
        // 대부분 "다른 사람의 iPhone" RPA
        if (!any_match && g_valid_count > 0) {
            DBGV("[SCAN] RPA %02X:%02X:%02X:%02X:%02X:%02X"
                 " → IRK 매칭 없음\n",
                 raw[5],raw[4],raw[3],raw[2],raw[1],raw[0]);
        }
    }
};

static FableScanCallbacks s_scan_cb;


// ═══════════════════════════════════════════════════════════
//  중복 광고 설정
// ═══════════════════════════════════════════════════════════
// NimBLE은 중복 RPA를 필터링할 수 있음. 우리는 기본적으로 중복
// 허용 (같은 기기의 RSSI를 여러 번 받아야 학습 가능).
static bool s_want_duplicates = false;

void scanner_set_duplicates(bool enable) {
    s_want_duplicates = enable;
    NimBLEScan* scan = NimBLEDevice::getScan();
    scan->stop();
    scan->setScanCallbacks(&s_scan_cb, s_want_duplicates);
    scan->start(0, false, false);
    DBG("[SCAN] 중복 광고 %s\n", enable ? "허용" : "제거");
}

bool scanner_get_duplicates() { return s_want_duplicates; }


// ═══════════════════════════════════════════════════════════
//  초기화
// ═══════════════════════════════════════════════════════════
void scanner_init() {
    NimBLEScan* scan = NimBLEDevice::getScan();

    // 스캔 설정
    scan->setScanCallbacks(&s_scan_cb, true);   // 중복 허용
    scan->setActiveScan(false);                  // Passive Scan
    scan->setInterval(SCAN_INTERVAL);            // 100 ms
    scan->setWindow(SCAN_WINDOW);                // 99 ms (듀티 99%)
    scan->setMaxResults(0);                      // 결과 저장 X, 콜백만

    // 학습 버퍼 초기화
    scanner_rssi_learn_reset();

    // 이미 학습된 기기는 done=true로 마킹 (재학습 안 함)
    // 학습 필요(rssi_threshold == 0)한 기기만 done=false 유지
    uint8_t learn_pending = 0;
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) continue;
        if (g_devices[i].rssi_threshold != 0) {
            s_learn[i].done = true;
        } else {
            learn_pending++;
        }
    }
    if (learn_pending > 0) {
        DBGE("[SCAN] 🎓 %d개 슬롯 RSSI 학습 대기 중 (샘플 %d개 수집 예정)\n",
             learn_pending, RSSI_LEARN_COUNT);
    }

    // 무한 스캔 시작 (0 = 끝없이, false/false = 지속형)
    bool ok = scan->start(0, false, false);
    DBGE("[SCAN] init OK. passive=true interval=%d window=%d start=%d\n",
        SCAN_INTERVAL, SCAN_WINDOW, ok);
}


// ═══════════════════════════════════════════════════════════
//  스캔 재시작 (BLE 연결 해제 후 등)
// ═══════════════════════════════════════════════════════════
void scanner_start() {
    // BT 연결 중이면 스캔 안 함 (리소스 충돌 방지)
    // disconnect 후에는 재부팅 경로로 빠지므로 여기 다시 안 옴
    if (g_device_connected) return;

    NimBLEScan* scan = NimBLEDevice::getScan();
    if (!scan->isScanning()) {
        registry_clear_scan_flags();
        scan->start(0, false, false);
    }
}


// ═══════════════════════════════════════════════════════════
//  1초 주기 tick (타이머 & 로그)
// ═══════════════════════════════════════════════════════════
void scanner_tick() {
    // ── 1) 슬롯별 RSSI 요약 출력 ────────────────────────
    // 로그 레벨 3+ 에서만 출력 (DBG 매크로)
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) continue;
        if (s_slot_cache[i].seen) {
            if (g_devices[i].rssi_threshold == 0) {
                // 아직 학습 중: 진행 상황 표시
                DBG("[SCAN] slot %d | RSSI=%d 학습중(%d/%d) Near=%d\n",
                    i, s_slot_cache[i].rssi,
                    s_learn[i].cnt, RSSI_LEARN_COUNT,
                    g_states[i].near);
            } else {
                // 학습 완료: 임계값과 함께 표시
                DBG("[SCAN] slot %d | RSSI=%d thr=%d Near=%d\n",
                    i, s_slot_cache[i].rssi,
                    g_devices[i].rssi_threshold,
                    g_states[i].near);
            }
            s_slot_cache[i].seen = false;   // 다음 1초 준비
        }
    }

    // BT 연결 중이면 이하 타이머 처리 중단
    if (g_device_connected) return;

    // ── 2) 각 슬롯의 miss/loss 타이머 처리 ──────────────
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) continue;

        if (g_states[i].near) {
            // Near 상태에서 이번 주기에 안 봤으면 miss_timer 증가
            if (!g_states[i].scan_seen) {
                g_states[i].miss_timer++;
                if (g_states[i].miss_timer >= MISS_TIMEOUT_SEC) {
                    // N초간 안 보였으면 Far로 전환 (BT 꺼짐 등)
                    DBG("[SCAN] MISS timeout slot %d\n", i);
                    g_states[i].near       = false;
                    g_states[i].miss_timer = 0;
                    if (!scanner_any_near())
                        sys_event(EVT_SCAN_ABSENT);
                }
            } else {
                g_states[i].miss_timer = 0;   // 봤으면 리셋
            }

            // 장시간 근접 시 재오픈 (현관 앞에 택배 오래 서 있는 경우 등)
            g_states[i].loss_timer++;
            if (g_states[i].loss_timer >= LOSS_TIMEOUT_SEC) {
                DBG("[SCAN] 재오픈 slot %d (%ds)\n",
                    i, g_states[i].loss_timer);
                g_states[i].loss_timer = 0;
                door_ctrl_open();
            }
        }

        // 다음 주기 준비
        g_states[i].scan_seen = false;
    }
}


// ═══════════════════════════════════════════════════════════
//  상태 조작
// ═══════════════════════════════════════════════════════════

// 모든 슬롯의 Near 상태 초기화
// 용도: 페어링 모드 진입 시 "의도하지 않은 도어 오픈" 방지
void scanner_clear_near() {
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        g_states[i].near       = false;
        g_states[i].miss_timer = 0;
        g_states[i].loss_timer = 0;
        g_states[i].scan_seen  = false;
        g_states[i].weak_cnt   = 0;
    }
    DBG("[SCAN] Near 상태 초기화\n");
}

// 현재 어느 슬롯이든 Near 상태인지 확인
// 사용처: door_ctrl이 쿨다운 해제 시 "다음 상태는 NEAR인가 IDLE인가" 판단
bool scanner_any_near() {
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid == 0xFF && g_states[i].near)
            return true;
    }
    return false;
}
