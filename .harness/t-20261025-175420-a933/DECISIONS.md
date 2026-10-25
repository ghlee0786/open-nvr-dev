# 결정 기록 — c3 타일 상태 T0–T13(+T3s) · Tile 캔버스 모양 (t-20261025-175420-a933)

앞선 시도(t-20261024-232435-ec68 · t-20261025-011939-ea5d, 커밋 1eb43ea · dcc2903)의 결정 1–7 은 그대로 이어받는다
(dcc2903 의 `.harness/t-20261025-011939-ea5d/DECISIONS.md` — `git show dcc2903:.harness/t-20261025-011939-ea5d/DECISIONS.md`).
요약: 대표 상태 우선순위 표(`primaryTileState`), 이벤트는 10초 깜박인 뒤 clearEvent 까지 유지, T0 판정은 지금 정보로,
상태마다 따로 된 API(setRecordingState · flashEvent(critical) · clearEvent · setFailover · setTileLocked · gridEditRequested),
objectName `S1-10-<행>-<열>` · 빈 탭 카드 `S1-13`. 아래는 이번에 새로 갈린 것만 적는다.

## 1. 되돌려진 앞선 시도를 다시 쓰나, 새로 짜나
- options: (a) dcc2903 의 gridview 파일을 되살리고 흔들리는 곳만 고친다 (b) 처음부터 새로 짠다
- chosen: (a) — pattern: reuse · follow-recommended
- why: 기능 · 모양은 캔버스와 맞춰 둔 상태였고(앞선 비교 이미지), 되돌림 사유는 부하 흔들림이다. 실제 시간에 기대던 곳
  (T0 10초 초과, 깜박임 대기 3초, "5초 후 재시도" 반올림, 녹화 공백 경과 초)만 주입 시계로 바꾸면 된다.
  live_screen.cpp 는 이미 `setFailover` 를, live_page.cpp 는 `gridEditRequested(QString)` 신호를 '있으면' 잇게 되어 있어 그대로 맞물린다.
- effect: 결정 1–7(앞선 기록)이 그대로 유효하다.
- 사용자 추가 지시(작업 중): "db1dbe3 · cac7d0d 를 git show 로 확인해 옮겨 쓰고, 되돌림 원인인 시험만 조건 대기 · 빈 포트로 고친다".
  `git diff --stat dcc2903 db1dbe3` · `git diff --stat dcc2903 cac7d0d`(gridview · tests/gridview · e2e/scenarios)가 모두 비어 있다 —
  세 커밋의 구현이 같으므로 이미 되살린 것이 그 구현이다. 이 카드의 시험은 서버 · 소켓을 열지 않아(가짜 ILiveSource) 포트를 쓰지 않는다.
  E2E 시나리오의 포트는 scripts/e2e.ps1 의 포트 슬롯이 정한다(시나리오에 고정 포트 없음).

## 2. 시간 기반 상태를 어떻게 시험하나(주입 가능한 시계)
- options: (a) `TileClock{mono_us, wall_us}`(std::function 둘)을 TileWidget · GridView 에 `setClock` 으로 넣는다
  (b) 전역 시계 바꾸기 함수 (c) common/clock 에 가짜 시계를 더한다
- chosen: (a) — pattern: follow-recommended
- why: (c) 는 이 카드가 고칠 수 없는 src/common 이고, (b) 는 같은 프로세스의 다른 시험(app · e2e)에 새어 나간다.
  비어 있으면 monoUs · wallUs 를 쓰므로 부르는 쪽은 아무것도 바꾸지 않는다.
- effect: 시험은 `FakeClock::advanceMs` 로 정확한 경계(10초 · 10초+1μs, 0.5초 깜박임, 공백 12→15초)를 본다. 속성 'tileState' 는
  타일의 다시 그리기 주기(연결 중 250ms · 그 밖 1초)에 갱신되므로 시험은 `test::waitUntil` 로 조건을 기다린다(고정 sleep 없음).
  `LiveStatus::next_retry_us` 는 계속 monoUs 기준이므로 실제 앱에서는 기본 시계와 맞는다.

## 3. 실서버 E2E 에서 끊김(T4)을 어떻게 일으키나 — 이 카드 밖 변경 필요
- options: (a) 더미 카메라(onvif-sim) 제어 API 로 송출을 멈췄다 재개 (b) S10 에서 카메라 비밀번호를 틀리게 바꿈 (c) E2E 를 T1 · T2 · T7 만으로
- chosen: (a) + 타일에 '무수신 5초 = 끊김' 판정을 넣음 — pattern: broad
- why: 서버는 카메라가 멈춰도 미디어 연결을 닫거나 오류를 보내지 않고(apps/nvr-server/src/media/media_server.cpp), camera_state SSE 도 없다.
  그래서 설계 T4 "RTSP 무수신 5초 = 끊김" 을 타일이 직접 잰다(`TileWidget::kStallMs`). (b) 는 서버가 비밀번호를 DB 에만 쓰고
  수신 채널을 다시 열지 않아(routes_cameras.cpp PUT) 끊김이 생기지 않는다.
- 이 카드 밖에서 바꿔야 할 것: `scripts/e2e.ps1` 의 단계 루프에 `sim` 단계를 더한다 —
  `{ "sim": "cam01/pause" }` → `POST http://127.0.0.1:<onvif-sim control_port>/api/cameras/cam01/pause`(본문 `{}` 또는 단계의 `body`).
  지금 러너는 `cmd` 없는 단계를 건너뛰므로 `e2e/scenarios/s1-tile-disconnect.json` 은 그 전까지 T4 대기에서 실패한다.
  onvif-sim 은 `pause` · `resume` · `rtp-drop` · `auth-fail` · `reboot` 를 이미 제공한다(tools/onvif-sim/onvif_sim.py `control_action`).
- 카메라 인증 실패(설계 T5 "401 3회 연속이면 재시도 멈춤")는 서버가 클라이언트에 알리는 경로(camera_state)가 없어 실서버 E2E 로는 볼 수 없다.
  클라이언트 T5 는 지금 미디어 `unauthorized`(app_live_source.cpp)에서만 나온다. 서버가 camera_state 를 보내게 되면 조립에서 잇는다.
- effect: 무수신 판정은 화면이 한 번이라도 온 뒤에만, 단계 전환(T7 switching) 중에는 하지 않는다. 화면이 다시 오면 즉시 돌아온다.
  끄려면 `TileWidget::stalled()` 가 false 를 돌려주게 하면 된다.

## 4. property("tileStates") 의 형
- options: (a) QStringList (b) 공백으로 이은 문자열(앞선 시도)
- chosen: (a) — 계약 문구 "'tileStates'(QStringList)" 그대로
- why: 계약이 형을 정했다. E2E 드라이버는 QStringList 를 JSON 배열로 바꿔 비교한다(e2e_protocol.cpp `toJson`).
- effect: 시나리오는 `"property": "tileStates", "value": ["T1", "T2"]` 처럼 배열로 쓴다(s1-tile-maximize-main.json 고침).

## 5. 기존 공개 API 의 기본 인자
- options: (a) `flashEvent(camera, type, ts, bool critical = false)` 처럼 기본 인자로 넓힘(앞선 시도) (b) 이름이 다른 새 함수
- chosen: (a)
- why: 지금 부르는 곳(app_controller.cpp 의 `g->flashEvent(camera, type, ts)`)은 모두 직접 호출이라 그대로 빌드된다. 같은 이름의
  오버로드를 더하면 오히려 `&GridView::flashEvent` 같은 주소 쓰기가 모호해진다.
- effect: 멤버 함수 포인터로 `flashEvent` 를 받는 코드가 생기면 서명이 4개 인자인 것을 알아야 한다.

## 6. 앞선 시험의 고정 qWait
- options: (a) 기존(main 에 이미 있던) 시험의 `QTest::qWait(kRestepDebounceMs + 200)` 도 바꾼다 (b) 그대로 둔다
- chosen: (b)
- why: 그 대기들은 "디바운스가 지나도 아무 일도 없다" 를 보는 부정 확인이라 부하가 커져도 흔들리지 않고, 작업 규칙상 기존 시험은 다시 쓰지 않는다.
  이번에 새로 쓰거나 고친 시험(상태 · 깜박임 · 공백 · 무수신 · 갤러리)에는 고정 sleep 이 없다. E2E 시나리오 s1-tile-* 의 `pause` 도 조건 대기로 바꿨다.
- effect: 없음.
