/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  ble_server.cpp — BLE GATT Server 구현
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 *
 *  Target: NimBLE-Arduino 2.5.0, Arduino-ESP32 3.3.x
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 파일의 구조]
 *    1. HID Report Descriptor (더미 키보드 정의)
 *    2. FableServerCallbacks 클래스 (연결/해제/인증 콜백)
 *    3. server_init() — HID + HRS 서비스 구성 및 초기 광고 시동
 *    4. 광고 제어 함수들 (Appearance 교차 광고 포함)
 *    5. server_task() — 콜백에서 예약된 작업 + 토글 처리
 *
 *  [Apple Watch 페어링을 동시에 지원하는 방식]
 *    iPhone 의 BT 설정은 HID 프로파일 중심으로 기기를 표시하지만,
 *    Apple Watch 의 설정 메뉴는 "Health Devices" 섹션에서 Heart Rate
 *    Service (HRS, 0x180D) 를 가진 기기만 보여줍니다. 두 메뉴 모두에
 *    노출되게 하려면 다음 기법이 필요합니다:
 *      - HRS (0x180D) 서비스를 GATT 에 상주시킴
 *      - 페어링 모드 동안 500 ms 마다 Appearance 를 HID ⇄ HRS 토글
 *      - UUID 리스트는 항상 HID + HRS 모두 광고
 *      - Name 은 Scan Response 전용 (Adv Data 31 bytes 를 UUID 에 양보)
 *      - 실제 심박 notify 는 절대 전송 안 함 → 건강 앱과 충돌 없음
 *
 *  [설계 핵심 패턴 — "콜백은 예약만, 실행은 loop()"]
 *    BLE 콜백 내부에서 재부팅 / disconnect 같은 무거운 작업을 직접
 *    수행하면 NimBLE 스택 내부 상태가 손상될 수 있습니다.
 *    → 콜백에서는 static 플래그만 세팅하고, 실제 작업은 loop() 가
 *      호출하는 server_task() 에서 처리합니다.
 *
 *  [RPA 기반 신원 확인 흐름]
 *    iPhone 또는 Apple Watch 가 연결해 오면:
 *      1) onConnect                   → startSecurity() 호출
 *      2) NimBLE 내부 SMP 프로토콜     → IRK 교환
 *      3) onAuthenticationComplete    → IRK 확보
 *      4) 3 경로 검증 (peer_irk / val_irk / reversed)
 *      5) RPA 검증 성공한 IRK 만 registry 에 저장
 *      6) disconnect 예약 → 재부팅 예약
 *
 *  [페어링 진입 경로 통일]
 *    물리 학습키 / USB CLI / 웹 UI "페어링 시작" 버튼 — 세 경로 모두
 *    ble_server_start_pairing() 으로 수렴합니다. 즉 모든 진입 경로에서
 *    동일한 FSM 전이가 일어나며, 로그 메시지도 통일됩니다.
 * ════════════════════════════════════════════════════════════════
 */
#include "ble_server.h"
#include "device_registry.h"
#include "door_ctrl.h"
#include "sys_state.h"
#include "utils.h"
#include "ble_scanner.h"

// NimBLE 내부 C API 헤더 (peer_keys 접근용)
extern "C" {
  #include "host/ble_store.h"
  int ble_hs_pvcy_our_irk(const uint8_t **out_irk);
}


// ═══════════════════════════════════════════════════════════
//  전역 변수 (외부 공개)
// ═══════════════════════════════════════════════════════════
// NimBLE 라이브러리의 ble_sm.c 패치로, 페어링 SMP 중 peer IRK가
// 생성되는 시점에 이 전역에 복사됩니다. (원본 NimBLE은 peer_keys를
// 내부에만 두고 노출하지 않아 이 패치로 추출)
uint8_t g_nimble_peer_irk[16] = {0};

bool g_device_connected = false;  // 현재 BT 연결 중인지
bool g_pairing_mode     = false;  // 페어링 모드 활성
int  g_connected_rssi   = 0;      // (미사용, 향후 확장용)


// ═══════════════════════════════════════════════════════════
//  모듈 내부 상태
// ═══════════════════════════════════════════════════════════
static NimBLEServer* s_server = nullptr;
static char     s_dev_name[40]   = {0};                   // "FABLE-XXXXXXXX-KEY"
static bool     s_do_disconnect  = false;                 // disconnect 예약
static uint16_t s_conn_handle    = BLE_HS_CONN_HANDLE_NONE;

// 콜백에서 직접 재부팅하면 BLE 스택 꼬임 → loop 컨텍스트로 예약
static bool        s_reboot_pending = false;
static const char* s_reboot_reason  = nullptr;

// ── 페어링 모드 Appearance 교차 광고 상태 ────────────────
// iPhone은 HID(0x03C1)로, Apple Watch는 HRS(0x0340) Appearance로
// 각자 선호 카테고리에 이 기기를 노출시킵니다. 광고 한 패킷에는
// Appearance가 하나만 들어가므로, 페어링 모드 동안 server_task()가
// 500ms 주기로 두 값을 번갈아 광고합니다.
// UUID 리스트는 토글과 무관하게 항상 HID + HRS 둘 다 포함됩니다.
static bool     s_adv_appearance_is_hid   = true;         // 현재 Appearance (true=HID, false=HRS)
static uint32_t s_last_appearance_toggle  = 0;            // 마지막 토글 시각 (millis)
static constexpr uint32_t APPEARANCE_TOGGLE_MS = 500;     // 토글 주기


// ═══════════════════════════════════════════════════════════
//  HID Report Descriptor (더미 키보드)
// ═══════════════════════════════════════════════════════════
// [목적] iPhone/Watch BT 설정에 HID 기기로 표시되게 함. 실제 키
//        입력은 전혀 보내지 않음.
//
// [구조 요약] 표준 USB HID Keyboard의 최소 형태:
//   - Modifier byte (8 bits): Ctrl, Shift, Alt, GUI 등
//   - Reserved byte (8 bits): 항상 0x00
//   - Key array (6 bytes): 동시에 누른 키 최대 6개
//
// [HID Descriptor 해석]
//   0x05 0x01  Usage Page (Generic Desktop)
//   0x09 0x06  Usage (Keyboard)
//   0xA1 0x01  Collection (Application)
//     ... (Modifier 비트 필드)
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
//  IRK 추출 (Bond Store에서)
// ═══════════════════════════════════════════════════════════

// NimBLE의 bond store(NVS)에서 Identity Address로 peer IRK 조회.
// ble_store_read_peer_sec는 NimBLE 내부 API.
//
// 이 함수는 g_nimble_peer_irk(RAM 전역)과 별개로, 실제 영속 저장된
// bond 레코드를 읽어옵니다. 두 값이 다를 수 있어 양쪽 모두 확인.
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
//  Server 콜백 (연결/해제/인증 이벤트 처리)
// ═══════════════════════════════════════════════════════════
class FableServerCallbacks : public NimBLEServerCallbacks {

    // ── onConnect: 연결 성공 직후 호출 ──────────────────────
    // 이 시점엔 아직 인증/암호화 안 됨. Security 프로세스 시작시킴.
    void onConnect(NimBLEServer* srv,
                   NimBLEConnInfo& info) override {
        uint16_t handle = info.getConnHandle();

        g_device_connected = true;
        s_conn_handle      = handle;
        s_do_disconnect    = false;

        DBGE("[SERVER] BT Connected: %s handle=%d\n",
             info.getAddress().toString().c_str(), handle);
        DBGE("[SERVER] MTU=%d\n", NimBLEDevice::getMTU());

        // 모든 연결은 Security 요청 (Bond 검증 또는 신규 페어링)
        //   - 페어링 모드 + 신규 기기: SMP로 Bonding 시작
        //   - 페어링 모드 + 기존 기기: 기존 Bond 재사용 또는 재생성
        //   - 일반 모드: 기존 Bond로 Auth → 없으면 onAuthenticationComplete(bonded=false) → disconnect
        NimBLEDevice::startSecurity(handle);
    }

    // ── onDisconnect: 연결 해제 시 ──────────────────────────
    // reason 코드는 BLE 스펙의 HCI error code.
    //   0x213 = Remote User Terminated
    //   0x216 = Connection Terminated by Local Host
    //   기타 에러는 NimBLE 소스의 ble_hs.h 참조
    void onDisconnect(NimBLEServer* srv,
                      NimBLEConnInfo& info, int reason) override {
        uint16_t handle = info.getConnHandle();
        DBGE("[SERVER] Disconnected handle=%d reason=0x%03X\n",
            handle, reason);

        if (handle == s_conn_handle) {
            g_device_connected = false;
            s_conn_handle      = BLE_HS_CONN_HANDLE_NONE;
            s_do_disconnect    = false;

            // 페어링 모드에서 끊겼다면 = 페어링 완료 → 재부팅
            // (onAuthenticationComplete에서 g_pairing_mode를 false로 바꾸지 않으면
            //  여기서 성공으로 간주하고 재부팅 예약)
            if (g_pairing_mode) {
                sys_event(EVT_PAIRING_OK);
                DBGE("[SERVER] 페어링 완료 → 재부팅\n");
                g_pairing_mode    = false;
                s_reboot_pending  = true;
                s_reboot_reason   = "pairing complete";
                return;
            }
        }

        // 페어링 모드가 아직 활성이고 재부팅 예약이 없으면 광고 재개
        //   - 사용자가 페어링 취소했거나 연결 실패한 경우
        //   - 60초 타임아웃 내에 다시 시도 가능하게 광고 재개
        if (!s_reboot_pending && g_pairing_mode) {
            DBG("[SERVER] 페어링 모드 지속 → 광고 재개\n");
            server_set_pairing_adv(true);
            server_start_advertising();
        }
    }

    // ── onAuthenticationComplete: 페어링/인증 완료 ─────────
    // 이 콜백이 이 프로젝트의 핵심. iPhone의 IRK를 여기서 추출.
    //
    // [호출 순서]
    //   1. iPhone이 연결 요청
    //   2. onConnect → startSecurity() 호출
    //   3. SMP 프로토콜로 페어링 진행 (사용자 팝업 등)
    //   4. Bonding 완료 → onAuthenticationComplete 여기
    //   5. IRK 추출 → 슬롯 저장 → disconnect
    //   6. onDisconnect → 재부팅 예약
    void onAuthenticationComplete(NimBLEConnInfo& info) override {
        bool bonded = info.isBonded();
        DBG("[SERVER] Auth complete bonded=%d\n", bonded);

        // Bond 실패면 즉시 종료
        if (!bonded) {
            s_do_disconnect = true;
            return;
        }

        // ── 주소 정보 추출 ──────────────────────────────────
        // OTA Address: iPhone이 광고/연결에 사용한 RPA (또는 public)
        // ID  Address: IRK로 해석된 실제 Identity Address (public)
        NimBLEAddress ota_addr = info.getAddress();
        NimBLEAddress id_addr  = info.getIdAddress();
        DBG("[SERVER] OTA Addr: %s (type=%d)\n",
            ota_addr.toString().c_str(), ota_addr.getType());
        DBG("[SERVER] ID  Addr: %s (type=%d)\n",
            id_addr.toString().c_str(), id_addr.getType());

        // ── IRK 3경로 추출 및 검증 ──────────────────────────
        // IRK는 3곳에서 얻을 수 있음. 모두 시도하고 OTA 주소 검증으로 정답 선택.
        //   경로 1: g_nimble_peer_irk (ble_sm.c 패치로 실시간 캡처)
        //   경로 2: bond store (NVS 영속 저장)
        //   경로 3: peer_irk를 reverse한 것 (엔디안 이슈 대비)
        uint8_t irk[16] = {0};
        const uint8_t* raw = ota_addr.getVal();

        bool ota_is_rpa = (ota_addr.getType() == BLE_ADDR_RANDOM) &&
                          ((raw[5] & 0xC0) == 0x40);

        // 경로 1 로그 출력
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

        // 경로 2: Bond Store에서 읽기
        uint8_t val_irk[16] = {0};
        if (extract_irk_from_bond(id_addr, val_irk)) {
            DBG("[SERVER] val.irk      : %02X %02X %02X %02X %02X %02X %02X %02X"
                " %02X %02X %02X %02X %02X %02X %02X %02X\n",
                val_irk[0],val_irk[1],val_irk[2],val_irk[3],
                val_irk[4],val_irk[5],val_irk[6],val_irk[7],
                val_irk[8],val_irk[9],val_irk[10],val_irk[11],
                val_irk[12],val_irk[13],val_irk[14],val_irk[15]);
        }

        // ── OTA 주소가 RPA면 IRK 각각에 대해 검증 ──────────
        if (ota_is_rpa) {
            bool ok_peer = scanner_rpa_check(raw, g_nimble_peer_irk);
            bool ok_val  = scanner_rpa_check(raw, val_irk);

            // 경로 3: peer_irk 뒤집어서 시도 (엔디안 이슈)
            uint8_t peer_rev[16];
            for (int i = 0; i < 16; i++) peer_rev[i] = g_nimble_peer_irk[15-i];
            bool ok_peer_rev = scanner_rpa_check(raw, peer_rev);

            DBG("[SERVER] OTA 검증: peer_irk=%d val_irk=%d peer_irk_rev=%d\n",
                ok_peer, ok_val, ok_peer_rev);

            // 성공한 경로를 저장 (우선순위: peer > peer_rev > val)
            if (ok_peer)          memcpy(irk, g_nimble_peer_irk, 16);
            else if (ok_peer_rev) memcpy(irk, peer_rev, 16);
            else if (ok_val)      memcpy(irk, val_irk, 16);
            else {
                // 전부 실패 → peer_irk로라도 저장 시도 (디버깅용)
                memcpy(irk, g_nimble_peer_irk, 16);
                DBG("[SERVER] ⚠️ OTA 검증 실패 → peer_irk 저장\n");
            }
        } else {
            // RPA 아니면 검증 불가 → peer_irk 그대로 사용
            memcpy(irk, g_nimble_peer_irk, 16);
        }

        // ── IRK 유효성 (모두 0x00이면 실패) ─────────────────
        bool irk_valid = false;
        for (int i = 0; i < 16; i++) {
            if (irk[i] != 0x00) { irk_valid = true; break; }
        }
        if (!irk_valid) {
            DBGE("[SERVER] IRK 모두 0x00 → disconnect\n");
            s_do_disconnect = true;
            return;
        }

        // ── 페어링 모드: 기기 저장 + 재부팅 예약 ────────────
        if (g_pairing_mode) {
            //   - IRK와 Identity Address로 슬롯에 저장
            //   - 기존 슬롯이면 그 번호로 덮어쓰기 (재학습)
            //   - RSSI는 0으로 마킹 → 재부팅 후 스캔으로 자동 학습
            //   - 레이블은 기본값(DEV00 등), CLI rename으로 수동 변경 안내
            uint8_t slot = registry_save_device(irk, id_addr.getVal());

            if (slot < MAX_DEVICE_NUM) {
                registry_update_rssi(slot, 0);   // 재부팅 후 자동 학습 대상
                DBGE("[SERVER] 📝 슬롯 %d 등록 완료 (레이블: DEV%02d)\n", slot, slot);
                DBGE("[SERVER] 📏 RSSI 학습 예약 (재부팅 후 자동 수집)\n");
                DBGE("[SERVER] 💡 터미널에서 'rename %d <이름>' 으로 이름 설정 가능\n",
                     slot);
            } else {
                DBGE("[SERVER] ⚠️ 기기 저장 실패\n");
            }
            s_do_disconnect = true;
            // onDisconnect에서 g_pairing_mode가 아직 true면 재부팅 예약됨
        }
        // [일반 모드 분기 제거됨]
        //   평상시 광고 OFF라 연결 자체가 거의 발생 안 함.
        //   만약 예외적 연결이 있더라도 s_do_disconnect=false 유지되므로
        //   BLE 스택이 자동으로 정리 (connection timeout).
    }
};


// ═══════════════════════════════════════════════════════════
//  초기화 (setup에서 호출)
// ═══════════════════════════════════════════════════════════

// [초기화 순서의 중요성]
//   NimBLE의 내부 상태 머신은 초기화 순서에 민감합니다.
//   1. NimBLEDevice::init()
//   2. 보안 설정 (setSecurity*)
//   3. Server/Service 생성
//   4. Characteristic 생성
//   5. 광고 한 번 시작했다 중지 (GAP service 정상화)
void server_init(const char* dev_name) {
    strncpy(s_dev_name, dev_name, sizeof(s_dev_name) - 1);
    DBGE("[SERVER] BLE Name: %s\n", s_dev_name);

    // ── 1) NimBLE 기본 초기화 ───────────────────────────
    NimBLEDevice::init(s_dev_name);
    NimBLEDevice::setMTU(256);                           // ATT MTU (최대 전송 단위)
    NimBLEDevice::setOwnAddrType(BLE_OWN_ADDR_PUBLIC);   // 우리 기기 주소는 Public 고정
    NimBLEDevice::setPower(ESP_PWR_LVL_P9);              // 최대 출력 +9dBm

    // ── 2) 보안 설정 (Bonding + MITM + Secure Conn) ─────
    // - bond=true: Bonding 허용 (키 영속 저장)
    // - mitm=true: Man-in-the-Middle 방지
    // - sc=true  : LE Secure Connections (ECDH 기반)
    NimBLEDevice::setSecurityAuth(true, true, true);
    NimBLEDevice::setSecurityPasskey(BLE_PASSKEY);

    // IO 능력: 디스플레이/키보드 없음 → Just Works 페어링
    // (사용자 팝업 "연결하시겠습니까?"에 OK 한 번으로 완료)
    NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);

    // ── 3) Server / Service 생성 ────────────────────────
    s_server = NimBLEDevice::createServer();
    s_server->setCallbacks(new FableServerCallbacks());
    s_server->advertiseOnDisconnect(false);   // 연결 해제 시 자동 광고 금지
    // NOTE: setDeviceName() 중복 호출 금지 - init()에서 이미 설정됨
    //       중복 시 GAP service 재초기화 → assert 발생 가능

    // ── 4) HID Service (0x1812) 구성 ─────────────────────
    NimBLEService* hid = s_server->createService(
        NimBLEUUID(HID_SVC_UUID));

    // HID Information: bcdHID=1.11 (0x0111), bCountryCode=0, flags=0x02
    //   flags=0x02 = NormallyConnectable (일반 연결 가능 기기)
    NimBLECharacteristic* hid_info = hid->createCharacteristic(
        NimBLEUUID(HID_INFO_UUID), NIMBLE_PROPERTY::READ);
    uint8_t hid_info_val[] = {0x11, 0x01, 0x00, 0x02};
    hid_info->setValue(hid_info_val, sizeof(hid_info_val));

    // HID Control Point (호스트의 제어 요청 수신용, 미사용)
    hid->createCharacteristic(
        NimBLEUUID(HID_CTRL_UUID),
        NIMBLE_PROPERTY::WRITE_NR);

    // Report Map: 우리가 위에서 정의한 더미 키보드 descriptor
    NimBLECharacteristic* report_map = hid->createCharacteristic(
        NimBLEUUID(HID_REPORT_MAP_UUID), NIMBLE_PROPERTY::READ);
    report_map->setValue(s_hid_report_map, sizeof(s_hid_report_map));

    // Report (Input): 실제 키 입력 데이터 (암호화된 상태에서만 읽기)
    NimBLECharacteristic* report = hid->createCharacteristic(
        NimBLEUUID(HID_REPORT_UUID),
        NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::NOTIFY |
        NIMBLE_PROPERTY::READ_ENC);
    uint8_t report_val[8] = {0};
    report->setValue(report_val, sizeof(report_val));

    hid->start();
    DBG("[SERVER] HID service OK\n");

    // ── 4-B) HRS Service (0x180D) 구성 ───────────────────────
    // [목적] Apple Watch 블루투스 설정의 "Health Devices" 카테고리에
    //        노출되기 위해 Heart Rate Service를 광고 + GATT에 등록.
    //        실제 심박은 전송하지 않음 (notify 호출 없음)
    //        → 건강 앱은 "데이터 없는 기기"로만 인식하여 기록하지 않음.
    //
    // [구성] 최소 characteristic 하나만:
    //        0x2A37 Heart Rate Measurement [NOTIFY], value={flags=0, HR=0}
    //        Body Sensor Location / Control Point은 optional이라 미포함.
    //
    // [주의] HRS는 평상시에도 GATT 테이블에 상주. 광고에서만 토글.
    //        이미 본딩된 기기가 GATT discovery 시 0x180D를 찾더라도
    //        서비스가 존재하므로 disconnect 되지 않음.
    NimBLEService* hrs = s_server->createService(NimBLEUUID(HRS_SVC_UUID));

    // Heart Rate Measurement: NOTIFY only.
    // HRS 표준상 암호화 요구 없음 — Apple Watch는 본딩 후에만
    // 이 characteristic에 접근하므로 실질 보안 문제 없음.
    NimBLECharacteristic* hrs_meas = hrs->createCharacteristic(
        NimBLEUUID(HRS_MEAS_UUID), NIMBLE_PROPERTY::NOTIFY);
    uint8_t hrs_meas_val[2] = {0x00, 0x00};   // flags=0 (HR은 8bit), HR=0
    hrs_meas->setValue(hrs_meas_val, sizeof(hrs_meas_val));

    hrs->start();
    DBG("[SERVER] HRS service OK (dummy, for Apple Watch)\n");

    // ── 5) 광고 한 번 시작했다 즉시 중지 (핵심 트릭) ────
    // BLE 스택(GAP service) 정상 초기화를 위해 광고를 한 번 켰다 끕니다.
    // - init() 후 한 번도 광고 안 한 상태에서 나중에 getAdvertising()을 처음
    //   호출하면 GAP service 재초기화가 트리거되어 assert 발생
    // - 해결: init() 시점에 한 번 광고 → 100ms 대기 → 중지
    // - 평상시는 광고 OFF 상태라 이 잠깐의 노출은 거의 인지되지 않음
    server_set_pairing_adv(false);   // 광고 파라미터 설정
    server_start_advertising();       // 한 번 시작
    delay(100);                       // BLE 스택 안정화 시간
    server_stop_advertising();        // 즉시 중지

    DBGE("[SERVER] 평상시 광고 OFF (학습키 짧게 눌러 페어링 모드 진입)\n");
    DBG("[SERVER] init OK\n");
}


// ═══════════════════════════════════════════════════════════
//  광고 제어
// ═══════════════════════════════════════════════════════════

// 광고 파라미터 및 데이터 설정 (정지 → 데이터 구성 → 재시작은 호출부)
// fast_adv=true  → Pairing Mode (20~30ms, iPhone/Watch 빠른 발견)
// fast_adv=false → Normal Mode  (100~200ms, init 시 1회만 경유)
//
// [페어링 모드 광고 구성]
//   Adv Data:
//     - Flags (3 bytes)
//     - Complete List of 16-bit UUIDs: HID(0x1812) + HRS(0x180D)  (6 bytes)
//     - Appearance: HID 또는 HRS (s_adv_appearance_is_hid 참조, 4 bytes)
//     합계 ~13 bytes  (31 bytes 한도 내)
//   Scan Response:
//     - Complete Local Name: "FABLE-XXXXXXXX-KEY"
//
// [왜 Name을 Adv Data에 안 넣었는가]
//   Name(19자)만 해도 21 bytes. HID+HRS UUID 둘 다 넣으면 31바이트 초과.
//   Scan Response는 Active Scanner가 별도로 요청하여 받아가므로
//   iPhone/Watch 설정 메뉴 표시에는 문제 없음.
//
// [평상시 (fast_adv=false) 구성]
//   init 시에만 1회 경유 (GAP service 초기화용). 실 사용되지 않음.
//   안전하게 HID 단독 구성으로 유지.
void server_set_pairing_adv(bool fast_adv) {
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    adv->stop();   // 변경 전 기존 광고 확실히 중지

    // ── Advertisement Data ───────────────────────────────────
    NimBLEAdvertisementData advData;
    advData.setFlags(0x06);    // LE General Discoverable + BR/EDR Not Supported

    if (g_pairing_mode) {
        // 페어링 모드: HID + HRS 모두 광고 → iPhone & Apple Watch 양쪽 발견
        advData.addServiceUUID(NimBLEUUID(HID_SVC_UUID));
        advData.addServiceUUID(NimBLEUUID(HRS_SVC_UUID));
        // Appearance는 토글 상태에 따라
        advData.setAppearance(s_adv_appearance_is_hid
                              ? APPEARANCE_HID_KBD
                              : APPEARANCE_HRS_GEN);
    } else {
        // 평상시 (init 경유용): HID만
        advData.addServiceUUID(NimBLEUUID(HID_SVC_UUID));
        advData.setAppearance(APPEARANCE_HID_KBD);
    }

    if (fast_adv) {
        // 20~30ms: iPhone/Watch가 1~2초 내 발견 가능
        adv->setMinInterval(0x20);   // 0x20 * 0.625ms = 20ms
        adv->setMaxInterval(0x30);   // 0x30 * 0.625ms = 30ms
        // 페어링 모드에서 500ms마다 토글될 때마다 호출되므로
        // ll=4(VERBOSE) 이상에서만 출력 — 평상시 ll=2/3에서는 조용
        DBGV("[SERVER] 광고 → %s (Pairing, fast)\n",
             g_pairing_mode
               ? (s_adv_appearance_is_hid ? "HID Keyboard" : "Heart Rate Sensor")
               : "HID Keyboard");
    } else {
        // 100~200ms: 저전력 모드 (현재 사용 안 함, 초기화 시에만 경유)
        adv->setMinInterval(0xA0);   // 100ms
        adv->setMaxInterval(0x140);  // 200ms
        DBGV("[SERVER] 광고 → HID Keyboard (Normal, slow)\n");
    }

    adv->setAdvertisementData(advData);

    // Scan Response에 Name 포함 (Adv Data 용량 절약)
    NimBLEAdvertisementData scanResp;
    scanResp.setName(s_dev_name);
    adv->setScanResponseData(scanResp);
}

void server_start_advertising() {
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    if (adv->isAdvertising()) return;   // 이미 켜져있으면 무시
    adv->start();
    // 페어링 모드 토글 시 500ms마다 호출되므로 ll=4(VERBOSE) 이상에서만 출력
    DBGV("[SERVER] Advertising (name=%s)\n", s_dev_name);
}

void server_stop_advertising() {
    NimBLEDevice::getAdvertising()->stop();
}


// ═══════════════════════════════════════════════════════════
//  페어링 모드 진입
// ═══════════════════════════════════════════════════════════

// 학습키 짧게 누름 또는 CLI `pr` 명령에서 호출.
// - g_pairing_mode를 true로 세팅
// - Appearance 토글 상태 초기화 (HID부터 시작)
// - 광고를 완전히 껐다 다시 시작 (iPhone BT 캐시 우회)
// - fast adv 파라미터 적용
void server_set_pairing_mode(bool enable) {
    g_pairing_mode = enable;
    if (enable) {
        // scanner_rssi_learn_reset() 호출 불필요:
        //   페어링 완료 시 반드시 재부팅되고, scanner_init()에서 학습 버퍼 초기화됨

        // 교차 광고 토글 상태 초기화: HID부터 시작, 첫 토글까지 500ms 확보
        s_adv_appearance_is_hid  = true;
        s_last_appearance_toggle = millis();

        // iPhone BT 캐시 우회: 광고를 완전히 중지 후 재시작
        // (같은 광고가 연속되면 iPhone이 "기존 기기"로 캐시 재사용)
        NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
        adv->stop();
        delay(100);

        server_set_pairing_adv(true);     // fast adv (20~30ms)
        server_start_advertising();
        DBGE("[SERVER] Pairing mode ON → Fast adv (HID ⇄ HRS toggle @500ms)\n");
        DBGE("[SERVER] 💡 iPhone: 설정→Bluetooth\n");
        DBGE("[SERVER] 💡 Watch:  설정→Bluetooth→Health Devices\n");
    }
}


// ═══════════════════════════════════════════════════════════
//  loop 컨텍스트 작업 처리 (콜백에서 예약된 작업들)
// ═══════════════════════════════════════════════════════════

// [왜 loop에서 처리하는가]
//   BLE 콜백은 NimBLE 내부 Task 컨텍스트. 거기서 disconnect/재부팅을
//   직접 호출하면 Task가 자기 자신을 끊는 상황 → 스택 손상.
//   콜백에서는 플래그만 세우고, 여기서 순서대로 안전하게 처리.
void server_task() {
    // 1) 페어링 모드 Appearance 교차 광고
    //    [목적] iPhone은 HID Appearance로, Apple Watch는 HRS Appearance로
    //           각자 BT 설정에서 이 기기를 발견. 500ms마다 토글하여
    //           양쪽 OS의 스캔 윈도우 안에 모두 관찰되게 함.
    //    [가드] 아래 4가지가 모두 true일 때만 실행:
    //           - g_pairing_mode        : 페어링 모드 ON
    //           - !g_device_connected   : 연결 중이 아님 (IRK 교환 중 토글 금지)
    //           - !s_do_disconnect      : disconnect 예약 없음
    //           - !s_reboot_pending     : 재부팅 예약 없음
    //    [구현] adv stop → data 재구성 → start (500ms 주기)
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
                server_set_pairing_adv(true);     // 새 Appearance 반영
                server_start_advertising();
            }
        }
    }

    // 2) disconnect 요청 처리
    if (s_do_disconnect) {
        delay(DISCONNECT_DELAY_MS);   // 마지막 데이터 전송 여유
        server_disconnect();
        s_do_disconnect = false;
    }

    // 3) 재부팅 요청 처리 (disconnect 완료 후 실행되어야 안전)
    if (s_reboot_pending) {
        delay(300);   // 로그 플러시 + disconnect 처리 완료 대기
        utils_reboot(s_reboot_reason ? s_reboot_reason : "scheduled");
        // utils_reboot()은 리턴하지 않음 (ESP.restart)
    }
}


// ═══════════════════════════════════════════════════════════
//  강제 연결 해제
// ═══════════════════════════════════════════════════════════

// 현재 연결을 서버 측에서 끊기. 콜백의 예약 처리 또는 CLI에서 호출.
void server_disconnect() {
    if (s_server && s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        s_server->disconnect(s_conn_handle);
    }
}
