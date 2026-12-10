/*
 * ════════════════════════════════════════════════════════════════
 *  FABLE Door Proximity
 *  do_led.cpp — RGB LED 저수준 드라이버 구현
 *
 *  Copyright (c) 2026 Woo Hyuk Joon (우혁준, 오즈시스템)
 *  License: CC BY-NC 4.0
 * ════════════════════════════════════════════════════════════════
 *
 *  [WS2812B 하드웨어 개요]
 *
 *    WS2812B 는 하나의 GPIO 데이터 핀으로 RGB 3채널 × 8비트 (총 24비트)
 *    를 직렬 전송받아 LED 색상을 직접 구동하는 "지능형 LED" 입니다.
 *      - 내부에 시프트 레지스터 + PWM 드라이버 내장
 *      - 여러 개를 데이지체인으로 연결해 각각 주소 지정 가능
 *        (이 프로젝트는 ESP32-S3 DevKitC 의 내장 1개만 사용)
 *      - Arduino-ESP32 코어의 neopixelWrite() 가 비트 타이밍
 *        (0.35 μs HIGH / 0.8 μs LOW 식 비트 인코딩) 을 내부에서 처리
 *
 *  [문자열 명령 인터페이스를 쓰는 이유]
 *
 *    함수 호출 시그니처로도 비슷한 일을 할 수 있지만, 문자열 명령 포맷을
 *    채택한 것은 다음 이유 때문:
 *      1. sys_state 의 이벤트 테이블이 선언적으로 읽히기 쉬움
 *         예: EVT_DOOR_OPEN → do_led_post("0,0,15,0,blink,200")
 *      2. CLI 에서 바로 테스트 가능 (파싱만 호환되면)
 *      3. 로그에 명령이 그대로 찍혀 디버깅 시 재현 용이
 *
 *  [점멸 구현 — polling 방식]
 *
 *    하드웨어 타이머/인터럽트를 쓰지 않고 loop() 가 매번 millis() 를
 *    확인하는 polling 방식.
 *      장점: 단순함, 인터럽트 안전성 고민 불필요
 *      단점: loop() 가 느려지면 점멸 지터 발생
 *    이 프로젝트의 loop 주기 < 10 ms 라서 250 ms 점멸까지도 문제없습니다.
 * ════════════════════════════════════════════════════════════════
 */
#include "do_led.h"


// ═══════════════════════════════════════════════════════════
//  모듈 내부 상태 — 현재 실행 중인 단일 명령
// ═══════════════════════════════════════════════════════════
//
// 한 번에 하나의 명령만 활성화됩니다. 새 명령이 들어오면 이전 명령은
// 즉시 덮어쓰기 됩니다 (별도의 큐 없음 — 상위 계층의 의도와 일치).
static struct {
    uint8_t  r, g, b;           // 현재 색상 (ON 상태일 때 쓸 값)
    uint32_t duration_ms;       // 전체 지속 시간 (0 = 무한)
    uint32_t period_ms;         // 점멸 한 사이클 길이 (0 = 상시 ON)
    uint32_t start_ms;          // 명령 시작 시각 (duration 만료 계산용)
    uint32_t last_toggle_ms;    // 마지막 점멸 토글 시각 (다음 토글 타이밍 계산용)
    bool     active;            // 이 명령이 현재 유효한가
    bool     blink;             // 점멸 모드인가
    bool     led_on;            // 현재 물리적 LED 상태 (점멸 중 현 위상 추적)
} s_cmd;


// ═══════════════════════════════════════════════════════════
//  하드웨어 출력
// ═══════════════════════════════════════════════════════════
//
// neopixelWrite() 를 감싼 얇은 래퍼.
// 나중에 다른 LED 라이브러리 (FastLED 등) 로 교체하려면 이 함수만
// 바꾸면 되도록 추상화.
static void ws_write(uint8_t r, uint8_t g, uint8_t b) {
    neopixelWrite(RGB_LED_PIN, r, g, b);
}


// ═══════════════════════════════════════════════════════════
//  초기화
// ═══════════════════════════════════════════════════════════
void do_led_init() {
    memset(&s_cmd, 0, sizeof(s_cmd));  // 모든 필드 0 으로 (active=false)
    ws_write(0, 0, 0);                 // 부팅 직후 반드시 OFF → 잔상 방지
    DBG("[DO_LED] init OK. pin=%d\n", RGB_LED_PIN);
}


// ═══════════════════════════════════════════════════════════
//  명령 수신 및 파싱
// ═══════════════════════════════════════════════════════════

// 문자열 파싱 → 내부 상태 갱신 → 즉시 첫 반영.
//
// [strtok() 주의점]
//   strtok() 은 입력 문자열을 제자리에서 수정합니다 (널 문자 삽입).
//   원본 cmd 를 훼손하지 않도록 로컬 버퍼에 복사 후 사용.
//   thread-unsafe 이지만 이 함수는 메인 루프에서만 호출되므로 안전.
//
// [파싱 실패 정책]
//   어느 단계에서든 토큰이 없으면 즉시 return. 부분 적용 (예: R 만 적용
//   하고 G, B 는 이전 값 유지) 같은 애매한 상태를 피합니다.
void do_led_post(const char* cmd) {
    if (!cmd) return;

    // 원본 보호용 복사.
    char buf[64];
    strncpy(buf, cmd, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';   // 명시적 널 종결 (strncpy 의 함정 방지)

    // ── 파싱: R, G, B, duration, mode, [period] ──────────
    char* tok = strtok(buf, ",");
    if (!tok) return;
    uint8_t r = (uint8_t)atoi(tok);

    tok = strtok(NULL, ",");
    if (!tok) return;
    uint8_t g = (uint8_t)atoi(tok);

    tok = strtok(NULL, ",");
    if (!tok) return;
    uint8_t b = (uint8_t)atoi(tok);

    tok = strtok(NULL, ",");
    if (!tok) return;
    uint32_t duration_ms = (uint32_t)atol(tok);

    tok = strtok(NULL, ",");
    if (!tok) return;
    bool blink = (strncmp(tok, "blink", 5) == 0);

    uint32_t period_ms = 0;
    if (blink) {
        tok = strtok(NULL, ",");
        if (tok) period_ms = (uint32_t)atol(tok);
        if (period_ms == 0) period_ms = 500;   // 기본 500 ms
    }

    // ── 상태 일괄 업데이트 ──────────────────────────────
    s_cmd.r              = r;
    s_cmd.g              = g;
    s_cmd.b              = b;
    s_cmd.duration_ms    = duration_ms;
    s_cmd.period_ms      = period_ms;
    s_cmd.start_ms       = millis();
    s_cmd.last_toggle_ms = millis();
    s_cmd.active         = true;
    s_cmd.blink          = blink;
    s_cmd.led_on         = true;

    // 즉시 첫 반영 — loop() 다음 순회까지 대기하지 않고 사용자가 즉각
    // 변화를 감지할 수 있도록.
    ws_write(r, g, b);

    DBG("[DO_LED] post: R=%d G=%d B=%d dur=%lums %s period=%lums\n",
        r, g, b, duration_ms, blink ? "blink" : "on", period_ms);
}


// ═══════════════════════════════════════════════════════════
//  메인 루프에서 주기적 호출
// ═══════════════════════════════════════════════════════════
//
// 두 가지 일을 합니다:
//   1) duration_ms 만료 시 LED OFF 후 active 해제
//   2) 점멸 모드에서 period_ms 가 지나면 ON/OFF 토글
// 모든 결정은 millis() 비교만으로 이루어지며 non-blocking.
void do_led_loop() {
    if (!s_cmd.active) return;   // 진행 중인 명령 없음 — early return

    uint32_t now = millis();

    // ── 지속 시간 만료 체크 ───────────────────────────
    // duration_ms == 0 이면 무한 (영원히 active 유지).
    if (s_cmd.duration_ms > 0 &&
        (now - s_cmd.start_ms) >= s_cmd.duration_ms) {
        s_cmd.active = false;
        ws_write(0, 0, 0);   // 자연 종료 → OFF
        return;
    }

    // ── 점멸 처리 ─────────────────────────────────────
    if (s_cmd.blink && s_cmd.period_ms > 0) {
        if ((now - s_cmd.last_toggle_ms) >= s_cmd.period_ms) {
            s_cmd.last_toggle_ms = now;
            s_cmd.led_on = !s_cmd.led_on;

            if (s_cmd.led_on) ws_write(s_cmd.r, s_cmd.g, s_cmd.b);
            else              ws_write(0, 0, 0);
        }
    }
}


// ═══════════════════════════════════════════════════════════
//  즉시 OFF (현재 명령 취소)
// ═══════════════════════════════════════════════════════════
//
// 상위 계층에서 상태를 전환할 때 이전 명령의 잔여 점멸을 끊기 위해
// 호출. 이 호출 후 새 do_led_post() 가 오기 전까지 LED 는 OFF 유지.
void do_led_off() {
    s_cmd.active = false;
    ws_write(0, 0, 0);
}
