# PLAN — c8 S4 재생(배속 0.1~32 · 동기 재생 · 날짜 달력 · 북마크)

## 목표
Playback.dc.html · 설계 문서 S4 대로 재생 작업 공간(objectName `S4`)을 만든다. 재생 미디어 명령은 `media/MediaConnection` 에
서버 계약(OPEN_PLAYBACK · CONTROL play/pause/seek/speed/step)대로 더한다. 라이브 경로는 건드리지 않는다.

## 진행
- [x] media: `MediaConnection::play/pause/seek/setSpeed/step`(control 위 도우미) · `playbackInfo` 신호(parent_stream_id · display_from_us) · `isUnsupportedOp`
- [x] screens/playback/playback_logic — 배속 단계 · 표기 · 모드 배지 · J/L · [ ] · 시각 직접 입력 · 하루 구간 · 달력 응답 · 이벤트 이동 · 북마크 응답
- [x] screens/playback/playback_engine — Media 연결 하나(token HELLO), 동기 켬 = OPEN_PLAYBACK 하나, 끔 = 카메라마다, 하위 stream_id(0x80000000+부모×16+순번) → 타일, 카메라마다 LivePipeline(Playback), GAP · EOS · ERROR → 타일 상태, 역재생은 I-frame 만, seek 뒤 요청 시각 전 프레임은 catch_up(디코딩만)
- [x] screens/playback/playback_tile — 이름 · ▶ 배속 · 가운데 상태 글 · ms 시각 · 코덱, 고른 타일 테두리, 카메라 끌어 놓기
- [x] screens/playback/calendar_popup — S4-02 달력(녹화 밑줄 · 이벤트 수 · 오늘 · 오지 않은 날 비활성)
- [x] screens/playback/playback_page — S4 전체(도구줄 · 카메라 목록 · 타일 그리드 · 전송 · 배속 · c7 타임라인 · 범례 · 녹화 없는 날 · 이벤트 패널), 북마크(GET/POST /bookmarks → 404 면 서버 준비 중), 구간 선택 메뉴 → export.open / download.open / 구간 북마크
- [x] install.cpp — 작업 공간 페이지 · 의도 playback.open / bookmark.add · playback.* 단축키 동작("재생" 메뉴는 결정 9 때문에 보류)
- [x] 시험 tests/media(3개 더함) · tests/screens_playback(logic 8 · engine 11 · page 11)
- [x] e2e 시나리오 s4-playback.json · s4-sync.json
- [x] e2e 실행 · 비교 이미지(data/e2e/compare/s4-playback-S4.png · s4-sync-S4.png)

## 코드 위치
- `apps/nvr-client/src/media/media_connection.{h,cpp}` — 재생 명령 도우미 · playbackInfo
- `apps/nvr-client/src/screens/playback/` — logic · engine · tile · calendar_popup · page · install
- `apps/nvr-client/tests/screens_playback/` — 위 시험, `tests/media/media_connection_test.cpp` 에 재생 시험 3개
- `apps/nvr-client/e2e/scenarios/s4-*.json`

## 결정 · 발견
DECISIONS.md 참고(배속 목록 합침 · token HELLO · 역재생 I-frame · 동기 끔 의미 · 검색 Enter 놓기 · "-15m" 기준 · 뺀 요소 · 서버 필요).
- 서버의 티켓 HELLO 는 연결을 카메라 하나에 묶는다 → 동기 재생은 token HELLO 가 필요.
- 서버는 재생도 카메라마다 하위 stream_id 를 쓴다(카메라 하나여도) — 엔진은 열 때 그 규칙으로 미리 타일을 맞추고, 모르는 id 는 닫은 스트림의 늦은 메시지로 버린다.
- ActionRegistry 는 범위 밖 동작을 끈다 — 시험에서 `setActiveScopes({Scope::Playback})` 가 필요(조립은 재생 작업 공간에서 켠다).

## 검증(이 세션)
- `build/check`: `nvr_client_screens_playback_test` 30/30 통과(3번 반복해도 통과), `nvr_client_media_test` 24/24, `nvr_client_app_test` 3/3.
- `scripts/check.ps1` 첫 실행: 699 중 1 실패 — `AppTest.ScreensInstalledAfterLoginBuildMenu`(내 "재생" 메뉴 때문에 하위 메뉴가 3개). 메뉴 등록을 빼고(결정 9) 다시 돌림 → 699 중 698 통과, 실패 1 = 서버 시험 RtspClientAuth.CredentialsAndFastReconnectCache(이 변경과 무관, 첫 실행에선 통과). `ctest -R "RtspClientAuth|AppTest" --repeat until-fail:3` → 5/5 통과(세 번 반복).
- E2E(헤디드, 실서버 + 더미 카메라 10대): `scripts/e2e.ps1 -NoBuild -Scenario "apps/nvr-client/e2e/scenarios/s4-*.json" -ApiPort 27480 -MediaPort 27481 -DriverPort 27490`
  → s4-playback 32/32 · s4-sync 29/29 통과. 기본 포트(17180…)는 다른 작업과 겹치지 않게 피했다. 빌드: `cmake --preset e2e` · `cmake --build --preset e2e`.
- 비교 이미지에서 고친 것: 좁은 창에서 배속 단추가 '…' 로 잘림 → 배속 줄을 따로 둠, 빈 타일 빨간 테두리(vbl) → vbg, ⏮ ⏭ 글리프 없음 → |◀◀ ▶▶|.
- 비교 이미지에 남은 차이(캔버스 ↔ 클라이언트): 카메라 패널은 지역/그룹/전체 대신 전체 목록 + 검색, 디지털 줌 · 스냅샷 단추 없음, 이벤트 패널 썸네일 · 유형 칩 없음(서버에 snapshot 없음), 레인 범례 3종(gap_reason 없음), S4-13 세그먼트 정보 없음, 축척 단추 7단계(c7 타임라인), 레인 · 깃발이 적은 것은 데모 녹화가 몇 분뿐이라서, 타일 위 영상은 실제 더미 카메라 영상.

## 남은 일
- tests/app 시험을 고친 뒤 "재생" 메뉴 되살리기(결정 9).
- 서버 필요 항목(결정 8): 북마크 GET/POST, 이벤트 스냅샷, gap_reason, 세그먼트 정보.
- 녹화 없는 날 · 달력 열림 상태의 비교 이미지는 만들지 않았다(e2e 실행기가 캔버스 상태(-State)를 시나리오에서 받지 않음).