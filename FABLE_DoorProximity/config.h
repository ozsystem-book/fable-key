#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  config.h — 프로젝트 전역 설정값 집합
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  Blog : https://blog.naver.com/ozsys/223024987084
 *  License: CC BY-NC 4.0 (부록 G 참조)
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 파일의 역할]
 *    이 프로젝트에서 "변경될 가능성이 있는 모든 값"을 한 곳에 모았습니다.
 *    보드 종류, 핀 번호, 타이밍, 임계값, NVS 키, 디버그 옵션 등.
 *    매직 넘버가 소스 코드 곳곳에 흩어지면 유지보수 부담이 커지므로
 *    config.h 하나만 훑으면 프로젝트의 "튜닝 가능한 모든 것"을 파악할 수
 *    있도록 했습니다.
 *
 *  [설계 원칙]
 *    1. 컴파일 타임에 확정되는 값은 #define 으로 상수화
 *    2. 런타임에 변경되는 값(로그 레벨, door 재동작 타임아웃 등)은
 *       extern 선언 + NVS 저장
 *    3. 보드별 차이는 #if defined() 로 컴파일 시 분기
 *    4. 주석은 "값" 이 아니라 "왜 이 값인가" 를 설명
 *
 *  [수정 시 주의사항]
 *    - 이 파일을 수정하면 거의 모든 .cpp 가 재컴파일됩니다
 *    - GPIO 핀 변경 시 실제 하드웨어 배선도 동시에 확인하세요
 *    - NVS 키 이름은 한 번 배포된 뒤에는 절대 바꾸지 마세요
 *      (기존 사용자의 등록 정보가 증발합니다)
 *
 *  [Phase 1 vs Phase 2 구분]
 *    이 파일은 Phase 1 (BLE 코어) 의 상수만 담습니다.
 *    WiFi Captive Portal (Phase 2) 관련 상수는 wifi_config.h 에 별도로
 *    두어 모듈 경계를 명확히 했습니다.
 * ════════════════════════════════════════════════════════════════
 */


// ═══════════════════════════════════════════════════════════
//  펌웨어 식별 정보
// ═══════════════════════════════════════════════════════════
// 부팅 배너, CLI `ver` 명령, 웹 UI 푸터 등 모든 곳에서 참조됩니다.
// 자신의 파생 프로젝트에서 버전을 올릴 때는 이 두 줄만 수정하세요.
#define FW_VERSION          "1.0.0"
#define FW_DATE             __DATE__    // 컴파일 시점의 날짜 (자동)

// [BLE 장치명 규칙]
//   최종 형식 : "FABLE-XXXXXXXX-KEY"  (예: "FABLE-4189E2E0-KEY")
//     - "FABLE-"   : 프로젝트 식별 접두어
//     - "XXXXXXXX" : BT MAC 주소의 CRC32 (8자리 hex, 기기마다 고유)
//     - "-KEY"     : HID Keyboard 서비스임을 명시 (iPhone BT 메뉴에서
//                    키보드 아이콘으로 표시되어 사용자가 의미를 인지하기 쉬움)
//
//   WiFi SSID 는 이 이름에서 "-KEY" 만 제거한 "FABLE-XXXXXXXX" 를 사용합니다.
//   즉 BLE 이름과 WiFi SSID 의 8자리 식별자가 동일 → 한눈에 같은 기기임을 인식.
#define DEVICE_NAME_PREFIX  "FABLE"


// ═══════════════════════════════════════════════════════════
//  보드 선택 (하나만 활성화)
// ═══════════════════════════════════════════════════════════
// 각 보드는 내장 RGB LED 가 연결된 GPIO 번호가 다르므로 분기 필요.
// 새 보드를 쓸 때는 BOARD_ESP32_S3_CUSTOM 를 활성화하고 아래 RGB_LED_PIN
// 을 실제 핀 번호로 직접 지정합니다.
#define BOARD_ESP32_S3_DEVKITC      // ESP32-S3 DevKitC-1  (내장 RGB: GPIO 48)
//#define BOARD_ESP32_S3_AITHINKER  // AI-Thinker ESP32-S3 (내장 RGB: GPIO 38)
//#define BOARD_ESP32_S3_CUSTOM     // 커스텀 보드 (아래 GPIO 직접 지정)


// ═══════════════════════════════════════════════════════════
//  GPIO 핀 할당
// ═══════════════════════════════════════════════════════════
// [보드별 내장 RGB LED 핀 자동 선택]
#if defined(BOARD_ESP32_S3_DEVKITC)
  #define RGB_LED_PIN       48      // DevKitC-1 의 내장 WS2812
#elif defined(BOARD_ESP32_S3_AITHINKER)
  #define RGB_LED_PIN       38      // AI-Thinker 의 내장 RGB
#elif defined(BOARD_ESP32_S3_CUSTOM)
  #define RGB_LED_PIN       48      // ← 보드에 맞게 직접 수정
#endif

// [외부 배선이 필요한 공통 GPIO]
//
// 학습 키 입력. INPUT_PULLUP 으로 설정되며 Active LOW.
//   짧게 누름 (< 2초)  : 페어링 모드 진입
//   길게 누름 (≥ 10초) : Factory Reset (BLE + WiFi 모두 초기화)
//   ESP32-S3 의 BOOT 버튼(GPIO0) 을 그대로 재활용하는 설계.
#define PAIRING_PIN         11//0

// 도어락 제어 출력.
//   AQY212EH 솔리드스테이트 릴레이의 애노드측을 연결.
//   HIGH 출력 시 LED → 포토트랜지스터 → 릴레이 ON.
//   LED 구동 전류 제한용 150Ω 저항이 애노드와 GPIO 사이에 필수.
//   (VF=1.25V, IF=13.7mA 에서 동작)
#define DOOR_SW_PIN         8//42

// 근접 감지 상태 출력 (외부 표시 장치용 옵션).
//   등록된 iPhone 이 Near 로 판정되는 동안 HIGH.
//   별도 LED 나 버저를 직접 연결해 "누가 왔는지" 알리는 용도.
//   사용하지 않으면 배선을 안 해도 됨 (핀 소모만 발생).
#define PRESENCE_DET_PIN    12//41


// ═══════════════════════════════════════════════════════════
//  WS2812B RGB LED 설정
// ═══════════════════════════════════════════════════════════
// [밝기 주의]
//   WS2812B 는 1개만 있어도 매우 밝습니다. 케이스 매립 시 반사광이
//   불쾌할 수 있으므로 실사용은 10~30 권장. 255 는 초기 점등 확인용.
#define RGB_BRIGHTNESS      15      // 0~255 범위, 기본 15 (= 약 6%)

// [상태별 색상 매크로]
//   R, G, B 순서의 3-tuple 로, led_ctrl::led_set() 에 그대로 펼쳐서 전달됨.
//   예: led_set(COLOR_GREEN) → led_set(0, RGB_BRIGHTNESS, 0)
#define COLOR_OFF           0,              0,              0
#define COLOR_GREEN         0,              RGB_BRIGHTNESS, 0
#define COLOR_BLUE          0,              0,              RGB_BRIGHTNESS
#define COLOR_RED           RGB_BRIGHTNESS, 0,              0
#define COLOR_WHITE         RGB_BRIGHTNESS, RGB_BRIGHTNESS, RGB_BRIGHTNESS


// ═══════════════════════════════════════════════════════════
//  BLE 설정
// ═══════════════════════════════════════════════════════════
// [등록 기기 수 제한]
//   NVS 슬롯당 약 80 bytes → 30개 × 80 = 2.4 KB.
//   현실적 사용 시나리오: 가족 6명 × 개인 기기 5대(iPhone, Watch, iPad,
//   MacBook, AirPods 등) = 30대 정도면 충분.
//   더 늘리려면 NVS 파티션 크기 (기본 24 KB) 와 배터리 테스트 필요.
#define MAX_DEVICE_NUM      30

// [기기 레이블 최대 길이]
//   NVS 에 저장되는 사용자 지정 이름. UTF-8 기준 바이트 길이.
//   한글 1자 = 3 bytes 이므로, 32 bytes = 한글 약 10자 + 영문 혼용.
//   예: "홍길동의 iPhone" (21 bytes), "Aaron's Apple Watch" (19 bytes)
#define LABEL_MAX           32

// [페어링 모드 타임아웃]
//   학습키를 짧게 누른 시점부터, iPhone BT 메뉴에서 FABLE-... 를 탭할
//   때까지의 여유 시간.
//   너무 짧으면 조작 스트레스, 너무 길면 우연한 페어링 노출.
//   60초가 UX 와 보안의 실용적 균형점.
#define PAIRING_TIMEOUT_SEC 60

// [Bonding PIN]
//   우리 프로젝트는 Just Works 페어링을 쓰므로 사용자에게 PIN 이 노출되지
//   않습니다. 이 숫자는 NimBLE 내부에서 요구하는 형식적 고정값.
#define BLE_PASSKEY         123456

// [BLE Scan 타이밍]
//   SCAN_INTERVAL : 스캔 주기 (ms)
//   SCAN_WINDOW   : 주기 내 실제 수신하는 시간 (ms, ≤ INTERVAL)
//   듀티 사이클   : WINDOW / INTERVAL
//
// [왜 30% 듀티인가 — WiFi Coex 를 위한 양보]
//   이 프로젝트는 WiFi AP 를 상시 운영합니다. BLE 가 2.4 GHz 대역을
//   거의 100% 점유 (예: WINDOW=99 ms / INTERVAL=100 ms) 하면 iPhone
//   의 WPA2 4-way handshake (수십~수백 ms 소요) 가 타임아웃되어
//   "연결 실패" 로 끝납니다. Captive Portal 도 뜰 수 없죠.
//
//   해법 : 듀티를 30% 로 낮춰 WiFi 에게 70% 의 송수신 창을 양보.
//   영향 : iPhone BLE 광고 간격이 20~1285 ms 범위이므로 30% 듀티
//         로도 실질적 감지 지연은 거의 없습니다 (평균 3~4 광고 중
//         1회는 반드시 포착).
#define SCAN_TIME_SEC       1       // 스캔 결과를 주기적으로 정리하는 주기 (초)
#define SCAN_INTERVAL       100     // 스캔 인터벌 (ms)
#define SCAN_WINDOW         30      // 스캔 윈도우 (ms) — 30% 듀티

// [연결 해제 후 대기]
//   NimBLE 가 disconnect 패킷을 송신하고 내부 상태를 정리할 여유.
//   너무 짧으면 iPhone 측에 "연결 끊김 오류" 알림이 남을 수 있음.
#define DISCONNECT_DELAY_MS 1000


// ═══════════════════════════════════════════════════════════
//  도어 제어
// ═══════════════════════════════════════════════════════════
// [릴레이 ON 지속 시간]
//   대부분의 일반 디지털 도어락이 "열림 신호" 를 인식하려면 최소 0.5~1초.
//   너무 짧으면 반응을 못 하고, 너무 길면 릴레이 수명과 전력 낭비.
//   1000 ms 가 실측 기준 안전한 값.
#define DOOR_PULSE_MS       1000

// [재동작 억제 시간 (쿨다운)]
//   한 번 도어가 열린 후 다시 열리지 않는 최소 간격 (초).
//   iPhone 이 계속 근접해 있을 때 문이 반복 열리는 것을 방지.
//   5초 ≈ "문을 열고 들어가 닫을 때까지" 의 현실적 하한.
//   ※ NVS 에 저장되며 CLI `timeout <sec>` 또는 웹 UI 에서 1~60초로 변경 가능.
#define DOOR_RETRY_TIMEOUT  5


// ═══════════════════════════════════════════════════════════
//  RSSI 근접 판정
// ═══════════════════════════════════════════════════════════
// [Near / Far 히스테리시스]
//   단일 임계값만 쓰면 RSSI 미세 변동으로 상태가 진동(chattering) 합니다.
//   진입과 이탈에 10 dB 차이를 두어 안정화:
//     Near 진입 : RSSI ≥ 임계값
//     Far 전환  : RSSI ≤ 임계값 - HYSTERESIS_DB
//   값을 키우면 안정적이지만 반응성이 떨어집니다. 10 dB 가 실용적 균형.
#define HYSTERESIS_DB       10

// [약신호 카운트 한계]
//   단일 패킷이 일시적으로 약할 수 있으므로, 연속 N 회 이상 약신호가
//   관찰돼야 실제로 Far 로 판정. "한 번의 잡음" 에 속지 않기 위함.
#define WEAK_SIGNAL_CNT_MAX 5

// [스캔 미감지 타임아웃]
//   Near 상태에서 N 초 동안 광고 자체가 전혀 안 들어오면 강제로 Far 전환.
//   iPhone 의 BT 꺼짐 / 배터리 방전 / 급격한 이탈 을 즉시 감지하는 안전망.
//   2초 = iPhone 광고 주기 상한(약 1초) 의 2배 → 1회 누락은 허용.
#define MISS_TIMEOUT_SEC    5

// [장시간 근접 재오픈 주기]
//   iPhone 이 오랫동안 근처에 머무는 경우에도 30초마다 "새로 왔음" 으로
//   간주하여 도어를 재개방. 택배/방문객 대응 시나리오.
//   즉, 같은 사람이 30초 이상 앞에 서있으면 문이 다시 열리는 동작.
#define LOSS_TIMEOUT_SEC    30

// ── RSSI 자동 학습 알고리즘 (Passive Scan 기반 평균) ───────
// [왜 자동 학습인가]
//   사용자마다 설치 환경 (두께, 재질, 설치 높이) 이 달라 RSSI 절댓값이
//   수십 dB 차이 날 수 있습니다. 단일 고정 임계값은 누구에게도 맞지 않음.
//   그래서 "처음 등록 시점의 광고 RSSI" 를 자동으로 측정해 개인별 임계값
//   으로 쓰는 방식.
//
// [동작 흐름]
//   1. 페어링/재학습 시점에는 임계값을 0 으로 마킹만 합니다
//      (실제 측정은 다음 재부팅 이후).
//   2. 재부팅 후 해당 슬롯의 RSSI 를 RSSI_LEARN_COUNT 회 수집.
//   3. 최대값/최소값 1개씩을 제거하고 남은 3개의 평균을 임계값으로 저장.
// [왜 재부팅 후에 하는가]
//   페어링 직전/직후의 RSSI 는 핸드셰이크 RF 활동으로 변동이 큼.
//   평상시의 광고 RSSI 가 실제 사용 거리에서의 신호 강도를 정확히 반영.
// [왜 최대/최소를 제거하는가]
//   잠깐의 반사파(multipath) 나 간섭 피크를 아웃라이어로 제거.
//   표본 5개에서 극단값 1개씩 제거하면 "핵심 3개의 평균" 이 안정적.
#define RSSI_LEARN_COUNT    5

// [유효 RSSI 범위]
//   이 범위 밖의 값은 학습 버퍼에 포함하지 않음 (노이즈 필터링).
//     RSSI_MAX_VALID = -20 : 현관 설치에서 -20 dBm 이상은 비현실적 (너무 가까움)
//     RSSI_MIN_VALID = -98 : -98 dBm 이하는 센서 바닥 노이즈 수준
#define RSSI_MAX_VALID      (-20)
#define RSSI_MIN_VALID      (-98)
 

// ═══════════════════════════════════════════════════════════
//  시스템 신뢰성
// ═══════════════════════════════════════════════════════════
// [Watchdog Timer (WDT)]
//   메인 루프가 30초간 feed 되지 않으면 자동 재부팅.
//   방어 대상: 코드 행 버그, 데드락, 인터럽트 폭주, BLE 스택 hang.
//   임베디드 안정성의 최후의 보루.
#define WDT_TIMEOUT_SEC     30

// [주기적 자동 재부팅]
//   10일 (864000초) 마다 자가 재부팅.
//   이유: 장기 구동 시 누적되는 미세한 heap 단편화와 memory fragmentation
//        을 "깨끗한 초기 상태" 로 주기적으로 복원.
//   임베디드 업계의 격언: "가끔 재부팅하는 게 가장 확실한 안정성 보장".
//   사용자는 재부팅 (약 3초) 을 거의 인지 못 함.
#define AUTO_REBOOT_SEC     864000

// [Factory Reset 판정 시간]
//   학습키를 10초 이상 누른 채로 유지하면 Factory Reset 발동.
//   BLE 기기 목록 + NimBLE 본딩 + WiFi 설정 까지 모두 공장 출하 상태로.
//   모든 복구 수단을 잃었을 때의 "최후 탈출구".
#define LONGKEY_SEC         10

// [NVS 유효성 매직 넘버]
//   NVS 의 첫 바이트로 "우리 프로젝트가 초기화한 영역이 맞는가" 를 식별.
//   0xFAB1E002 = "FABLE v2 data" 의 임의 매핑.
//   ※ 이 값을 바꾸면 기존 사용자의 모든 등록 정보가 증발합니다.
#define EEPROM_MAGIC        0xFAB1E002


// ═══════════════════════════════════════════════════════════
//  NVS (Non-Volatile Storage) 키 정의 — Phase 1 (BLE 코어)
// ═══════════════════════════════════════════════════════════
// ESP32 의 플래시 기반 키-값 저장소. 전원이 꺼져도 데이터 유지.
//
// [네임스페이스 분리 설계]
//   이 파일의 키들은 "fable_dp" 네임스페이스에 저장됩니다 (BLE 기기 등록,
//   도어 설정 등 Phase 1 항목들).
//   WiFi AP 설정은 별도로 "fable_wifi" 네임스페이스 (wifi_config.h 참조).
//   이렇게 분리한 덕에 2단계 Factory Reset 이 가능:
//     - BLE 만 초기화 : fable_dp 만 삭제 → WiFi 보존
//     - 완전 초기화   : fable_dp + fable_wifi 모두 삭제
//
// [키 이름 불변 원칙]
//   한 번 배포된 뒤에는 키 이름을 절대 바꾸지 마세요. 기존 사용자의
//   등록 정보가 보이지 않게 됩니다 (데이터 유실 아님, "새 키로는 빈 값"
//   반환되는 것).
#define NVS_NAMESPACE       "fable_dp"       // BLE 코어 네임스페이스
#define NVS_KEY_MAGIC       "magic"          // 유효성 매직 바이트 (초기화 완료 표시)
#define NVS_KEY_RPOS        "rpos"           // 다음 등록 슬롯 위치 (ring buffer 포인터)
#define NVS_KEY_DEV_PREFIX  "dev"            // 기기 슬롯 키 접두사
                                             //   실제 키 예: dev00, dev01, ..., dev29
#define NVS_KEY_TIMEOUT     "door_tmout"     // 재동작 억제 시간 (런타임 변경 가능)


// ═══════════════════════════════════════════════════════════
//  디버그 / 로그 설정
// ═══════════════════════════════════════════════════════════
#define DEBUG_SERIAL        Serial          // 로그 출력 대상 (USB Serial)
#define DEBUG_BAUD          115200          // 보레이트 (115200 이 업계 표준)
#define ENABLE_DEBUG        1               // 0으로 바꾸면 모든 DBG() 매크로가
                                            // 빈 문장으로 치환됨 (릴리스 빌드용)

// [로그 레벨 체계]
//   런타임에 CLI `loglevel N` (약어 `ll N`) 으로 변경 가능.
//   값이 클수록 더 많은 로그가 보입니다 (누적적, cumulative).
//
//     LL=0 (NONE)    : 로그 전혀 없음 (현장 배포용 극단 설정)
//     LL=1 (ERROR)   : 에러만 (Production, 문제 추적용)
//     LL=2 (INFO)    : 에러 + 주요 이벤트 (기본값, 일반 운영)
//     LL=3 (DEBUG)   : + 디버그 메시지 (개발 중)
//     LL=4 (VERBOSE) : + 상세 (모든 스캔 결과 등)
//     LL=5 (ALL)     : + 전체 (non-RPA 기기까지 전부 출력)
#define LOG_LEVEL_NONE      0
#define LOG_LEVEL_ERROR     1
#define LOG_LEVEL_INFO      2
#define LOG_LEVEL_DEBUG     3
#define LOG_LEVEL_VERBOSE   4
#define LOG_LEVEL_ALL       5
#define LOG_LEVEL_DEFAULT   LOG_LEVEL_INFO   // 부팅 시 기본 레벨 (ll=2)

// [전역 로그 레벨 변수]
//   serial_cli.cpp 에서 정의되며, CLI 명령으로 변경됩니다.
//
//   ※ "g_fable_" 접두어를 붙인 이유:
//      Arduino-ESP32 Core 3.3.x 의 내부 NVS 라이브러리 (misc_nvs.o) 에
//      이미 'g_log_level' 이라는 전역 변수가 정의되어 있어, 단순히
//      'g_log_level' 이름으로 선언하면 WiFi 를 include 하는 순간
//      "multiple definition" 링커 오류가 발생합니다.
//      접두어로 이름 공간을 분리해 충돌을 회피했습니다.
extern uint8_t g_fable_log_level;

// [비동기 로그 함수]
//   FreeRTOS Queue 기반으로 큐잉되므로 BLE 콜백/ISR 어디서 호출해도
//   안전합니다. 만약 직접 Serial.print() 를 호출하면 BLE 스택이
//   블로킹되어 스캔 패킷을 놓칩니다.
//
//     fable_log     : 일반 컨텍스트 (loop, 일반 함수)
//     fable_log_isr : ISR 컨텍스트 (IRAM_ATTR Ticker 콜백 등)
//
//   ※ "fable_" 접두어: ESP32 코어 내장 log_printf() 와 이름 충돌 방지.
extern void fable_log(const char* fmt, ...);
extern void fable_log_isr(const char* fmt, ...);

// [디버그 매크로]
//   로그 레벨 체크를 매크로 안에 내장하여 호출부 코드를 짧게 유지.
//   레벨 미달 시 매크로 본체가 실행되지 않으므로 성능 부담 최소.
//
//   컨벤션:
//     DBG   : LOG_LEVEL_DEBUG   이상 (디버그 메시지)
//     DBGV  : LOG_LEVEL_VERBOSE 이상 (상세)
//     DBGI  : LOG_LEVEL_INFO    이상 (주요 이벤트)
//     DBGE  : LOG_LEVEL_ERROR   이상 (에러)
//     DBGLN : DBG + 자동 줄바꿈
//     DBGA  : LOG_LEVEL_ALL (모든 것, non-RPA 포함)
//     DBG_ISR / DBGE_ISR : ISR 컨텍스트용 (IRAM 에 배치된 짧은 경로)
#if ENABLE_DEBUG
  // 일반 컨텍스트용
  #define DBG(...)      do { if(g_fable_log_level >= LOG_LEVEL_DEBUG)   fable_log(__VA_ARGS__); } while(0)
  #define DBGV(...)     do { if(g_fable_log_level >= LOG_LEVEL_VERBOSE) fable_log(__VA_ARGS__); } while(0)
  #define DBGI(...)     do { if(g_fable_log_level >= LOG_LEVEL_INFO)    fable_log(__VA_ARGS__); } while(0)
  #define DBGE(...)     do { if(g_fable_log_level >= LOG_LEVEL_ERROR)   fable_log(__VA_ARGS__); } while(0)
  #define DBGLN(s)      do { if(g_fable_log_level >= LOG_LEVEL_DEBUG)   fable_log("%s\n", (const char*)(s)); } while(0)
  #define DBGA(...)     do { if(g_fable_log_level >= LOG_LEVEL_ALL)     fable_log(__VA_ARGS__); } while(0)

  // ISR 컨텍스트 전용 (IRAM 배치, 짧고 빠름)
  #define DBG_ISR(...)  do { if(g_fable_log_level >= LOG_LEVEL_DEBUG)   fable_log_isr(__VA_ARGS__); } while(0)
  #define DBGE_ISR(...) do { if(g_fable_log_level >= LOG_LEVEL_ERROR)   fable_log_isr(__VA_ARGS__); } while(0)
#else
  // ENABLE_DEBUG=0 이면 전부 빈 문장으로 → 컴파일러가 완전 제거 (릴리스 최적화)
  #define DBG(...)
  #define DBGV(...)
  #define DBGI(...)
  #define DBGE(...)
  #define DBGLN(s)
  #define DBGA(...)
  #define DBG_ISR(...)
  #define DBGE_ISR(...)
#endif
