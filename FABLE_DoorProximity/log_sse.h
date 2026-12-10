#pragma once
/*
 * ============================================================
 *  FABLE Door Proximity
 *  log_sse.h — 웹 로그 뷰어용 링 버퍼 (Phase 2 단계 D)
 *
 *  [이 모듈의 역할]
 *    기존 log_queue 시스템은 로그를 Serial에만 출력함.
 *    웹 브라우저에서도 실시간 로그를 보려면 로그의 "복사본"이
 *    일정 시간 메모리에 남아있어야 함.
 *
 *    → 링 버퍼를 둬서 최근 N개 로그를 보관.
 *    → 클라이언트가 long-polling으로 가져감.
 *
 *  [Long-polling 방식]
 *    - 클라이언트: 300ms마다 GET /api/logs/tail?since=<seq>
 *    - 서버: seq 이후의 로그만 반환 (없으면 빈 배열)
 *    - 각 로그에 고유 seq 번호 부여 → 클라이언트가 cursor로 사용
 *
 *  [왜 true SSE가 아닌가]
 *    Arduino WebServer는 동기식 요청-응답 모델이라 연결 유지형 SSE와
 *    궁합이 나쁨. Long-polling이 실제 UX 차이 없이 훨씬 안정적.
 *    (자세한 설계 근거는 기획서 §5.4 참조)
 *
 *  [메모리]
 *    64슬롯 × 160바이트 = 10,240 bytes (10 KB) BSS 고정 할당
 *    heap 할당 없음 → 메모리 예측 가능
 *
 *  [Thread 안전성]
 *    producer: log_task (Core 1에서 실행)
 *    consumer: wifi_portal의 HTTP 핸들러 (loop, Core 1에서 실행)
 *    같은 Core에서 돌아도 task 선점은 일어나므로 portMUX/critical section 필요.
 * ============================================================
 */
#include <Arduino.h>

// ═══════════════════════════════════════════════════════════
//  공개 API
// ═══════════════════════════════════════════════════════════

// 초기화 (log_init() 직후 호출 권장)
// 실제 구현은 뮤텍스 초기화 정도. 버퍼는 static BSS라 자동 0 초기화.
void log_sse_init();

// [Producer] 링 버퍼에 로그 한 줄 추가.
// log_queue의 log_task_fn에서 Serial.print 직후 이 함수 호출.
// 버퍼가 가득 차면 가장 오래된 로그를 덮어씀 (ring 동작).
void log_sse_push(const char* msg);

// [Consumer] since_seq보다 큰 seq를 가진 로그들을
// JSON 배열 문자열로 조립하여 out에 씀.
// 반환값: 반환한 로그 중 가장 큰 seq (다음 요청의 since로 사용)
//
// out_max가 작으면 중간에 잘릴 수 있음 → max 로그 개수로 제한 필요.
// 단, 이 함수는 최대 max_count개만 반환하므로 호출자가 조절.
//
// 출력 JSON 예:
//   [
//     {"seq":15,"ts":12345,"msg":"[MAIN] Setup complete"},
//     {"seq":16,"ts":12346,"msg":"[PORTAL] HTTP started"}
//   ]
uint32_t log_sse_fetch_json(uint32_t since_seq,
                             char* out, size_t out_max,
                             uint8_t max_count);

// 현재 버퍼 상태 조회 (디버깅/상태 표시용)
uint32_t log_sse_latest_seq();   // 가장 최근 추가된 로그의 seq (없으면 0)
uint32_t log_sse_oldest_seq();   // 가장 오래된 보관 로그의 seq (없으면 0)
uint32_t log_sse_count();        // 현재 보관 중인 로그 개수
