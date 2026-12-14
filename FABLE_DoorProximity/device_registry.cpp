/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  device_registry.cpp — NVS-based device registry (implementation)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [How NVS is used]
 *
 *    NVS is wrapped with Arduino's Preferences library:
 *      prefs.begin(namespace, false) : open a namespace (rw)
 *      prefs.putBytes / getBytes     : save/load whole structs
 *      prefs.putUInt / getUInt        : plain integers
 *      prefs.clear()                  : delete every key in this namespace
 *
 *  [Why each slot is stored under its own key]
 *
 *    Instead of storing the 30 slots as one big array (e.g. "all_devices"),
 *    each is stored under a separate key: "dev00", "dev01", ..., "dev29".
 *      Pro : when one slot changes, only that key is rewritten → fewest
 *            flash writes (longer cell life — makes the most of NVS wear levelling)
 *      Con : 30 getBytes calls when loading (but only once, at boot)
 *    The usual embedded trade-off — accept the cost of the rare thing
 *    (loading) to optimise the frequent thing (individual edits).
 *
 *  [Role of the magic number (EEPROM_MAGIC)]
 *
 *    The first NVS value is read and compared with the expected magic:
 *      match    : use the existing data as is
 *      mismatch : first boot or a changed struct layout → format the whole namespace
 *    When a firmware update changes the DeviceEntry layout, just bump
 *    EEPROM_MAGIC in config.h and every user's data is reset automatically
 *    (prevents crashes from trying to load stale, mismatched data).
 * ════════════════════════════════════════════════════════════════
 */
#include "device_registry.h"
#include "utils.h"
#include <NimBLEDevice.h>
#include <nvs_flash.h>


// ═══════════════════════════════════════════════════════════
//  Global variable definitions
// ═══════════════════════════════════════════════════════════
// Referenced by other modules via extern. Single-threaded access is assumed.
DeviceEntry g_devices[MAX_DEVICE_NUM];
DeviceState g_states[MAX_DEVICE_NUM];
uint8_t     g_rpos        = 0;       // next ring buffer position
uint8_t     g_valid_count = 0;       // cached count of valid slots

// Preferences handle — shared within the module.
static Preferences prefs;


// ═══════════════════════════════════════════════════════════
//  Internal helper — build the NVS key
// ═══════════════════════════════════════════════════════════
//
// Turn a slot index into "dev00", "dev01", ..., "dev29".
// NVS keys are limited to 15 bytes; 5 bytes is plenty for us.
static void make_key(char* buf, uint8_t idx) {
    snprintf(buf, 8, "%s%02d", NVS_KEY_DEV_PREFIX, idx);
}


// ═══════════════════════════════════════════════════════════
//  Initialisation — load every slot from NVS
// ═══════════════════════════════════════════════════════════
//
// Called once from setup(); once it finishes, other modules can use
// g_devices[] / g_states[] straight away.
void registry_init() {
    // Open the namespace (second argument false = read-write).
    // Only this module uses the "fable_dp" namespace. Wi-Fi uses "fable_wifi".
    prefs.begin(NVS_NAMESPACE, false);

    // ── Check the magic number ────────────────────────────────────
    // On first boot, or when a firmware update changed the layout, format here.
    uint32_t magic = prefs.getUInt(NVS_KEY_MAGIC, 0);
    if (magic != EEPROM_MAGIC) {
        DBG("[REG] Magic mismatch (0x%08X). Initializing NVS...\n", magic);
        prefs.clear();                            // delete every key in the fable_dp namespace
        prefs.putUInt(NVS_KEY_MAGIC, EEPROM_MAGIC); // write the new magic
    }

    // ── Restore the ring buffer position ─────────────────────────────
    g_rpos = (uint8_t)prefs.getUInt(NVS_KEY_RPOS, 0);
    if (g_rpos >= MAX_DEVICE_NUM) g_rpos = 0;     // defensive range check

    // ── Load every slot into RAM ───────────────────────────
    g_valid_count = 0;
    char key[8];
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        make_key(key, i);
        size_t len = prefs.getBytes(key, &g_devices[i], sizeof(DeviceEntry));

        // key missing or size mismatch (old struct layout) → zero it
        if (len != sizeof(DeviceEntry)) {
            memset(&g_devices[i], 0, sizeof(DeviceEntry));
        }

        // count valid slots
        if (g_devices[i].valid == 0xFF) g_valid_count++;

        // run-time state always starts at 0 (not detected)
        memset(&g_states[i], 0, sizeof(DeviceState));
    }

    DBGE("[REG] Loaded %d device(s), rpos=%d\n", g_valid_count, g_rpos);
}


// ═══════════════════════════════════════════════════════════
//  Saving a new device
// ═══════════════════════════════════════════════════════════
//
// [Sequence]
//   1) duplicate check — if the same IRK exists, return that slot (re-learning allowed)
//   2) find an empty slot — lowest number first where valid != 0xFF
//   3) if all are full, ring buffer — overwrite the g_rpos position
//
// Returns: slot number (0 to MAX_DEVICE_NUM-1). Returning MAX_DEVICE_NUM on
//          failure never happens in the current implementation (falls back to the ring buffer).
uint8_t registry_save_device(const uint8_t* irk, const uint8_t* id_addr) {
    // ── 1) Duplicate check ──────────────────────────────────────
    // Pairing an already registered iPhone again = the aim is RSSI re-learning.
    // Return the existing slot instead of making a new one, preserving the label etc.
    uint8_t dup_idx;
    if (registry_find_irk(irk, dup_idx)) {
        DBGE("[REG] Already registered at slot %d → return existing\n", dup_idx);
        return dup_idx;
    }

    // ── 2) Find an empty slot ───────────────────────────────────
    uint8_t slot = MAX_DEVICE_NUM;   // stays MAX if none is found
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        if (g_devices[i].valid != 0xFF) {
            slot = i;
            break;
        }
    }

    // ── 3) No empty slot: overwrite via the ring buffer ────────
    if (slot == MAX_DEVICE_NUM) {
        slot = g_rpos % MAX_DEVICE_NUM;
        DBGE("[REG] Full! Overwrite slot %d (ring buffer)\n", slot);
    }

    // ── Build the slot data ──────────────────────────────────
    memset(&g_devices[slot], 0, sizeof(DeviceEntry));  // wipe any leftover data
    g_devices[slot].valid          = 0xFF;             // valid flag
    g_devices[slot].rssi_threshold = 0;                // wait for automatic learning after reboot
    memcpy(g_devices[slot].irk, irk, 16);
    if (id_addr) memcpy(g_devices[slot].id_addr, id_addr, 6);
    // Default label "DEV00", "DEV01", ... — the user can change it from the CLI/web
    snprintf(g_devices[slot].label, sizeof(g_devices[slot].label),
             "DEV%02d", slot);

    // ── Write to NVS immediately ─────────────────────────────────────
    char key[8];
    make_key(key, slot);
    prefs.putBytes(key, &g_devices[slot], sizeof(DeviceEntry));

    // Advance the ring buffer pointer — this position is overwritten next time it is full
    g_rpos = (slot + 1) % MAX_DEVICE_NUM;
    prefs.putUInt(NVS_KEY_RPOS, g_rpos);

    g_valid_count++;

    DBGE("[REG] Saved new device at slot %d (total=%d)\n", slot, g_valid_count);
    return slot;
}


// ═══════════════════════════════════════════════════════════
//  Updating the RSSI threshold
// ═══════════════════════════════════════════════════════════
//
// Called automatically when learning completes, or with rssi=0 when the user
// asks to re-learn. Every call writes NVS, so avoid high-frequency calls (flash life).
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
//  Updating the device label (UTF-8 safe)
// ═══════════════════════════════════════════════════════════
//
// UTF-8 encoding rules:
//   0xxxxxxx                                  — ASCII (1 byte)
//   110xxxxx 10xxxxxx                         — 2 bytes (Latin extended)
//   1110xxxx 10xxxxxx 10xxxxxx                — 3 bytes (Hangul, CJK)
//   11110xxx 10xxxxxx 10xxxxxx 10xxxxxx       — 4 bytes (emoji etc.)
//
//   A byte starting 10xxxxxx is a "continuation byte", the middle part of a
//   character. Cutting there breaks the character.
//
// Algorithm:
//   If len exceeds LABEL_MAX-1 (keeping 1 byte for the null), set len = LABEL_MAX-1.
//   Then, while (label[len] & 0xC0) == 0x80 is true, decrease len one byte at a time.
//   → backs out of continuation bytes to a "character boundary".
bool registry_set_label(uint8_t idx, const char* label) {
    if (idx >= MAX_DEVICE_NUM) return false;
    if (g_devices[idx].valid != 0xFF) return false;
    if (!label || !*label) return false;

    // 1) First apply the plain length limit (keep 1 byte for the null)
    size_t len = strlen(label);
    if (len > LABEL_MAX - 1) len = LABEL_MAX - 1;

    // 2) Back off to a UTF-8 character boundary
    //    0xC0 = 11000000, 0x80 = 10000000 → test for the continuation bit pattern
    while (len > 0 && (label[len] & 0xC0) == 0x80) len--;

    // 3) Clear the whole buffer, then copy len bytes (null guaranteed)
    memset(g_devices[idx].label, 0, LABEL_MAX);
    memcpy(g_devices[idx].label, label, len);

    // 4) Apply to NVS
    char key[8];
    make_key(key, idx);
    prefs.putBytes(key, &g_devices[idx], sizeof(DeviceEntry));

    DBGE("[REG] Label set slot %d → '%s'\n", idx, g_devices[idx].label);
    return true;
}


// ═══════════════════════════════════════════════════════════
//  Deleting one slot
// ═══════════════════════════════════════════════════════════
//
// Resets both the RAM and NVS copies of the slot. valid is set to 0x00, so it
// stays as "deleted" (effectively the same as empty; no need to tell them apart).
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
//  Full reset (format NVS + delete NimBLE bonds + reboot)
// ═══════════════════════════════════════════════════════════
//
// [Difference from registry_delete(every slot)]
//   - nvs_flash_erase() formats the *whole* NVS partition → even the magic number is gone
//   - also calling NimBLE::deleteAllBonds cleans up leftover bond
//     information in the iPhone side's "My Devices" list
//   - on reboot registry_init sees a "first boot" → a clean initial state
//
// [Called from]
//   - the CLI `factory` command (administrator, manual)
//   - the web API /api/sys/factory_all (Phase 2)
//   - holding the physical learn key for 10 s (LONGKEY_SEC)
//
// [Caution] This function does not return (calls utils_reboot).
void registry_delete_all() {
    DBGE("[REG] Formatting all of NVS → reboot\n");
    delay(200);                // wait for the asynchronous log to flush
    nvs_flash_erase();         // format the NVS partition
    nvs_flash_init();          // re-initialise (ready for the next boot)
    utils_reboot("del all");   // ends here (does not return)
}


// ═══════════════════════════════════════════════════════════
//  Find a slot by IRK (linear search)
// ═══════════════════════════════════════════════════════════
//
// With 30 entries a linear search is enough (a hash table is overkill).
// Used by:
//   - registry_save_device() : preventing duplicate registration
//   - ble_server's onAuthenticationComplete() : identifying the device after connection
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
//  Debug list output
// ═══════════════════════════════════════════════════════════
//
// The CLI `list` command is formatted separately in serial_cli.
// This function is purely for debugging (dumping the registry's internals).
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
             // id_addr is stored little-endian → reverse it into human-readable order
             g_devices[i].id_addr[5], g_devices[i].id_addr[4],
             g_devices[i].id_addr[3], g_devices[i].id_addr[2],
             g_devices[i].id_addr[1], g_devices[i].id_addr[0],
             g_devices[i].rssi_threshold,
             g_devices[i].label);
    }
}


// ═══════════════════════════════════════════════════════════
//  Clearing the scan flags
// ═══════════════════════════════════════════════════════════
//
// Called just before each scan period starts. Only devices seen this period
// get scan_seen = true; at the end of the period those still false are taken
// as "not seen this time" and their miss_timer is increased.
void registry_clear_scan_flags() {
    for (uint8_t i = 0; i < MAX_DEVICE_NUM; i++) {
        g_states[i].scan_seen = false;
    }
}


// ═══════════════════════════════════════════════════════════
//  Valid device count
// ═══════════════════════════════════════════════════════════
uint8_t registry_valid_count() {
    return g_valid_count;
}
