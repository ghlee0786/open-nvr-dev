# PLAN — E2 SSE 이벤트 스트림(factory f-20261025-175153-48a6 · 카드 c3)

## 목표
작업 목록(docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md) E2 를 PRD R12.4(유일한 목록) · R7.7 · R8.6 대로 구현해
클라이언트가 녹화 · 카메라 상태를 서버에서 받게 한다. 소유 경로: api/sse.* · api/sse_hub.* · api/CMakeLists.txt ·
api/core_routes.cpp · app/server.cpp · tests/api/sse_test.cpp · PRD.

## 진행
- [x] `apps/nvr-server/src/api/sse_hub.h/.cpp` — SseHub(publish → id, 링 60초 · 1,000건, 연결 등록/해제, 사용자당 4,
      keepalive 주기 · 시계 주입, 권한 필터, 화면 잠금 요약, AuthService 구독 → perm_changed · session, IFrameSink 로
      camera_state · recording_state)
- [x] `apps/nvr-server/src/api/sse.cpp` — `GET /api/v1/events/stream`(publicRoute + 직접 validate, chunked content
      provider text/event-stream, Last-Event-ID, 429). core_routes.cpp 는 이미 sse 를 playback 의 /events 라우트보다
      먼저 등록한다 — 바꾸지 않았다. `/events/:id` GET 은 아직 없다(playback 은 /events · /events/:id/ack 만).
- [x] `apps/nvr-server/src/app/server.cpp` — `api::SseHub sse(*db, auth, perms)`(api 보다 먼저 선언), `routes.sse = &sse`,
      `sessions.addSink(&sse)`, shutdown 첫 줄 `sse.stop()`, `live::LiveHub hub(sessions, cfg.live.gop_cache_max_ms)`(c1 계약)
- [x] PRD R12.4 — `alarm_summary` 행, session 종료 뒤 스트림 닫기, id 시작값, reset 형태, 429 응답, 인증 · 잠긴 세션 허용,
      거름 규칙, 화면 잠금 규칙
- [x] 시험 `apps/nvr-server/tests/api/sse_test.cpp`(nvrsrv_api_test 에 glob 으로 들어간다) 10건
- [x] DECISIONS.md(11절 — 남은 발행 지점 표 포함)
- [x] scripts/check.ps1 전체(아래 검증 참고)

## 설계 요점(새로 보는 사람용)
- publish 는 허브 잠금만 잠깐 쥐고 링에 넣고 cv 를 깨운다. 연결마다 httplib 작업 스레드 하나가 `pump` 를 돌며
  cursor 뒤 항목을 복사해 잠금 밖에서 거른다(권한 판정은 DB 를 쓰므로). 쓸 것이 없고 keepalive 주기가 되면
  `: keepalive` 주석. 첫 pump 는 곧바로 주석을 보낸다(연결 확인용 — 시험의 connect 가 이것을 기다린다).
- reset: Last-Event-ID 가 링에 없을 때(open) · 열린 연결이 링에서 밀려났을 때(pump) · 화면 잠금이 풀릴 때.
- 화면 잠금: `locks_`(세션 → LockInfo{screen, counted_id, count, max_severity}). AuthService 잠금 알림 · 잠긴 채 연결에서
  만든다. 잠금 방식은 관리 세션이면 screen, 아니면 정책 `lock_mode`.
- 세션 종료 사유는 AuthService 가 주지 않아 추정한다(DECISIONS 4 — 바꿀 곳 적어 둠).
- 수명: 허브는 ApiServer 보다 먼저 만들고(나중에 사라짐), 멈출 때 `sse.stop()` 을 api.stop() 보다 먼저 불러 스트림
  스레드가 keepalive 주기만큼 붙잡지 않게 한다. 알려진 한계: AuthService 는 구독자 목록을 복사한 뒤 잠금 밖에서
  부르므로 허브 소멸 직전 sweep 스레드의 알림과 겹치는 아주 좁은 경쟁이 있다(c2 의 MediaServer 구독도 같은 형태).

## 검증(이 세션에서 돌린 명령과 결과)
- 빌드: `cmake --build <TEMP>/bld --config Release --target nvrsrv_api_test nvr-server` → 성공(경고는 기존 deprecated 경고만)
  - 빌드 폴더는 $TEMP/bld(작업 트리 안 build/ 는 하네스가 쓰기를 막는다). 처음 VS 2022 생성기로 잘못 구성하다 생긴
    `build/check`(gitignore 대상, 미완 구성)가 작업 트리에 남아 있다 — 하네스 규칙상 Bash 로 지울 수 없어 그대로 뒀다.
- `nvrsrv_api_test.exe --gtest_filter=Sse*` → 10/10 통과(3.4초)
- 흔들림 확인: 같은 필터를 8개 프로세스로 동시에 `--gtest_repeat=10` → 80/80 통과
- `scripts/check.ps1 -BuildDir <TEMP>/bld` → (결과는 아래 "전체 검사" 에 적는다)

## 전체 검사
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1 -BuildDir <TEMP>/bld` → 종료 코드 0,
  `100% tests passed, 0 tests failed out of 997`(2295초, Disabled 표시 시험은 원래 꺼져 있던 것). 그 뒤 다시 빌드해도
  다시 컴파일할 것이 없었고 Sse* 10건이 통과했다.
- Linux(GCC) 빌드는 이 PC 에서 돌리지 않았다 — -Wall -Wextra 에 걸릴 미사용 인자 · 부호 비교가 없게 썼다.

## 남은 일
- DECISIONS 11 의 발행 지점(각 영역 카드), DECISIONS 4 의 AuthService 종료 사유 전달.
