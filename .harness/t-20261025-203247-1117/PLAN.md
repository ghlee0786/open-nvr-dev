# PLAN — M5 Media 권한 회수 · 주기 재검증 (factory f-20261025-175153-48a6 카드 c2)

## 목표
작업 목록 `docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md` M5 의 Media 쪽(PRD R8.8 · R13.6 · R15 권한 회수).
쓰기 라우트의 perm_epoch 증가 · notifyPrincipalChanged 는 이미 main 에 있다(api/routes_users.cpp permWrite).
app/server.cpp · api/ · playback/ · PRD 는 고치지 않는다(카드 계약).

## 진행
- [x] (a) 색인 — `media/revocation.h/.cpp` `Revocation`: 연결 → {user_id, token_hash(비면 HELLO 티켓 연결), 스트림 map{sid → kind · cameras · 재생 위치}}, user_id → 연결 집합. io 스레드에서만.
- [x] (b) `revokeUser(user_id, optional<cameras>)` — 토큰 연결은 `AuthService::validateHash`, 티켓 연결은 `lockedUntil` · `principalFor` 로 상태 확인. 잃었으면 `ERROR{revoked, fatal:true, details{reason}}` 뒤 종료, 살아 있으면 권한 스냅숏 갱신(`refreshPrincipal`) 후 스트림마다 cameraPerms(LIVE/PLAYBACK) · 재생 하한 재평가 → `ERROR{revoked, stream_id, fatal:false, details{reason}}`. 회수마다 감사 `perm.revoke`.
- [x] (c) `MediaServer::start` 에서 `Revocation::start`(subscribePrincipalChanged · subscribeSessionState(ended 만)), `stop` 에서 unsubscribe. 콜백은 `Gate` 로 io 스레드에 post(멈춘 뒤에는 버림 — notify 가 잠금 밖에서 복사본을 부르므로).
- [x] (d) 주기 타이머 — `MediaDeps.revalidate_ms`(0 이면 정책 `revalidate_s`, 주기마다 다시 읽음) 마다 `revalidateAll`. 재생은 마지막으로 보낸 FRAME ts(`notePlaybackPosition`)가 지금 하한보다 이르면 `reason:"playback_limit"` 로 닫는다. play 는 같은 하한으로 거절, seek 는 기존 재계산(시계만 now_us).
- [x] 시험용 조절점(MediaDeps 기본값 필드): `revalidate_ms=0` · `no_revoke_notify=false` · `now_us`(가짜 시계) · `audit=nullptr`.
- [x] 시험 `tests/media/media_revoke_test.cpp` 6건 · `tests/auth/revalidate_test.cpp` 1건.
- [x] `scripts/check.ps1` — 결과는 아래 '검증'.

## 바꾼 파일
- `apps/nvr-server/src/media/revocation.h/.cpp`(새) — 본문 전부.
- `apps/nvr-server/src/media/media_server.h` — MediaDeps 기본값 필드 4개 · 머리 주석 한 줄.
- `apps/nvr-server/src/media/media_server.cpp` — Connection 이 `RevocableConnection` 구현(refreshPrincipal · revokeStream · revokeConnection), 색인 등록(hello · openLive · openPlayback) · 해제(closeStream · close), close 의 스트림 정리를 `stopStreams()` 로 묶음, `now()`(MediaDeps.now_us), 재생 위치 추적, play/seek 하한 검사 `playbackAllowedAt`, Impl 에 `Revocation` 멤버 · start/stop 훅.
- `apps/nvr-server/src/auth/auth_service.h/.cpp` — `validateHash`(validate 가 위임) · `audit()` 접근자. auth/revalidate.* 는 필요 없어 만들지 않았다.
- `apps/nvr-server/tests/media/media_env.h` — Client 수신 시각(`lastRxAt`) · fixture 훅 `configure(MediaDeps&)`.
- CMake 는 고치지 않았다(폴더 *.cpp · *_test.cpp glob).

## 처음 보는 사람을 위한 맥락
- Media 연결 클래스 `Connection` 은 media_server.cpp 안에 있고 io 스레드 하나(`Impl::io`)에서만 상태를 만진다. 회수기는 그 스레드에서 돌고, Connection 에는 인터페이스(`RevocableConnection`)로만 명령한다.
- 회수 판정 순서(revocation.cpp `check`): 연결 상태 → (살아 있으면) 권한 스냅숏 갱신 → 스트림 평가 → 닫기 · 감사. 색인은 Connection 을 부르기 전에 먼저 지운다(Connection 의 closeStream/close 가 다시 지워도 무해).
- fatal 끊기 때는 `stopStreams()` 로 구독 · 재생을 먼저 멈춘다 — 계속 들어오는 라이브 프레임 때문에 `close_after_write_` 가 끝없이 밀리지 않게.
- 시험 fixture `MediaRevokeTest`(알림 경로, 주기 300초) · `MediaRevalidateTest`(알림 끔, 주기 200 ms). 권한 쓰기는 permWrite 와 같은 순서(트랜잭션 안 bumpPermEpoch → 커밋 뒤 notify)를 시험이 흉내 낸다.

## 검증(이 세션에서 돌린 명령과 결과)
- 빌드: `cmake --build build/check --config Release --target nvrsrv_media_test nvrsrv_auth_test nvr-server` → 오류 · 경고 없음.
- `build/check/bin/Release/nvrsrv_media_test.exe --gtest_filter="MediaRevoke*:MediaRevalidate*"` → 6/6 통과(LIVE 제거 175 ms 등).
- `build/check/bin/Release/nvrsrv_auth_test.exe --gtest_filter="Revalidate*"` → 1/1 통과.
- `ctest -R "MediaRevoke|MediaRevalidate|RevalidateTest" -j 12 --repeat until-fail:8` → 7/7 통과(8회 반복, 병렬).
- `ctest -R Media -LE perf -j 8` → 84/84 통과.
- `scripts/check.ps1` → 빌드 성공, ctest 994건 중 993 통과 · 1 실패(종료 코드 8). 실패는 `RtspClientUdp.StreamsOverUdp` 하나 —
  "UDP 를 연 mediamtx 를 띄우지 못했다"(외부 시험 카메라 mediamtx 기동 실패, 다른 factory 와 같은 PC 에서 동시에 돌던 부하 때).
  이 카드가 건드리지 않은 rtsp 영역이고, 곧바로 `ctest -R RtspClientUdp --repeat until-fail:3` 로 다시 돌리면 통과했다.
  Media · auth 시험은 check.ps1 안에서도 모두 통과.
- 앞 세션의 check.ps1 첫 실행(230/998 까지)은 세션이 끝나며 멈췄다 — 그때까지 실패 없음.

## 남은 일(이 카드 밖 — DECISIONS.md 참조)
- app/server.cpp: `auth.setAudit(&audit)` 또는 MediaDeps `.audit` — 지금 운영 조립은 perm.revoke 행을 남기지 못한다(결정 7).
- api/routes_cameras.cpp: 카메라 지역 이동 · 삭제에 permWrite(결정 6).
- playback/: 세션 하한 갱신 API · 파일 경계 재계산(결정 5).
- 세션 잠김(session_locked) 처리 — U2(결정 9).
