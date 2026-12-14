/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  ble_server.cpp — BLE GATT server (implementation)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (OZSYSTEM)
 *  License: CC BY-NC 4.0
 *
 *  Target: NimBLE-Arduino 2.5.0, Arduino-ESP32 3.3.x
 * ════════════════════════════════════════════════════════════════
 *
 *  [Structure of this file]
 *    1. HID report descriptor (a dummy keyboard definition)
 *    2. FableServerCallbacks class (connect/disconnect/authentication callbacks)
 *    3. server_init() — builds the HID + HRS services and kicks off initial advertising
 *    4. Advertising control functions (including alternating Appearance)
 *    5. server_task() — work scheduled by callbacks + toggle handling
 *
 *  [How Apple Watch pairing is supported at the same time]
 *    iPhone BT settings list devices mainly by HID profile, but the Apple
 *    Watch's settings menu shows only devices with the Heart Rate Service
 *    (HRS, 0x180D) in its "Health Devices" section. To appear in both menus
 *    these techniques are needed:
 *      - keep the HRS (0x180D) service resident in GATT
 *      - during pairing mode, toggle the Appearance HID ⇄ HRS every 500 ms
 *      - always advertise both HID + HRS in the UUID list
 *      - put the name only in the Scan Response (leaving the 31 adv bytes to the UUIDs)
 *      - never send an actual heart-rate notify → no conflict with the Health app
 *
 *  [Key design pattern — "callbacks only schedule, loop() executes"]
 *    Doing heavy work such as a reboot or disconnect directly inside a BLE
 *    callback can corrupt NimBLE's internal state.
 *    → Callbacks only set static flags; the actual work is done in
 *      server_task(), which loop() calls.
 *
 *  [RPA-based identity confirmation flow]
 *    When an iPhone or Apple Watch connects:
 *      1) onConnect                   → calls startSecurity()
 *      2) NimBLE's internal SMP       → IRK exchange
 *      3) onAuthenticationComplete    → IRK obtained
 *      4) three-path check (peer_irk / val_irk / reversed)
 *      5) only an IRK that passes the RPA check is saved to the registry
 *      6) schedule a disconnect → schedule a reboot
 *
 *  [One entry path into pairing]
 *    Physical learn key / USB CLI / web UI "start pairing" button — all
 *    three converge on ble_server_start_pairing(). So every entry path
 *    causes the same FSM transition and the log messages are unified.
 * ════════════════════════════════════════════════════════════════
 */
#include "ble_server.h"
#include "device_registry.h"
#include "door_ctrl.h"
#include "sys_state.h"
#include "utils.h"
#include "ble_scanner.h"

// NimBLE internal C API headers (to reach peer_keys)
extern "C" {
  #include "host/ble_store.h"
  int ble_hs_pvcy_our_irk(const uint8_t **out_irk);
}


// ═══════════════════════════════════════════════════════════
//  Global variables (public)
// ═══════════════════════════════════════════════════════════
// Through the patch to ble_sm.c in the NimBLE library, the peer IRK is
// copied into this global the moment it is created during pairing SMP.
// (Stock NimBLE keeps peer_keys internal and does not expose them, so the
// patch extracts it)
uint8_t g_nimble_peer_irk[16] = {0};

bool g_device_connected = false;  // whether a BT connection is active
bool g_pairing_mode     = false;  // pairing mode active
int  g_connected_rssi   = 0;      // (unused, for future expansion)


// ═══════════════════════════════════════════════════════════
//  Module-internal state
// ═══════════════════════════════════════════════════════════
static NimBLEServer* s_server = nullptr;
static char     s_dev_name[40]   = {0};                   // "FABLE-XXXXXXXX-KEY"
static bool     s_do_disconnect  = false;                 // disconnect scheduled
static uint16_t s_conn_handle    = BLE_HS_CONN_HANDLE_NONE;

// Rebooting directly in a callback tangles the BLE stack → schedule it into the loop context
static bool        s_reboot_pending = false;
static const char* s_reboot_reason  = nullptr;

// ── Alternating-Appearance state in pairing mode ────────────────
// The iPhone sees this device in its preferred category through the HID
// (0x03C1) Appearance, the Apple Watch through the HRS (0x0340) one. Only one
// Appearance fits in an advert packet, so during pairing mode server_task()
// alternates the two values every 500 ms.
// The UUID list always contains both HID + HRS regardless of the toggle.
static bool     s_adv_appearance_is_hid   = true;         // current Appearance (true=HID, false=HRS)
static uint32_t s_last_appearance_toggle  = 0;            // time of the last toggle (millis)
static constexpr uint32_t APPEARANCE_TOGGLE_MS = 500;     // toggle period


// ═══════════════════════════════════════════════════════════
//  HID report descriptor (dummy keyboard)
// ═══════════════════════════════════════════════════════════
// [Purpose] Makes it appear as an HID device in iPhone/Watch BT settings.
//           It never sends any actual key input.
//
// [Structure] The minimal form of a standard USB HID keyboard:
//   - Modifier byte (8 bits): Ctrl, Shift, Alt, GUI etc.
//   - Reserved byte (8 bits): always 0x00
//   - Key array (6 bytes): up to 6 keys pressed at once
//
// [Reading the HID descriptor]
//   0x05 0x01  Usage Page (Generic Desktop)
//   0x09 0x06  Usage (Keyboard)
//   0xA1 0x01  Collection (Application)
//     ... (modifier bit field)
//     ... (Reserved byte)
//     ... (Key array)
//   0xC0       End Collection
static const uint8_t s_hid_report_map[] = {
    0x05, 0x01,  // Usage Page (Generic Desktop)
    0x09, 0x06,  // Usage (Keyboard)
    0xA1, 0x01,  // Collection (Application)
    0x05, 0x07,  //   Usage Page (Key Codes)
    0x19, 0xE0,  //   Usage Minimum (224) - LeftControl
    0x29, 0xE7,  //   Usage Maximum (231) - Right GUI
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x01,  //   Logical Maximum (1)
    0x75, 0x01,  //   Report Size (1 bit)
    0x95, 0x08,  //   Report Count (8)     → 8 bits = Modifier byte
    0x81, 0x02,  //   Input (Data, Variable, Absolute)
    0x95, 0x01,  //   Report Count (1)
    0x75, 0x08,  //   Report Size (8 bits)
    0x81, 0x03,  //   Input (Constant)     → Reserved byte
    0x95, 0x06,  //   Report Count (6)
    0x75, 0x08,  //   Report Size (8 bits)
    0x15, 0x00,  //   Logical Minimum (0)
    0x25, 0x65,  //   Logical Maximum (101)
    0x05, 0x07,  //   Usage Page (Key Codes)
    0x19, 0x00,  //   Usage Minimum (0)
    0x29, 0x65,  //   Usage Maximum (101)
    0x81, 0x00,  //   Input (Data, Array)  → Key array
    0xC0         // End Collection
};


// ═══════════════════════════════════════════════════════════
//  IRK extraction (from the bond store)
// ═══════════════════════════════════════════════════════════

// Looks up the peer IRK by identity address in NimBLE's bond store (NVS).
// ble_store_read_peer_sec is a NimBLE internal API.
//
// Separately from g_nimble_peer_irk (a RAM global), this function reads the
// bond record actually persisted. The two may differ, so both are checked.
static bool extract_irk_from_bond(const NimBLEAddress& id_addr,
                                   uint8_t* irk_out) {
    struct ble_store_key_sec   key = {};
    struct ble_store_value_sec val = {};

    key.peer_addr.type = id_addr.getType();
    memcpy(key.peer_addr.val, id_addr.getVal(), 6);

    if (ble_store_read_peer_sec(&key, &val) != 0) return false;
    if (!val.irk_present) return false;

    memcpy(irk_out, val.irk, 16);
    return true;
}


// ═══════════════════════════════════════════════════════════
//  Server callbacks (connect/disconnect/authentication events)
// ═══════════════════════════════════════════════════════════
class FableServerCallbacks : public NimBLEServerCallbacks {

    // ── onConnect: called right after a connection succeeds ──────────────────────
    // Not yet authenticated/encrypted at this point. Kicks off the security process.
    void onConnect(NimBLEServer* srv,
                   NimBLEConnInfo& info) override {
        uint16_t handle = info.getConnHandle();

        g_device_connected = true;
        s_conn_handle      = handle;
        s_do_disconnect    = false;

        DBGE("[SERVER] BT Connected: %s handle=%d\n",
             info.getAddress().toString().c_str(), handle);
        DBGE("[SERVER] MTU=%d\n", NimBLEDevice::getMTU());

        // Every connection requests security (bond check or new pairing)
        //   - pairing mode + new device: start bonding via SMP
        //   - pairing mode + known device: reuse or recreate the existing bond
        //   - normal mode: auth with the existing bond → if none, onAuthenticationComplete(bonded=false) → disconnect
        NimBLEDevice::startSecurity(handle);
    }

    // ── onDisconnect: on disconnection ──────────────────────────
    // reason is an HCI error code from the BLE spec.
    //   0x213 = Remote User Terminated
    //   0x216 = Connection Terminated by Local Host
    //   for other errors see ble_hs.h in the NimBLE source
    void onDisconnect(NimBLEServer* srv,
                      NimBLEConnInfo& info, int reason) override {
        uint16_t handle = info.getConnHandle();
        DBGE("[SERVER] Disconnected handle=%d reason=0x%03X\n",
            handle, reason);

        if (handle == s_conn_handle) {
            g_device_connected = false;
            s_conn_handle      = BLE_HS_CONN_HANDLE_NONE;
            s_do_disconnect    = false;

            // Disconnected in pairing mode = pairing complete → reboot
            // (if onAuthenticationComplete did not set g_pairing_mode to false,
            //  this counts as success and a reboot is scheduled)
            if (g_pairing_mode) {
                sys_event(EVT_PAIRING_OK);
                DBGE("[SERVER] pairing complete → reboot\n");
                g_pairing_mode    = false;
                s_reboot_pending  = true;
                s_reboot_reason   = "pairing complete";
                return;
            }
        }

        // If pairing mode is still active and no reboot is scheduled, resume advertising
        //   - the user cancelled pairing or the connection failed
        //   - advertising resumes so it can be retried within the 60 s timeout
        if (!s_reboot_pending && g_pairing_mode) {
            DBG("[SERVER] pairing mode continues → advertising resumed\n");
            server_set_pairing_adv(true);
            server_start_advertising();
        }
    }

    // ── onAuthenticationComplete: pairing/authentication complete ─────────
    // This callback is the heart of the project. The iPhone's IRK is extracted here.
    //
    // [Call order]
    //   1. the iPhone requests a connection
    //   2. onConnect → calls startSecurity()
    //   3. pairing proceeds via the SMP protocol (user pop-up etc.)
    //   4. bonding complete → here, onAuthenticationComplete
    //   5. extract the IRK → save to a slot → disconnect
    //   6. onDisconnect → schedule a reboot
    void onAuthenticationComplete(NimBLEConnInfo& info) override {
        bool bonded = info.isBonded();
        DBG("[SERVER] Auth complete bonded=%d\n", bonded);

        // If bonding failed, end at once
        if (!bonded) {
            s_do_disconnect = true;
            return;
        }

        // ── Extract the address information ──────────────────────────────────
        // OTA address: the RPA (or public) the iPhone used to advertise/connect
        // ID  address: the real identity address resolved with the IRK (public)
        NimBLEAddress ota_addr = info.getAddress();
        NimBLEAddress id_addr  = info.getIdAddress();
        DBG("[SERVER] OTA Addr: %s (type=%d)\n",
            ota_addr.toString().c_str(), ota_addr.getType());
        DBG("[SERVER] ID  Addr: %s (type=%d)\n",
            id_addr.toString().c_str(), id_addr.getType());

        // ── Extract and verify the IRK by three paths ──────────────────────────
        // The IRK can be obtained from three places. Try them all and pick the right one by checking the OTA address.
        //   path 1: g_nimble_peer_irk (captured live by the ble_sm.c patch)
        //   path 2: bond store (persisted in NVS)
        //   path 3: peer_irk reversed (in case of an endianness issue)
        uint8_t irk[16] = {0};
        const uint8_t* raw = ota_addr.getVal();

        bool ota_is_rpa = (ota_addr.getType() == BLE_ADDR_RANDOM) &&
                          ((raw[5] & 0xC0) == 0x40);

        // log path 1
        DBG("[SERVER] peer_keys.irk: %02X %02X %02X %02X %02X %02X %02X %02X"
            " %02X %02X %02X %02X %02X %02X %02X %02X\n",
            g_nimble_peer_irk[0],g_nimble_peer_irk[1],
            g_nimble_peer_irk[2],g_nimble_peer_irk[3],
            g_nimble_peer_irk[4],g_nimble_peer_irk[5],
            g_nimble_peer_irk[6],g_nimble_peer_irk[7],
            g_nimble_peer_irk[8],g_nimble_peer_irk[9],
            g_nimble_peer_irk[10],g_nimble_peer_irk[11],
            g_nimble_peer_irk[12],g_nimble_peer_irk[13],
            g_nimble_peer_irk[14],g_nimble_peer_irk[15]);

        // Path 2: read from the bond store
        uint8_t val_irk[16] = {0};
        if (extract_irk_from_bond(id_addr, val_irk)) {
            DBG("[SERVER] val.irk      : %02X %02X %02X %02X %02X %02X %02X %02X"
                " %02X %02X %02X %02X %02X %02X %02X %02X\n",
                val_irk[0],val_irk[1],val_irk[2],val_irk[3],
                val_irk[4],val_irk[5],val_irk[6],val_irk[7],
                val_irk[8],val_irk[9],val_irk[10],val_irk[11],
                val_irk[12],val_irk[13],val_irk[14],val_irk[15]);
        }

        // ── If the OTA address is an RPA, check each IRK against it ──────────
        if (ota_is_rpa) {
            bool ok_peer = scanner_rpa_check(raw, g_nimble_peer_irk);
            bool ok_val  = scanner_rpa_check(raw, val_irk);

            // path 3: try peer_irk reversed (endianness issue)
            uint8_t peer_rev[16];
            for (int i = 0; i < 16; i++) peer_rev[i] = g_nimble_peer_irk[15-i];
            bool ok_peer_rev = scanner_rpa_check(raw, peer_rev);

            DBG("[SERVER] OTA check: peer_irk=%d val_irk=%d peer_irk_rev=%d\n",
                ok_peer, ok_val, ok_peer_rev);

            // store the path that succeeded (priority: peer > peer_rev > val)
            if (ok_peer)          memcpy(irk, g_nimble_peer_irk, 16);
            else if (ok_peer_rev) memcpy(irk, peer_rev, 16);
            else if (ok_val)      memcpy(irk, val_irk, 16);
            else {
                // all failed → try saving peer_irk anyway (for debugging)
                memcpy(irk, g_nimble_peer_irk, 16);
                DBG("[SERVER] ⚠️ OTA check failed → saving peer_irk\n");
            }
        } else {
            // not an RPA, so cannot verify → use peer_irk as is
            memcpy(irk, g_nimble_peer_irk, 16);
        }

        // ── IRK validity (fail if all 0x00) ─────────────────
        bool irk_valid = false;
        for (int i = 0; i < 16; i++) {
            if (irk[i] != 0x00) { irk_valid = true; break; }
        }
        if (!irk_valid) {
            DBGE("[SERVER] IRK all 0x00 → disconnect\n");
            s_do_disconnect = true;
            return;
        }

        // ── Pairing mode: save the device + schedule a reboot ────────────
        if (g_pairing_mode) {
            //   - save to a slot with the IRK and identity address
            //   - for an existing slot, overwrite that number (re-learning)
            //   - RSSI marked 0 → learned automatically by scanning after the reboot
            //   - label is the default (DEV00 etc.); hint to rename it manually with CLI rename
            uint8_t slot = registry_save_device(irk, id_addr.getVal());

            if (slot < MAX_DEVICE_NUM) {
                registry_update_rssi(slot, 0);   // to be learned automatically after the reboot
                DBGE("[SERVER] 📝 slot %d registered (label: DEV%02d)\n", slot, slot);
                DBGE("[SERVER] 📏 RSSI learning scheduled (collected automatically after reboot)\n");
                DBGE("[SERVER] 💡 set a name in the terminal with 'rename %d <name>'\n",
                     slot);
            } else {
                DBGE("[SERVER] ⚠️ failed to save the device\n");
            }
            s_do_disconnect = true;
            // if g_pairing_mode is still true in onDisconnect, a reboot is scheduled
        }
        // [Normal-mode branch removed]
        //   Advertising is normally OFF, so connections hardly ever happen.
        //   Even if an exceptional connection occurs, s_do_disconnect stays
        //   false and the BLE stack tidies up by itself (connection timeout).
    }
};


// ═══════════════════════════════════════════════════════════
//  Initialisation (called from setup)
// ═══════════════════════════════════════════════════════════

// [Why initialisation order matters]
//   NimBLE's internal state machine is sensitive to initialisation order.
//   1. NimBLEDevice::init()
//   2. security settings (setSecurity*)
//   3. create the server/services
//   4. create the characteristics
//   5. start advertising once and stop (normalises the GAP service)
void server_init(const char* dev_name) {
    strncpy(s_dev_name, dev_name, sizeof(s_dev_name) - 1);
    DBGE("[SERVER] BLE Name: %s\n", s_dev_name);

    // ── 1) Basic NimBLE initialisation ───────────────────────────
    NimBLEDevice::init(s_dev_name);
    NimBLEDevice::setMTU(256);                           // ATT MTU (maximum transfer unit)
    NimBLEDevice::setOwnAddrType(BLE_OWN_ADDR_PUBLIC);   // our device address is fixed Public
    NimBLEDevice::setPower(ESP_PWR_LVL_P9);              // maximum power +9dBm

    // ── 2) Security settings (bonding + MITM + secure connections) ─────
    // - bond=true: allow bonding (keys persisted)
    // - mitm=true: man-in-the-middle protection
    // - sc=true  : LE Secure Connections (ECDH based)
    NimBLEDevice::setSecurityAuth(true, true, true);
    NimBLEDevice::setSecurityPasskey(BLE_PASSKEY);

    // IO capability: no display/keyboard → Just Works pairing
    // (done with a single OK on the user pop-up "Connect?")
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

    // ── 3) Create the server / services ────────────────────────
    s_server = NimBLEDevice::createServer();
    s_server->setCallbacks(new FableServerCallbacks());
    s_server->advertiseOnDisconnect(false);   // no automatic advertising on disconnect
    // NOTE: never call setDeviceName() again - already set in init()
    //       a second call reinitialises the GAP service → may assert

    // ── 4) Build the HID service (0x1812) ─────────────────────
    NimBLEService* hid = s_server->createService(
        NimBLEUUID(HID_SVC_UUID));

    // HID Information: bcdHID=1.11 (0x0111), bCountryCode=0, flags=0x02
    //   flags=0x02 = NormallyConnectable (an ordinarily connectable device)
    NimBLECharacteristic* hid_info = hid->createCharacteristic(
        NimBLEUUID(HID_INFO_UUID), NIMBLE_PROPERTY::READ);
    uint8_t hid_info_val[] = {0x11, 0x01, 0x00, 0x02};
    hid_info->setValue(hid_info_val, sizeof(hid_info_val));

    // HID Control Point (receives control requests from the host, unused)
    hid->createCharacteristic(
        NimBLEUUID(HID_CTRL_UUID),
        NIMBLE_PROPERTY::WRITE_NR);

    // Report Map: the dummy keyboard descriptor defined above
    NimBLECharacteristic* report_map = hid->createCharacteristic(
        NimBLEUUID(HID_REPORT_MAP_UUID), NIMBLE_PROPERTY::READ);
    report_map->setValue(s_hid_report_map, sizeof(s_hid_report_map));

    // Report (input): the actual key input data (readable only when encrypted)
    NimBLECharacteristic* report = hid->createCharacteristic(
        NimBLEUUID(HID_REPORT_UUID),
        NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY |
        NIMBLE_PROPERTY::READ_ENC);
    uint8_t report_val[8] = {0};
    report->setValue(report_val, sizeof(report_val));

    hid->start();
    DBG("[SERVER] HID service OK\n");

    // ── 4-B) Build the HRS service (0x180D) ───────────────────────
    // [Purpose] Advertise the Heart Rate Service + register it in GATT so the
    //           device appears in the "Health Devices" category of the Apple
    //           Watch's Bluetooth settings.
    //           No actual heart rate is sent (no notify call)
    //           → the Health app sees only "a device with no data" and records nothing.
    //
    // [Layout] Just one minimal characteristic:
    //        0x2A37 Heart Rate Measurement [NOTIFY], value={flags=0, HR=0}
    //          Body Sensor Location / Control Point are optional and left out.
    //
    // [Caution] HRS stays resident in the GATT table at all times; only the adverts toggle.
    //           Even if an already bonded device looks for 0x180D during GATT
    //           discovery, the service exists, so it is not disconnected.
    NimBLEService* hrs = s_server->createService(NimBLEUUID(HRS_SVC_UUID));

    // Heart Rate Measurement: NOTIFY only.
    // The HRS standard requires no encryption — the Apple Watch only reaches
    // this characteristic after bonding, so there is no real security issue.
    NimBLECharacteristic* hrs_meas = hrs->createCharacteristic(
        NimBLEUUID(HRS_MEAS_UUID), NIMBLE_PROPERTY::NOTIFY);
    uint8_t hrs_meas_val[2] = {0x00, 0x00};   // flags=0 (HR is 8-bit), HR=0
    hrs_meas->setValue(hrs_meas_val, sizeof(hrs_meas_val));

    hrs->start();
    DBG("[SERVER] HRS service OK (dummy, for Apple Watch)\n");

    // ── 5) Start advertising once and stop at once (the key trick) ────
    // Advertising is switched on and off once so the BLE stack (GAP service) initialises properly.
    // - if getAdvertising() is first called later, without ever having advertised
    //   since init(), a GAP service reinitialisation is triggered and asserts
    // - fix: advertise once at init() → wait 100 ms → stop
    // - advertising is normally OFF, so this brief exposure is hardly noticed
    server_set_pairing_adv(false);   // set the advertising parameters
    server_start_advertising();       // start once
    delay(100);                       // time for the BLE stack to settle
    server_stop_advertising();        // stop at once

    DBGE("[SERVER] advertising normally OFF (short-press the learn key for pairing mode)\n");
    DBG("[SERVER] init OK\n");
}


// ═══════════════════════════════════════════════════════════
//  Advertising control
// ═══════════════════════════════════════════════════════════

// Set the advertising parameters and data (stop → build data → the caller restarts)
// fast_adv=true  → Pairing Mode (20-30 ms, fast discovery by iPhone/Watch)
// fast_adv=false → Normal Mode  (100-200 ms, passed through only once at init)
//
// [Pairing-mode advert layout]
//   Adv Data:
//     - Flags (3 bytes)
//     - Complete List of 16-bit UUIDs: HID(0x1812) + HRS(0x180D)  (6 bytes)
//     - Appearance: HID or HRS (see s_adv_appearance_is_hid, 4 bytes)
//     total ~13 bytes  (within the 31-byte limit)
//   Scan Response:
//     - Complete Local Name: "FABLE-XXXXXXXX-KEY"
//
// [Why the name is not in the adv data]
//   The name (19 characters) alone takes 21 bytes. With both HID+HRS UUIDs it exceeds 31 bytes.
//   An active scanner requests the Scan Response separately, so showing it
//   in the iPhone/Watch settings menu is no problem.
//
// [Normal (fast_adv=false) layout]
//   Passed through only once at init (to initialise the GAP service). Not used in practice.
//   Kept safely as HID only.
void server_set_pairing_adv(bool fast_adv) {
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    adv->stop();   // make sure the existing advert is stopped before changing it

    // ── Advertisement Data ───────────────────────────────────
    NimBLEAdvertisementData advData;
    advData.setFlags(0x06);    // LE General Discoverable + BR/EDR Not Supported

    if (g_pairing_mode) {
        // Pairing mode: advertise both HID + HRS → found by both iPhone & Apple Watch
        advData.addServiceUUID(NimBLEUUID(HID_SVC_UUID));
        advData.addServiceUUID(NimBLEUUID(HRS_SVC_UUID));
        // Appearance according to the toggle state
        advData.setAppearance(s_adv_appearance_is_hid
                              ? APPEARANCE_HID_KBD
                              : APPEARANCE_HRS_GEN);
    } else {
        // Normal (passed through at init): HID only
        advData.addServiceUUID(NimBLEUUID(HID_SVC_UUID));
        advData.setAppearance(APPEARANCE_HID_KBD);
    }

    if (fast_adv) {
        // 20-30 ms: iPhone/Watch can find it within 1-2 s
        adv->setMinInterval(0x20);   // 0x20 * 0.625ms = 20ms
        adv->setMaxInterval(0x30);   // 0x30 * 0.625ms = 30ms
        // Called every time it toggles every 500 ms in pairing mode, so
        // printed only at ll=4 (VERBOSE) and above — quiet at the usual ll=2/3
        DBGV("[SERVER] advertising → %s (Pairing, fast)\n",
             g_pairing_mode
               ? (s_adv_appearance_is_hid ? "HID Keyboard" : "Heart Rate Sensor")
               : "HID Keyboard");
    } else {
        // 100-200 ms: low-power mode (not used now, only passed through at init)
        adv->setMinInterval(0xA0);   // 100ms
        adv->setMaxInterval(0x140);  // 200ms
        DBGV("[SERVER] advertising → HID Keyboard (Normal, slow)\n");
    }

    adv->setAdvertisementData(advData);

    // Name in the Scan Response (saves adv data space)
    NimBLEAdvertisementData scanResp;
    scanResp.setName(s_dev_name);
    adv->setScanResponseData(scanResp);
}

void server_start_advertising() {
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    if (adv->isAdvertising()) return;   // ignore if already on
    adv->start();
    // Called every 500 ms when toggling in pairing mode, so printed only at ll=4 (VERBOSE) and above
    DBGV("[SERVER] Advertising (name=%s)\n", s_dev_name);
}

void server_stop_advertising() {
    NimBLEDevice::getAdvertising()->stop();
}


// ═══════════════════════════════════════════════════════════
//  Entering pairing mode
// ═══════════════════════════════════════════════════════════

// Called on a short learn-key press or the CLI `pr` command.
// - sets g_pairing_mode to true
// - resets the Appearance toggle state (starting with HID)
// - switches advertising fully off and on again (bypasses the iPhone BT cache)
// - applies the fast adv parameters
void server_set_pairing_mode(bool enable) {
    g_pairing_mode = enable;
    if (enable) {
        // No need to call scanner_rssi_learn_reset():
        //   pairing always ends in a reboot, and scanner_init() resets the learning buffers

        // Reset the alternating toggle state: start with HID, 500 ms until the first toggle
        s_adv_appearance_is_hid  = true;
        s_last_appearance_toggle = millis();

        // Bypass the iPhone BT cache: stop advertising fully, then restart
        // (if the same advert continues, the iPhone reuses its cache as a "known device")
        NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
        adv->stop();
        delay(100);

        server_set_pairing_adv(true);     // fast adv (20~30ms)
        server_start_advertising();
        DBGE("[SERVER] Pairing mode ON → Fast adv (HID ⇄ HRS toggle @500ms)\n");
        DBGE("[SERVER] 💡 iPhone: Settings→Bluetooth\n");
        DBGE("[SERVER] 💡 Watch:  Settings→Bluetooth→Health Devices\n");
    }
}


// ═══════════════════════════════════════════════════════════
//  Work in the loop context (jobs scheduled by callbacks)
// ═══════════════════════════════════════════════════════════

// [Why handle it in loop]
//   BLE callbacks run in NimBLE's internal task context. Calling disconnect/
//   reboot directly there means the task cutting itself off → stack corruption.
//   Callbacks only raise flags; here they are handled safely in order.
void server_task() {
    // 1) Alternating Appearance in pairing mode
    //    [Purpose] The iPhone finds this device in its BT settings through the
    //              HID Appearance, the Apple Watch through the HRS one. Toggling
    //              every 500 ms makes both visible within each OS's scan window.
    //    [Guards] runs only when all four are true:
    //           - g_pairing_mode        : pairing mode ON
    //           - !g_device_connected   : not connected (no toggling during the IRK exchange)
    //           - !s_do_disconnect      : no disconnect scheduled
    //           - !s_reboot_pending     : no reboot scheduled
    //    [How] adv stop → rebuild data → start (every 500 ms)
    if (g_pairing_mode
        && !g_device_connected
        && !s_do_disconnect
        && !s_reboot_pending) {
        uint32_t now = millis();
        if (now - s_last_appearance_toggle >= APPEARANCE_TOGGLE_MS) {
            s_last_appearance_toggle = now;
            s_adv_appearance_is_hid = !s_adv_appearance_is_hid;

            NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
            if (adv->isAdvertising()) {
                adv->stop();
                server_set_pairing_adv(true);     // apply the new Appearance
                server_start_advertising();
            }
        }
    }

    // 2) Handle a disconnect request
    if (s_do_disconnect) {
        delay(DISCONNECT_DELAY_MS);   // room for the last data to go out
        server_disconnect();
        s_do_disconnect = false;
    }

    // 3) Handle a reboot request (safe only after the disconnect has finished)
    if (s_reboot_pending) {
        delay(300);   // wait for the log flush + disconnect to finish
        utils_reboot(s_reboot_reason ? s_reboot_reason : "scheduled");
        // utils_reboot() does not return (ESP.restart)
    }
}


// ═══════════════════════════════════════════════════════════
//  Forced disconnect
// ═══════════════════════════════════════════════════════════

// Drop the current connection from the server side. Called by the callbacks' scheduled handling or the CLI.
void server_disconnect() {
    if (s_server && s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        s_server->disconnect(s_conn_handle);
    }
}
