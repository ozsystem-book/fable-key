#pragma once
/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  utils.h — 유틸리티 함수 모음 (가장 낮은 레이어)
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [이 모듈의 역할]
 *    다른 어떤 프로젝트 모듈에도 의존하지 않는 "가장 낮은 레이어" 의
 *    공통 기능들을 모았습니다. 순환 의존을 피하기 위해 utils 는
 *    오직 config.h 와 Arduino/ESP-IDF 표준 헤더만 참조합니다.
 *
 *    제공 기능:
 *      - Watchdog Timer (WDT) 관리
 *      - 안전한 재시작 (로그 flush 보장)
 *      - CRC32 계산 (BLE 장치명, WiFi SSID 생성 공용)
 *      - eFuse MAC 기반 고유 장치명 생성
 *      - 시스템 진단 정보 출력 (부팅 배너)
 *      - 부팅 후 경과 시간 조회
 *
 *  [WiFi SSID 와의 공유]
 *    wifi_config 모듈도 기본 SSID 생성 시 이 파일의
 *    `utils_make_device_name()` 을 호출합니다. 이렇게 하면 BLE 이름과
 *    WiFi SSID 가 같은 8자리 식별자를 공유하여 사용자가 한눈에
 *    "같은 기기" 임을 인식할 수 있습니다.
 *
 *  [의존성]
 *    - Arduino.h : millis(), delay() 등 기본 API
 *    - config.h  : WDT_TIMEOUT_SEC, DEVICE_NAME_PREFIX, FW_VERSION 등
 *    - esp_task_wdt.h, esp_system.h, esp_efuse.h : ESP-IDF 시스템 API
 *    - 다른 프로젝트 모듈에 대한 의존성 없음 (단방향 의존)
 * ════════════════════════════════════════════════════════════════
 */
#include <Arduino.h>
#include "config.h"


// ── WDT (Watchdog Timer) ──────────────────────────────────
//
// [기본 개념]
//   WDT 는 독립 하드웨어 타이머로, 주기적으로 reset 신호를 받지 못하면
//   시스템을 강제 재부팅시킵니다. "코드가 살아있다" 를 증명하는 심전도.
//
// [사용 규약]
//   - utils_init() 를 setup() 초반에 호출 → WDT 활성화 + 부팅 시각 기록
//   - loop() 내에서 utils_wdt_reset() 를 WDT_TIMEOUT_SEC 이내마다 호출
//   - 호출을 놓치면 config.h 의 WDT_TIMEOUT_SEC (기본 30초) 후 재부팅
//
// [방어 대상]
//   코드 행(hang), 무한 루프, 데드락, BLE 스택 응답 멈춤,
//   인터럽트 폭주 등 "눈에 보이지 않는" 장애 상황.
void     utils_init();        // WDT 초기화 + 부팅 시각 기록 (setup()에서 1회)
void     utils_wdt_reset();   // WDT 에 "살아있음" 신호 (loop() 에서 주기적)


// ── 안전한 재시작 ─────────────────────────────────────────
//
// [ESP.restart() 직접 호출 금지]
//   재부팅 직전의 로그 메시지가 Serial 로 완전히 빠져나가기 전에
//   하드웨어가 reset 되면 원인 추적이 어려워집니다.
//   이 함수는 300 ms 의 delay 로 비동기 로그 큐 flush 를 보장합니다.
//
// [reason 인자]
//   어떤 경로로 재부팅이 발생했는지 로그에 남기는 용도.
//   예: "api factory all", "cli reboot", "long key press"
//
// 이 함수는 절대 리턴하지 않습니다 (재부팅 발생).
void     utils_reboot(const char* reason);


// ── CRC32 계산 ────────────────────────────────────────────
//
// [알고리즘]
//   표준 CRC-32/MPEG-2. 다항식 0x04C11DB7, 초기값 0xFFFFFFFF,
//   최종 XOR 0xFFFFFFFF. IEEE 802.3 Ethernet 의 FCS 와는 비트 순서가
//   다른 변종입니다.
//
// [용도]
//   MAC 주소 (6 bytes) 를 사용자에게 보여주기 좋은 8자리 hex 로 축약.
//   암호학적 용도 아님 — 단순 해시/식별자 생성.
//
//   이 프로젝트에서는 BLE 이름 ("FABLE-XXXXXXXX-KEY") 와 WiFi SSID
//   ("FABLE-XXXXXXXX") 모두 이 함수로 동일한 CRC32 를 생성합니다.
uint32_t utils_get_crc32(const uint8_t* data, size_t len);


// ── BLE 장치명 생성 ──────────────────────────────────────
//
// [결과 포맷]
//   "FABLE-XXXXXXXX-KEY"   (예: "FABLE-4189E2E0-KEY")
//
//     "FABLE-"    : 프로젝트 접두어
//     "XXXXXXXX"  : eFuse MAC (BT MAC) 의 CRC32 → 기기마다 고유
//     "-KEY"      : HID Keyboard 서비스임을 표시 (iPhone BT 메뉴 아이콘)
//
// [결정성 (Deterministic)]
//   같은 ESP32-S3 칩은 언제 부팅해도 반드시 같은 이름을 받습니다.
//   eFuse 는 공장 프로그램 후 변경 불가하기 때문입니다.
//
// [Phase 2 와의 연결]
//   wifi_config 가 기본 SSID 를 만들 때도 이 함수를 호출한 뒤 "-KEY"
//   접미사만 떼어내서 씁니다. 그 결과 BLE 와 WiFi 의 식별자가 같아집니다.
//
// [인자]
//   buf : 결과 문자열 수신용 버퍼 (최소 20 bytes 권장)
//   len : 버퍼 크기 (snprintf 에 그대로 전달)
void     utils_make_device_name(char* buf, size_t len);


// ── 진단 / 로깅 ───────────────────────────────────────────

// Chip ID, CPU 주파수, Flash 크기, Free Heap, IDF 버전, BT MAC 출력.
// 부팅 직후 setup() 에서 호출하면 현재 장치의 하드웨어 프로파일이 로그
// 첫 페이지에 남아 디버깅 시 유용합니다.
void     utils_print_sysinfo();

// 부팅 배너 — 유니코드 박스 문자로 프로젝트 이름/버전/장치명을 표시.
// 터미널이 UTF-8 을 지원해야 깨지지 않습니다. setup() 맨 앞에서 호출.
void     utils_print_banner();

// 부팅 후 경과 시간 (초).
// millis() 를 기준으로 하며, uint32_t 의 wrap-around (약 49일) 는
// config.h 의 AUTO_REBOOT_SEC (10일) 로 커버되어 문제가 되지 않습니다.
uint32_t utils_uptime_sec();
