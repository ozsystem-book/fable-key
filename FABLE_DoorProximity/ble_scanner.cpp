/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  ble_scanner.cpp — passive BLE scanner + IRK-based identity resolution
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 *
 *  Target: NimBLE-Arduino 2.5.0, Arduino-ESP32 3.3.x
 * ════════════════════════════════════════════════════════════════
 *
 *  [The heart of this file — the RPA resolution algorithm]
 *
 *    The Resolvable Private Address as defined in the BLE Spec v5.x:
 *
 *        RPA  = [ prand (3 bytes) || hash (3 bytes) ]
 *        hash = low 24 bits of AES-128(IRK, padding || prand)
 *
 *    where:
 *      - IRK     : a 16-byte secret key the iPhone shares with us at pairing.
 *      - padding : 13 bytes of zeros
 *      - prand   : the top 3 bytes of the RPA
 *
 *    Verification:
 *      1) take the 3-byte prand from the RPA
 *      2) compute AES-128 with that device's IRK
 *      3) if the low 24 bits of the result match the RPA's 3-byte hash → "my device"
 *
 *  [Mind the endianness]
 *    BLE addresses are little-endian, but the AES key must be fed big-endian.
 *    The implementation below reverses the 16 bytes into the irk_be[] variable.
 *    Miss this one line and resolution fails however correct the rest is.
 *
 *  [NimBLE 2.x API quirks — do not confuse with older versions]
 *    This project uses NimBLE-Arduino 2.5.0. Using the 1.x API seen in other
 *    books/tutorials as is gives compile errors. The main differences:
 *      - NimBLEAdvertisedDeviceCallbacks → NimBLEScanCallbacks
 *      - onResult(NimBLEAdvertisedDevice) → onResult(NimBLEAdvertisedDevice*)
 *        (the argument became a pointer → use `->` for method calls)
 *      - setAdvertisedDeviceCallbacks → setScanCallbacks
 *
 *  [Wi-Fi coex — rationale for the duty]
 *    This project keeps a Wi-Fi AP running at all times. If BLE monopolised
 *    2.4 GHz, the iPhone's WPA2 handshake (tens to hundreds of ms) would time
 *    out, so SCAN_WINDOW is limited to 30 ms (30% of the period) to leave a
 *    window for Wi-Fi. See the SCAN_WINDOW comment in config.h for the full
 *    rationale.
 * ════════════════════════════════════════════════════════════════
 */
#include "ble_scanner.h"
#include "ble_server.h"
#include "door_ctrl.h"
#include "sys_state.h"
#include "do_led.h"
#include "mbedtls/aes.h"    // AES-128 implementation built into ESP-IDF


// ═══════════════════════════════════════════════════════════
//  RPA ↔ IRK verification (the core algorithm)
// ═══════════════════════════════════════════════════════════

// BLE Spec: hash = ah(IRK, prand)
//   ah() is a special use of AES-128: in ECB mode it encrypts
//   padding(0x00 × 13) || prand(3 bytes) and takes the low 24 bits
//   of the result.
//
// [Mind NimBLE's IRK byte order]
//   The IRK stored in NimBLE's ble_store has already been through swap_buf
//   internally. But it must be reversed to big-endian before use as the AES
//   key to get the right result. (The BLE Spec's ah function is BE-based)
//
// [Returns]
//   true  : this RPA was generated from the given IRK
//   false : an unrelated RPA
static bool rpa_matches_irk(const uint8_t* addr_le,
                             const uint8_t* irk) {
    // The BLE address arrives little-endian
    // addr_le[0..2] = hash (low 3 bytes)
    // addr_le[3..5] = prand (top 3 bytes)
    uint8_t prand[3] = { addr_le[3], addr_le[4], addr_le[5] };

    // Check that the top 2 bits of prand are "01" (= 0x40)
    // That is the RPA marker. Anything else is not an RPA → fail at once
    if ((prand[2] & 0xC0) != 0x40) return false;

    // ── Build the AES plaintext ────────────────────────────────
    // 16-byte block: [0 padding × 13] [prand 3 bytes (big-endian)]
    // Per the BLE Spec: prand[2] is the MSB, prand[0] the LSB (big-endian)
    uint8_t plaintext[16] = {0};
    plaintext[13] = prand[2];   // MSB
    plaintext[14] = prand[1];
    plaintext[15] = prand[0];   // LSB

    // ── Convert the IRK's endianness ───────────────────────────────────
    // Stored IRK (little-endian) → AES input (big-endian)
    uint8_t irk_be[16];
    for (int i = 0; i < 16; i++) irk_be[i] = irk[15-i];

    // ── AES-128 ECB encryption ────────────────────────────────
    // mbedtls AES is built into ESP-IDF (hardware acceleration available)
    uint8_t ciphertext[16];
    mbedtls_aes_context ctx;
    mbedtls_aes_init(&ctx);
    mbedtls_aes_setkey_enc(&ctx, irk_be, 128);
    mbedtls_aes_crypt_ecb(&ctx, MBEDTLS_AES_ENCRYPT,
                          plaintext, ciphertext);
    mbedtls_aes_free(&ctx);

    // ── Compare the hash ─────────────────────────────────────────
    // The RPA's low 3 bytes (addr_le[0..2]) = the last 3 bytes of ciphertext
    // ciphertext is output big-endian, so ciphertext[15] is the LSB
    return (addr_le[0] == ciphertext[15] &&
            addr_le[1] == ciphertext[14] &&
            addr_le[2] == ciphertext[13]);
}


// ═══════════════════════════════════════════════════════════
//  RSSI learning buffer (per slot)
// ═══════════════════════════════════════════════════════════
// Collect 5 samples per slot and store the average of the 3 left after
// dropping min/max as the threshold. Removes outliers.
struct RssiLearnBuf {
    int     buf[RSSI_LEARN_COUNT];   // samples being collected
    uint8_t cnt;                      // number collected so far
    bool    done;                     // learning-complete flag
};
static RssiLearnBuf s_learn[MAX_DEVICE_NUM];


// ═══════════════════════════════════════════════════════════
//  Per-slot 1-second cache (prevents log floods)
// ═══════════════════════════════════════════════════════════
// The scan callback is called tens to hundreds of times a second. Logging
// every time would flood the terminal. Instead, only the latest value is
// kept in this cache and printed once a second in scanner_tick().
static struct {
    bool   seen;   // seen within this second?
    int8_t rssi;   // most recent RSSI
} s_slot_cache[MAX_DEVICE_NUM];


// ═══════════════════════════════════════════════════════════
//  Reset all learning buffers
// ═══════════════════════════════════════════════════════════
void scanner_rssi_learn_reset() {
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        s_learn[i].cnt  = 0;
        s_learn[i].done = false;
        memset(s_learn[i].buf, 0, sizeof(s_learn[i].buf));
    }
    DBG("[SCAN] RSSI learn buffer reset\n");
}


// Refers to the pairing-mode flag in ble_server.cpp
extern bool g_pairing_mode;


// Is the RSSI within the valid range (noise filter)
static bool rssi_is_valid(int rssi) {
    return (rssi >= RSSI_MIN_VALID && rssi <= RSSI_MAX_VALID);
}


// ═══════════════════════════════════════════════════════════
//  Add a learning sample & compute the average when complete
// ═══════════════════════════════════════════════════════════

// [Procedure]
//   1) range check
//   2) add to the buffer
//   3) once 5 are collected, find min/max and average the remaining 3
//   4) register as the threshold + set the done flag
//
// [Benefits of the min/max-excluded average]
//   - outliers from momentary reflections are dropped automatically
//   - more robust to noise than a plain average
//   - simpler to compute than a median
static void rssi_learn_add(uint8_t slot, int rssi) {
    if (s_learn[slot].done) return;              // already learned

    if (!rssi_is_valid(rssi)) {
        DBG("[SCAN] RSSI %d out of range [%d~%d], skip\n",
            rssi, RSSI_MIN_VALID, RSSI_MAX_VALID);
        return;
    }

    s_learn[slot].buf[s_learn[slot].cnt++] = rssi;
    DBG("[SCAN] learn slot %d: [%d/%d] = %d dBm\n",
        slot, s_learn[slot].cnt, RSSI_LEARN_COUNT, rssi);

    // 5 samples collected → compute the average
    if (s_learn[slot].cnt >= RSSI_LEARN_COUNT) {
        // compute min, max and sum in a single pass
        int mn = s_learn[slot].buf[0];
        int mx = s_learn[slot].buf[0];
        int sum = 0;
        for (uint8_t j = 0; j < RSSI_LEARN_COUNT; j++) {
            int v = s_learn[slot].buf[j];
            if (v < mn) mn = v;
            if (v > mx) mx = v;
            sum += v;
        }

        // average of the 3 left after dropping min and max
        // divide by 5 - 2 = 3
        int avg = (sum - mn - mx) / (RSSI_LEARN_COUNT - 2);

        DBGE("[SCAN] 🎯 learning complete slot %d: samples=[%d,%d,%d,%d,%d] "
             "min=%d max=%d → average(excl. min/max)=%d dBm\n",
             slot,
             s_learn[slot].buf[0], s_learn[slot].buf[1],
             s_learn[slot].buf[2], s_learn[slot].buf[3],
             s_learn[slot].buf[4],
             mn, mx, avg);

        registry_update_rssi(slot, (int8_t)avg);   // save to NVS
        s_learn[slot].done = true;
    }
}


// ═══════════════════════════════════════════════════════════
//  External API: RSSI queries
// ═══════════════════════════════════════════════════════════

// RSSI of the last RPA seen (registered or not)
// Caution: may be polluted by a neighbour's iPhone. For debugging reference only.
static int8_t s_last_rpa_rssi = 0;
int8_t scanner_get_last_rssi() { return s_last_rpa_rssi; }

// Recent RSSI of a given slot (= a given registered device)
// Updated only from adverts matched with that slot's IRK, so not polluted.
int8_t scanner_get_slot_rssi(uint8_t slot) {
    if (slot >= MAX_DEVICE_NUM) return 0;
    return s_slot_cache[slot].rssi;
}

// Direct RPA+IRK check from outside (ble_server uses it to verify the OTA address)
bool scanner_rpa_check(const uint8_t* addr_le, const uint8_t* irk) {
    return rpa_matches_irk(addr_le, irk);
}


// ═══════════════════════════════════════════════════════════
//  Cache of recently scanned RPAs (for reverse IRK verification)
// ═══════════════════════════════════════════════════════════
// A cache for checking right after pairing "did the IRK just received really
// come from the iPhone that was advertising a moment ago?". There may be many
// BLE devices around, so 100 are kept for headroom.
#define RPA_CACHE_SIZE  100
static struct {
    uint8_t addr[6];   // Little-Endian
    bool    valid;
} s_rpa_cache[RPA_CACHE_SIZE];
static uint8_t s_rpa_cache_idx = 0;

// Add a new RPA to the cache (ring buffer)
static void rpa_cache_add(const uint8_t* addr_le) {
    memcpy(s_rpa_cache[s_rpa_cache_idx].addr, addr_le, 6);
    s_rpa_cache[s_rpa_cache_idx].valid = true;
    s_rpa_cache_idx = (s_rpa_cache_idx + 1) % RPA_CACHE_SIZE;
}

// How many cached RPAs this IRK matches
// Normal pairing: 1 or more match (that iPhone was just advertising)
// Abnormal     : 0 (a strange IRK that should be rejected)
int scanner_verify_irk_with_recent(const uint8_t* irk) {
    int cnt = 0;
    for (int i = 0; i < RPA_CACHE_SIZE; i++) {
        if (!s_rpa_cache[i].valid) continue;
        if (rpa_matches_irk(s_rpa_cache[i].addr, irk)) {
            DBG("[SCAN] cached RPA %02X:%02X:%02X:%02X:%02X:%02X"
                " → IRK match!\n",
                s_rpa_cache[i].addr[5], s_rpa_cache[i].addr[4],
                s_rpa_cache[i].addr[3], s_rpa_cache[i].addr[2],
                s_rpa_cache[i].addr[1], s_rpa_cache[i].addr[0]);
            cnt++;
        }
    }
    return cnt;
}


// ═══════════════════════════════════════════════════════════
//  Scan callback (NimBLE 2.x signature)
// ═══════════════════════════════════════════════════════════
// onResult() is called every time an advert is received nearby.
// Can be called tens to hundreds of times a second. Must be quick.
class FableScanCallbacks : public NimBLEScanCallbacks {
public:
    void onResult(const NimBLEAdvertisedDevice* adv) override {

        // ── Ignore scan results while connected ───────────────────
        // saves BLE stack resources + keeps the connection stable while connected
        if (NimBLEDevice::getServer() &&
            NimBLEDevice::getServer()->getConnectedCount() > 0) return;

        NimBLEAddress addr  = adv->getAddress();
        uint8_t addr_type   = addr.getType();
        const uint8_t* raw  = addr.getVal();   // 6-byte address (LE)
        int cur_rssi        = adv->getRSSI();

        // ── Analyse the address type ──────────────────────────────────
        // BLE address types:
        //   PUBLIC (0x00)     : MAC assigned by the manufacturer
        //   RANDOM (0x01)     : includes the iPhone's RPA
        //   PUBLIC_ID (0x02)  : an address NimBLE resolved automatically
        //   RANDOM_ID (0x03)  : likewise
        //
        // RPA check: RANDOM type + top 2 bits "01"
        bool is_rpa = (addr_type == BLE_ADDR_RANDOM) &&
                      ((raw[5] & 0xC0) == 0x40);

        // When NimBLE has already resolved the RPA automatically with a bonded IRK
        // the address has been converted back to the original identity address
        bool is_resolved = (addr_type == BLE_ADDR_PUBLIC_ID ||
                            addr_type == BLE_ADDR_RANDOM_ID);

        // ══════════════════════════════════════════════════════
        //  Path 1: resolved automatically by NimBLE (already an identity address)
        // ══════════════════════════════════════════════════════
        if (is_resolved) {
            DBGV("[SCAN] Resolved ID(type=%d): %02X:%02X:%02X:%02X:%02X:%02X RSSI=%d\n",
                addr_type, raw[5],raw[4],raw[3],raw[2],raw[1],raw[0], cur_rssi);

            // compare the identity address with every registered slot
            for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
                if (g_devices[i].valid != 0xFF) continue;
                if (memcmp(raw, g_devices[i].id_addr, 6) != 0) continue;

                // ── Match ─────────────────────────────
                g_states[i].scan_seen  = true;
                g_states[i].miss_timer = 0;

                s_slot_cache[i].seen = true;
                s_slot_cache[i].rssi = (int8_t)cur_rssi;

                if (rssi_is_valid(cur_rssi))
                    s_last_rpa_rssi = (int8_t)cur_rssi;

                DBGV("[SCAN] ✅ ID match slot %d | RSSI=%d dBm (thr=%d)\n",
                    i, cur_rssi, g_devices[i].rssi_threshold);

                // no proximity decision in pairing mode (door opening forbidden)
                if (g_pairing_mode) break;

                // RSSI learning (only while the threshold == 0)
                if (g_devices[i].rssi_threshold == 0 && !s_learn[i].done) {
                    rssi_learn_add(i, (int)cur_rssi);
                }

                // ── Near decision ─────────────────────────────
                // only for devices that have finished learning (threshold != 0)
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
                    door_ctrl_open();   // open the door!
                }

                // ── Hysteresis: Near → Far ─────────
                // If a signal HYSTERESIS_DB (10 dBm) below the threshold
                // arrives WEAK_SIGNAL_CNT_MAX (5) times in a row → Far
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
                        // a strong signal again → reset the count
                        g_states[i].weak_cnt = 0;
                    }
                }
                break;   // matched, so leave the loop
            }
            return;   // done with is_resolved
        }

        // ══════════════════════════════════════════════════════
        //  Path 2: RPA (needs a direct IRK match)
        // ══════════════════════════════════════════════════════

        // If it is an RPA, store it in the cache (for reverse verification at pairing)
        if (is_rpa) {
            if (rssi_is_valid(cur_rssi))
                s_last_rpa_rssi = (int8_t)cur_rssi;
            rpa_cache_add(raw);
        }

        // iPhones nearby (Apple manufacturer data = 0x004C)
        // Adverts from the "Nearby" service. For the debug log.
        if (is_rpa && adv->haveManufacturerData()) {
            std::string mfr = adv->getManufacturerData();
            if (mfr.size() >= 3 &&
                (uint8_t)mfr[0] == 0x4C &&   // Apple Inc. (little-endian)
                (uint8_t)mfr[1] == 0x00 &&
                (uint8_t)mfr[2] == 0x10) {   // Nearby Action type
                // build the MFR data into a hex string (printed in one go)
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

        // Not interested unless it is an RPA (public-address devices are not this project's target)
        if (!is_rpa) {
            DBGA("[SCAN] NON-RPA type=%d: %02X:%02X:%02X:%02X:%02X:%02X RSSI=%d\n",
                addr_type,
                raw[5],raw[4],raw[3],raw[2],raw[1],raw[0],
                cur_rssi);
            return;
        }

        // ── Try matching the RPA against every registered IRK ───────
        bool any_match = false;
        for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
            if (g_devices[i].valid != 0xFF) continue;
            if (!rpa_matches_irk(raw, g_devices[i].irk)) continue;

            any_match = true;

            // ── Match: this slot's iPhone is advertising ──
            g_states[i].scan_seen  = true;
            g_states[i].miss_timer = 0;

            s_slot_cache[i].seen = true;
            s_slot_cache[i].rssi = (int8_t)cur_rssi;

            DBGV("[SCAN] ✅ Resolved slot %d | RSSI=%d dBm (thr=%d)\n",
                i, cur_rssi, g_devices[i].rssi_threshold);

            if (g_pairing_mode) break;

            // RSSI learning
            if (g_devices[i].rssi_threshold == 0 && !s_learn[i].done) {
                rssi_learn_add(i, (int)cur_rssi);
            }

            // Near decision (only for devices that have finished learning)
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

            // Hysteresis (same logic as path 1 above)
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
            break;   // matched, no need to check the remaining slots
        }

        // ── Devices are registered but nothing matched ─────────────────
        // Mostly "someone else's iPhone" RPA
        if (!any_match && g_valid_count > 0) {
            DBGV("[SCAN] RPA %02X:%02X:%02X:%02X:%02X:%02X"
                 " → no IRK match\n",
                 raw[5],raw[4],raw[3],raw[2],raw[1],raw[0]);
        }
    }
};

static FableScanCallbacks s_scan_cb;


// ═══════════════════════════════════════════════════════════
//  Duplicate-advert setting
// ═══════════════════════════════════════════════════════════
// NimBLE can filter duplicate RPAs. By default we allow duplicates
// (learning needs to receive the same device's RSSI many times).
static bool s_want_duplicates = false;

void scanner_set_duplicates(bool enable) {
    s_want_duplicates = enable;
    NimBLEScan* scan = NimBLEDevice::getScan();
    scan->stop();
    scan->setScanCallbacks(&s_scan_cb, s_want_duplicates);
    scan->start(0, false, false);
    DBG("[SCAN] duplicate adverts %s\n", enable ? "allowed" : "filtered");
}

bool scanner_get_duplicates() { return s_want_duplicates; }


// ═══════════════════════════════════════════════════════════
//  Initialisation
// ═══════════════════════════════════════════════════════════
void scanner_init() {
    NimBLEScan* scan = NimBLEDevice::getScan();

    // Scan settings
    scan->setScanCallbacks(&s_scan_cb, true);   // duplicates allowed
    scan->setActiveScan(false);                  // Passive Scan
    scan->setInterval(SCAN_INTERVAL);            // 100 ms
    scan->setWindow(SCAN_WINDOW);                // 99 ms (99% duty)
    scan->setMaxResults(0);                      // store no results, callbacks only

    // Initialise the learning buffers
    scanner_rssi_learn_reset();

    // Mark already-learned devices done=true (no re-learning)
    // Only devices that need learning (rssi_threshold == 0) stay done=false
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
        DBGE("[SCAN] 🎓 %d slot(s) waiting for RSSI learning (%d samples to collect)\n",
             learn_pending, RSSI_LEARN_COUNT);
    }

    // Start an endless scan (0 = forever, false/false = continuous)
    bool ok = scan->start(0, false, false);
    DBGE("[SCAN] init OK. passive=true interval=%d window=%d start=%d\n",
        SCAN_INTERVAL, SCAN_WINDOW, ok);
}


// ═══════════════════════════════════════════════════════════
//  Restart the scan (after a BLE disconnect etc.)
// ═══════════════════════════════════════════════════════════
void scanner_start() {
    // No scanning while a BT connection exists (avoids resource conflicts)
    // After a disconnect the path goes to a reboot, so we never come back here
    if (g_device_connected) return;

    NimBLEScan* scan = NimBLEDevice::getScan();
    if (!scan->isScanning()) {
        registry_clear_scan_flags();
        scan->start(0, false, false);
    }
}


// ═══════════════════════════════════════════════════════════
//  1-second tick (timers & log)
// ═══════════════════════════════════════════════════════════
void scanner_tick() {
    // ── 1) Per-slot RSSI summary ────────────────────────
    // printed only at log level 3+ (DBG macro)
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) continue;
        if (s_slot_cache[i].seen) {
            if (g_devices[i].rssi_threshold == 0) {
                // still learning: show progress
                DBG("[SCAN] slot %d | RSSI=%d learning(%d/%d) Near=%d\n",
                    i, s_slot_cache[i].rssi,
                    s_learn[i].cnt, RSSI_LEARN_COUNT,
                    g_states[i].near);
            } else {
                // learning done: show with the threshold
                DBG("[SCAN] slot %d | RSSI=%d thr=%d Near=%d\n",
                    i, s_slot_cache[i].rssi,
                    g_devices[i].rssi_threshold,
                    g_states[i].near);
            }
            s_slot_cache[i].seen = false;   // ready for the next second
        }
    }

    // Stop the timer handling below while a BT connection exists
    if (g_device_connected) return;

    // ── 2) Each slot's miss/loss timers ──────────────
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) continue;

        if (g_states[i].near) {
            // In the Near state, if not seen this period, increase miss_timer
            if (!g_states[i].scan_seen) {
                g_states[i].miss_timer++;
                if (g_states[i].miss_timer >= MISS_TIMEOUT_SEC) {
                    // not seen for N seconds → switch to Far (BT off etc.)
                    DBG("[SCAN] MISS timeout slot %d\n", i);
                    g_states[i].near       = false;
                    g_states[i].miss_timer = 0;
                    if (!scanner_any_near())
                        sys_event(EVT_SCAN_ABSENT);
                }
            } else {
                g_states[i].miss_timer = 0;   // seen → reset
            }

            // Reopen during a long stay (e.g. a courier standing at the door for a while)
            g_states[i].loss_timer++;
            if (g_states[i].loss_timer >= LOSS_TIMEOUT_SEC) {
                DBG("[SCAN] reopen slot %d (%ds)\n",
                    i, g_states[i].loss_timer);
                g_states[i].loss_timer = 0;
                door_ctrl_open();
            }
        }

        // ready for the next period
        g_states[i].scan_seen = false;
    }
}


// ═══════════════════════════════════════════════════════════
//  State manipulation
// ═══════════════════════════════════════════════════════════

// Clear the Near state of every slot
// Used for: preventing "unintended door openings" on entering pairing mode
void scanner_clear_near() {
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        g_states[i].near       = false;
        g_states[i].miss_timer = 0;
        g_states[i].loss_timer = 0;
        g_states[i].scan_seen  = false;
        g_states[i].weak_cnt   = 0;
    }
    DBG("[SCAN] Near states cleared\n");
}

// Whether any slot is currently Near
// Used by: door_ctrl, on cooldown release, to decide "is the next state NEAR or IDLE"
bool scanner_any_near() {
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid == 0xFF && g_states[i].near)
            return true;
    }
    return false;
}
