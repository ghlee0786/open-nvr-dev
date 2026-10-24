# PLAN — T4: Media TLS · 연결 상한 · HELLO/OPEN 계약 (factory f-20261024-135341-e663 카드 c06)

## 목표
작업 목록(docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md) T4 를 `apps/nvr-server/src/media/media_server.{h,cpp}` 만 고쳐 구현하고,
`apps/nvr-server/tests/media/` 의 새 파일에서 TLS 루프백으로 완료 기준을 본다. server.cpp 배선은 c11 몫.

## 진행
- [x] `MediaDeps` 에 `tls`(shared_ptr<nvr::tls::TlsProvider>, nullptr = 평문) · `node_id` · `epoch` · `versions` 추가
- [x] 연결: `asio::ssl::stream<tcp::socket>`(tls 있을 때) / `tcp::socket`(평문) — `Connection::withStream` 으로 한 코드 경로
- [x] 5초 마감(수락 → 핸드셰이크 → HELLO, ERROR 없이 닫음) · 미인증 IP 별 8 · 전체 256(`Admission`) · HELLO 실패 IP 별 1분 10회 → 60초 수락 즉시 닫음
- [x] HELLO: proto 확인(없으면 1, 다르면 `unsupported` fatal) · 토큰 128 B · 티켓 2 KiB 상한 · HELLO_OK 에 session · proto · node_id · epoch · versions · limits{max_streams 256, max_c2s_payload 65536}
- [x] OPEN: `ticket` / `tickets{cam}` — 서명 · 만료(`unauthorized`, 스트림 오류) · u == 연결 사용자(`forbidden`) · cam · ops · 구간. 없으면 연결 사용자의 권한(HELLO 가 티켓이면 그 티켓). 재생 seek 도 같은 티켓으로 다시 검사
- [x] stream_id 1 ~ 0x00FFFFFF · 열린 스트림 256 · prefetch 64 → `stream_limit{limit}`
- [x] payload 인증 전 4 KiB(넘으면 바로 닫음) · 뒤 64 KiB(`payload_too_large{limit}` 뒤 닫음) · C→S 토큰 버킷 100/s · 200(`rate_limited{retry_after_s}` 뒤 닫음)
- [x] `error()` 에 `fatal` · `details`. fatal 은 ERROR 를 큐에 바로 넣고, 다 보낸 뒤 `finish()`(송신만 닫고 수신 버림, 1초 상한)
- [x] PING 2초 · 6초 무수신 끊김(HELLO_OK 뒤부터 tick)
- [x] 시험: `tests/media/media_tls_test.cpp`(11건) · `media_env.h` 의 시험 Client 를 io 스레드 비동기 + TLS 선택 + 자동 PONG 으로
- [x] scripts/check.ps1 — 결과는 아래 "검증"

## 코드 위치
- `apps/nvr-server/src/media/media_server.h` — MediaDeps(새 필드), 머리 주석에 연결 상한 요약
- `apps/nvr-server/src/media/media_server.cpp`
  - 상수 블록(kHelloDeadline · kMaxUnauthPerIp …), `Admission`(io 스레드 전용 카운터 · 실패 창)
  - `Connection`: `start`(마감 타이머 + 핸드셰이크) · `onRead` · `enqueue` · `write` · `finish/drain` · `tick` · `error` · `takeToken` · `hello` · `handle` · `openTicket` · `allowLive` · `playbackRange` · `streamRoom` · `openLive` · `openPlayback` · `control`(seek)
  - `Impl::accept`: `admission.admit(ip)` 실패면 수락 즉시 닫음, tls 면 `deps.tls->asioServerContext()`
- 시험: `apps/nvr-server/tests/media/media_tls_test.cpp`(fixture `MediaTlsTest` — CertStore::selfSign 으로 자체 서명, 클라이언트는 CA 로 그 인증서를 신뢰하는 TlsProvider), `media_env.h`(Client · `MediaServerTest::tlsProvider()` 가상 훅, node_id "node-1", epoch 7)

## 완료 기준 ↔ 시험(media_tls_test.cpp)
| 완료 기준 | 시험 |
|---|---|
| TLS 루프백 | TlsLoopbackHelloOkCarriesContractAndStreams(HELLO_OK 필드 · 라이브 FRAME · 평문 클라이언트는 끊김) |
| 5초 무HELLO 끊김 | NoHelloWithin5sIsDisconnected(≤20초 안 닫힘 · ≥4초 · ERROR 없음) |
| IP 별 9번째 미인증 거절 | NinthUnauthenticatedConnectionFromSameIpIsRejected(하나 닫으면 다시 붙음) |
| 인증 전 5 KiB → 끊김 | OversizedMessagesCloseTheConnection(+ 인증 뒤 65 KiB → payload_too_large) |
| 티켓 하나로 연결 후 OPEN 마다 다른 카메라 티켓으로 2대 | OneTicketConnectionOpensTwoCamerasWithPerOpenTickets(라이브 2대 + tickets{cam} 재생) |
| 다른 사용자 티켓 OPEN 거절 | OpenWithOtherUsersOrForgedTicketIsRejected(+ 위조 → unauthorized fatal:false, 연결 유지) |
| 257번째 스트림 stream_limit | StreamIdRangeAndStreamLimits(+ 0x01000000 bad_request · prefetch 65번째) |
| 6초 무응답 끊김 | SilentClientIsDisconnectedAfter6sButPongKeepsAlive |
| (추가) | UnsupportedProtoIsFatal · ClientMessageFloodIsRateLimited · RepeatedHelloFailuresBlockTheIp |

## 발견
- fatal ERROR 를 post 로 보내면 앞선 쓰기 완료가 먼저 돌아 close/finish 가 ERROR 를 버리는 경쟁이 있었다(옛 코드의 unauthorized 경로에도 있던 것). → `error()` 가 fatal 이면 큐에 바로 넣는다.
- 상대가 보내는 중에 바로 닫으면 Windows 가 RST 를 보내 상대가 ERROR 를 잃는다 → `finish()`(shutdown_send + 수신 버림 + 1초).
- LiveHub::unsubscribe 는 공유 cv 로 구독 스레드 전부를 깨운 뒤 하나를 join — 구독 256개에서 부하가 있으면 몇 초 걸린다. 시험 대기는 15초.
- 통합 시험 MediaClient(server_env.cpp, 소유 밖)는 PONG 을 하지 않는다 → DECISIONS 7.

## 검증(이 세션에서 돌린 것)
- `cmake --build build/check --config Release --target nvrsrv_media_test nvrsrv_media_perf_test` — 성공(media_server.cpp 경고 없음)
- `build/check/bin/Release/nvrsrv_media_test.exe` — 25/25 통과(두 프로세스 동시 실행 2회 모두)
- 흔들림 확인: `--gtest_filter=MediaTls*Flood*:MediaTls*Oversized*:MediaTls*Unsupported*:MediaTls*Repeated*:MediaServerTest.WrongToken*:MediaServerTest.Ticket* --gtest_repeat=10` 4 프로세스 동시 — 전부 통과(수정 전에는 Flood 가 대부분 실패)
- `MediaTls*` 3 프로세스 동시 — 통과
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` — 종료 코드 0, "100% tests passed, 0 tests failed out of 671"(MediaTlsTest 11건 포함, 통합 시험 포함. Disabled 4건은 원래부터)
- 그 뒤 주석 · include 만 고치고 `nvrsrv_media_test` 를 다시 빌드 · 실행 — 25/25 통과

## 남은 일 / 다른 카드
- c11: server.cpp 에서 `deps.tls`(운영 빌드 nullptr 이면 시작 거부) · `node_id` · `epoch` · `versions` 를 채운다.
- c28(H6): versions{sw, schema, proto} 값.
- server_env.cpp 소유 카드: MediaClient 자동 PONG(DECISIONS 7).
- M3(c07): prefetch 는 지금 수만 센다(프레임 버림 · play 는 M3).
