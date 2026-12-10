/*
 * ============================================================
 *  FABLE Door Proximity
 *  log_sse.cpp — 웹 로그 뷰어용 링 버퍼 구현 (Phase 2 단계 D)
 *
 *  [링 버퍼 동작]
 *
 *   write_idx가 계속 증가 (wrap-around).
 *   읽을 때는 since_seq와 비교하여 새로운 것만 필터링.
 *
 *        ┌───────────────────────────┐
 *        │ slot 0  (seq=65)          │ ← 가장 오래된 (이미 덮어씀)
 *        │ slot 1  (seq=66)          │
 *        │ slot 2  (seq=67)          │
 *        │ ...                       │
 *        │ slot 63 (seq=128)         │ ← 가장 최근
 *        └───────────────────────────┘
 *        (write_idx가 0..63 순환, s_next_seq는 무한 증가)
 *
 *  [Seq 번호 설계]
 *    uint32_t — 49일 동안 10ms마다 로그 1개씩 생성해도 안 넘침.
 *    정상 운용 상황에서 overflow 걱정 없음.
 *    오버플로우 대비하려면 wrap-aware 비교가 필요하나 현실적으로 불필요.
 *
 *  [Thread Safety]
 *    portMUX를 사용해 critical section으로 보호.
 *    - push는 Core 1의 log_task에서 호출
 *    - fetch는 Core 1의 WebServer 핸들러에서 호출
 *    같은 Core여도 task preemption이 있으므로 동기화 필수.
 * ============================================================
 */
#include "log_sse.h"
#include "config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

// ═══════════════════════════════════════════════════════════
//  설정값
// ═══════════════════════════════════════════════════════════
// 64슬롯 × 160B = 10 KB. 기존 log_queue와 동일 크기.
// 더 늘리면 웹에서 긴 이력을 볼 수 있지만 heap 여유도 함께 줄어듦.
// 현재 설정은 수 분 분량의 로그를 버퍼링 가능.
#define SSE_MSG_MAX     160
#define SSE_RING_SIZE    64     // 2의 거듭제곱이면 모듈로 연산이 AND로 최적화됨


// ═══════════════════════════════════════════════════════════
//  내부 자료구조
// ═══════════════════════════════════════════════════════════
typedef struct {
    uint32_t seq;                 // 고유 순번 (0이면 슬롯 비어있음)
    uint32_t ts;                  // millis() 타임스탬프
    char     msg[SSE_MSG_MAX];    // 로그 본문 (널 종료)
} SseSlot;

// BSS 영역에 정적 할당 → heap 영향 0, 부팅 시 자동 0 초기화
static SseSlot  s_ring[SSE_RING_SIZE];
static uint32_t s_write_idx = 0;   // 다음 쓸 위치 (0..SIZE-1)
static uint32_t s_next_seq  = 1;   // 다음 부여할 seq (1부터 시작, 0은 "없음"의 의미)

// ESP32용 portMUX (spinlock) — 짧은 critical section에 이상적
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;


// ═══════════════════════════════════════════════════════════
//  초기화
// ═══════════════════════════════════════════════════════════
void log_sse_init() {
    // BSS라 이미 0. 여기서는 확실하게 한 번 더 초기화.
    portENTER_CRITICAL(&s_mux);
    for (uint32_t i = 0; i < SSE_RING_SIZE; i++) {
        s_ring[i].seq = 0;
        s_ring[i].ts  = 0;
        s_ring[i].msg[0] = '\0';
    }
    s_write_idx = 0;
    s_next_seq  = 1;
    portEXIT_CRITICAL(&s_mux);
}


// ═══════════════════════════════════════════════════════════
//  Producer — 링 버퍼에 로그 추가
// ═══════════════════════════════════════════════════════════
//
// [호출 컨텍스트]
//   log_queue.cpp의 log_task_fn에서 Serial.print 직후 호출됨.
//   Core 1의 task 컨텍스트.
//
// [줄바꿈 처리]
//   fable_log()가 조립한 문자열은 대부분 "\n" 포함. 웹 표시에는 불필요.
//   끝의 \r\n을 잘라내고 저장.
void log_sse_push(const char* msg) {
    if (!msg || !*msg) return;

    // 길이 계산 + trailing CR/LF 제거
    size_t len = strnlen(msg, SSE_MSG_MAX);
    while (len > 0 && (msg[len-1] == '\n' || msg[len-1] == '\r')) {
        len--;
    }
    if (len == 0) return;  // 빈 메시지 스킵

    portENTER_CRITICAL(&s_mux);

    SseSlot* slot = &s_ring[s_write_idx];
    slot->seq = s_next_seq++;
    slot->ts  = millis();

    // 복사 (버퍼 초과 방지)
    size_t copy_len = (len < SSE_MSG_MAX - 1) ? len : SSE_MSG_MAX - 1;
    memcpy(slot->msg, msg, copy_len);
    slot->msg[copy_len] = '\0';

    // 다음 쓰기 위치
    s_write_idx = (s_write_idx + 1) % SSE_RING_SIZE;

    portEXIT_CRITICAL(&s_mux);
}


// ═══════════════════════════════════════════════════════════
//  Consumer — since_seq보다 큰 로그를 JSON으로 조립
// ═══════════════════════════════════════════════════════════
//
// [동작 방식]
//   1. critical section에서 버퍼 스냅샷을 로컬 배열에 복사
//      (I/O 시간 동안 뮤텍스 잡고 있으면 push가 블로킹됨)
//   2. critical section 탈출 후 조용히 JSON 조립
//
// [JSON 이스케이프]
//   log 메시지에 ", \, 제어문자 가능성 있음.
//   JSON 문자열 규격에 따라 이스케이프 필요.
//
// [반환값]
//   이번에 보낸 로그 중 가장 큰 seq. 클라이언트가 다음 polling 때
//   since=이 값 으로 요청하여 이어받음.
//   반환할 로그가 없으면 since_seq를 그대로 반환.
uint32_t log_sse_fetch_json(uint32_t since_seq,
                             char* out, size_t out_max,
                             uint8_t max_count) {
    if (!out || out_max < 4) return since_seq;

    // ── Phase 1: 스냅샷 복사 (critical section) ─────────
    // 최신 max_count개만 취하기 위해 먼저 전체 스캔
    struct Picked {
        uint32_t seq;
        uint32_t ts;
        char     msg[SSE_MSG_MAX];
    };
    // 스택에 임시 배열 — max_count 최대 20 정도로 제한하면 OK
    if (max_count > 20) max_count = 20;
    Picked picks[20];
    uint8_t n_pick = 0;

    portENTER_CRITICAL(&s_mux);

    // 오래된 → 최신 순으로 순회하여 since_seq보다 큰 것 수집
    // 링 전체를 훑어도 64개라 부담 없음
    for (uint32_t i = 0; i < SSE_RING_SIZE && n_pick < max_count; i++) {
        uint32_t idx = (s_write_idx + i) % SSE_RING_SIZE;
        SseSlot* s = &s_ring[idx];
        if (s->seq == 0) continue;              // 빈 슬롯
        if (s->seq <= since_seq) continue;      // 이미 보낸 것

        picks[n_pick].seq = s->seq;
        picks[n_pick].ts  = s->ts;
        memcpy(picks[n_pick].msg, s->msg, SSE_MSG_MAX);
        n_pick++;
    }

    portEXIT_CRITICAL(&s_mux);

    // ── Phase 2: JSON 조립 (critical section 밖) ────────
    size_t pos = 0;
    uint32_t max_seq = since_seq;

    // 여는 bracket
    if (pos + 1 >= out_max) { out[pos] = '\0'; return max_seq; }
    out[pos++] = '[';

    for (uint8_t i = 0; i < n_pick; i++) {
        Picked* p = &picks[i];

        // 남은 공간 대략 체크 (보수적으로 한 슬롯당 300바이트 가정)
        if (pos + 300 >= out_max) {
            // 남은 것들 못 담음. 여기서 끊고 반환.
            // (클라이언트가 다음 요청에서 max_seq + 1 부터 이어받음)
            break;
        }

        if (i > 0) out[pos++] = ',';

        // 각 레코드 시작
        int written = snprintf(out + pos, out_max - pos,
            "{\"seq\":%u,\"ts\":%u,\"msg\":\"",
            (unsigned)p->seq, (unsigned)p->ts);
        if (written < 0 || (size_t)written >= out_max - pos) break;
        pos += written;

        // 메시지 이스케이프해서 복사
        for (size_t k = 0; k < SSE_MSG_MAX && p->msg[k]; k++) {
            if (pos + 8 >= out_max) break;  // escape + 닫기 여유
            char c = p->msg[k];
            if (c == '\\' || c == '"') {
                out[pos++] = '\\';
                out[pos++] = c;
            } else if (c == '\n') {
                out[pos++] = '\\';
                out[pos++] = 'n';
            } else if (c == '\r') {
                // 삭제 (이미 push에서 잘랐지만 안전장치)
            } else if (c == '\t') {
                out[pos++] = '\\';
                out[pos++] = 't';
            } else if ((unsigned char)c < 0x20) {
                // 기타 제어문자는 \uXXXX로
                int w = snprintf(out + pos, out_max - pos, "\\u%04x", c);
                if (w < 0 || (size_t)w >= out_max - pos) break;
                pos += w;
            } else {
                out[pos++] = c;  // UTF-8 바이트 그대로 통과
            }
        }

        // 레코드 닫기
        if (pos + 3 >= out_max) break;
        out[pos++] = '"';
        out[pos++] = '}';

        if (p->seq > max_seq) max_seq = p->seq;
    }

    // 닫는 bracket
    if (pos + 1 < out_max) out[pos++] = ']';
    out[pos] = '\0';

    return max_seq;
}


// ═══════════════════════════════════════════════════════════
//  상태 조회
// ═══════════════════════════════════════════════════════════
uint32_t log_sse_latest_seq() {
    return (s_next_seq > 1) ? (s_next_seq - 1) : 0;
}

uint32_t log_sse_oldest_seq() {
    uint32_t oldest = 0;
    portENTER_CRITICAL(&s_mux);
    for (uint32_t i = 0; i < SSE_RING_SIZE; i++) {
        uint32_t idx = (s_write_idx + i) % SSE_RING_SIZE;
        if (s_ring[idx].seq != 0) {
            oldest = s_ring[idx].seq;
            break;
        }
    }
    portEXIT_CRITICAL(&s_mux);
    return oldest;
}

uint32_t log_sse_count() {
    uint32_t n = 0;
    portENTER_CRITICAL(&s_mux);
    for (uint32_t i = 0; i < SSE_RING_SIZE; i++) {
        if (s_ring[i].seq != 0) n++;
    }
    portEXIT_CRITICAL(&s_mux);
    return n;
}
