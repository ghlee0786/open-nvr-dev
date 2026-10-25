# 결정 기록 — N3 카메라 세션 예산(factory f-20261025-175151-03a8 카드 c3)

## 1. 기존 시험 tests/media/media_server_test.cpp 의 사다리 기대값이 목표와 맞지 않는다(맡은 경로 밖)
- options: (a) 목표대로 구현하고 바꿔야 할 시험을 여기 적는다 (b) 옛 동작(capabilities.max_sessions · 예비 없음)을 남겨 시험을 살린다 (c) BLOCKED
- chosen: (a)
- why: 목표가 "capabilities.max_sessions 는 믿지 않는다" · "used = 고정 + 전이 예비 1 + 피어" 를 명시했고, 이 둘은 media 시험의 기대값과 수학적으로 함께 설 수 없다(pattern: follow-recommended · autonomy). `tests/media/**` 는 이 작업이 쓸 수 없는 경로다.
- effect: `apps/nvr-server/tests/media/media_server_test.cpp` 의 두 시험이 실패한다 — 같은 factory 의 통합 단계(또는 media 영역 담당)가 아래처럼 고쳐야 한다.
  - `ladderCamera(id, max_sessions)` 는 `c.capabilities = {{"max_sessions", n}}` 대신 `c.max_sessions = n;`(관리자 값)으로 한도를 준다.
  - `StreamLadder.PicksSmallestStepAtLeastTileHeight` 끝 세 줄(한도 3, 녹화 1 + 예비 1 → 라이브 단계 하나): `pickStep(l, 300, {5, 3})` → `"p3"`(그대로), `pickStep(l, 300, {5})` → `"p3"`(이제 한도), `pickStep(l, 700, {5, 3})` → `"p1"`(그대로). 주석 "한도 3(녹화 포함)" 은 "한도 3 = 녹화 1 + 전이 예비 1 + 라이브 1".
  - `MediaServerTest.OpenLiveWithTilePxChoosesLadderStepWithinSessionLimit`: 첫 카메라를 `ladderCamera(kCamA, 4)`(라이브 단계 둘)로 만들면 a=p3 · b=p1 · d=p3 · e=p0 의 기대가 그대로 선다. 마지막 "한도 4 는 p2 를 새로 연다" 는 `ladderCamera(kCamA, 5)` 로 바꾼다.
  - 되돌리려면 `live/ladder.cpp` 의 `pickStep` 에서 `kTransitionReserve` 를 빼면 된다(PRD R20.2 와 어긋난다).

## 2. 예산을 넘는 라이브 요청이 받을 단계
- options: (a) PRD R20.2 대로 열린 단계 가운데 높이가 가장 가까운 것(녹화 채널 팬아웃 stream 0 포함) (b) 언제나 stream 0
- chosen: (a)
- why: 명세의 기준이 PRD 이고("한도에 닿을 때 … 녹화 채널 팬아웃 포함"), 이미 열린 서브 단계를 두고 4K 메인을 주는 것은 대역폭 낭비다. 열린 라이브 단계가 없으면 결과는 stream 0 으로 목표 문장과 같다(pattern: follow-recommended).
- effect: `live::pickStep` 의 마지막 루프. stream 0 으로 고정하려면 그 루프를 `return 녹화 단계` 로 바꾼다.

## 3. "시청자를 stream 0 으로 옮긴다" 를 어디서 하나
- options: (a) CameraSessionManager 가 녹화 채널 프레임을 막힌 라이브 stream 번호로도 넘긴다(팬아웃 별칭) (b) LiveHub · Media 서버가 구독을 (카메라, 0) 으로 옮긴다
- chosen: (a)
- why: (b) 는 live_hub · media_server(맡은 경로 밖, 다른 작업이 고치는 중)를 바꿔야 한다. (a) 는 ingest 안에서 끝나고 시청자 쪽에는 새 StreamInfo + 키프레임부터의 스트림으로 보인다(pattern: reuse).
- effect: `Channel::fanout` · `forwardFanout`. 녹화기(records sink)에는 별칭 프레임을 주지 않는다. 시청자가 모두 떠나면(linger 뒤) 풀리고 다음 시청은 자기 단계를 다시 열어 본다. Media 쪽이 직접 옮기게 되면 `forwardFanout` 을 지우면 된다.

## 4. checkSessionBudget 의 계산 · 적용 범위
- options: needed 에 피어 세션을 (a) 이중 녹화(부) 몫과 max 로 센다 (b) 그대로 더한다 / 검사를 (c) 켜는 저장에만 (d) 켜진 상태의 모든 저장에
- chosen: (a) + (c). needed = 녹화(주, mode≠off) 1 + max(이중 녹화 1, 피어 세션) + 서브 녹화 0 + 전이 예비 1
- why: 피어가 연 세션의 평상시 몫이 바로 이중 녹화(부)라서 (b) 는 두 번 센다. PRD 문구가 "켜는 저장" 이고, (d) 면 실측 한도가 내려간 카메라의 보존 기간 하나도 못 바꾼다(pattern: follow-recommended).
- effect: `ingest/session_budget.cpp`. 라우트는 피어 세션을 0 으로 넘긴다 — H1 이 하트비트 값을 넘기게 되면 `routes_cameras.cpp` 의 두 호출의 세 번째 인자만 바꾼다.

## 5. 서브 녹화(recording.secondary_stream)는 dto 에 없다
- options: (a) 0 으로 세고 남긴다 (b) 라우트에서 본문 JSON 을 따로 읽는다 (c) dto 에 필드를 더한다
- chosen: (a)
- why: `libs/nvrcore/include/nvrcore/dto.h` 는 맡은 경로 밖이고, 저장되지도 않는 값을 예산에 세는 것은 의미가 없다. 서브 녹화 기능 자체가 아직 없다.
- effect: 바꿔야 할 곳 — `dto::RecordingSettings` 에 `bool secondary_stream = false;` 와 `dto.cpp fields()` 등록. 그 뒤 `session_budget.cpp` 의 서브 녹화 몫과 `ladder.cpp ladderOf` 의 `fixed_sessions` 에 1 을 더한다(주석으로 자리를 표시해 두었다).

## 6. PUT /cameras/{id}(카메라 전체 저장)에도 예산 검사를 넣는다
- options: (a) 넣는다 (b) 목표에 적힌 PUT /cameras/{id}/recording 만
- chosen: (a)
- why: 전체 저장의 `recording` 으로도 이중 녹화를 켤 수 있어 (b) 는 우회로가 남는다(pattern: broad). 같은 파일에 몇 줄이다. 한도는 같은 저장에서 바꾼 max_sessions 를 쓴다.
- effect: `api/routes_cameras.cpp` PUT /cameras/:id. PRD R20.2 설정 검사 줄에 적었다.

## 7. 실측 한도 · sessionCounts 가 세는 "열린 세션"
- options: (a) 연결 중 + 스트리밍 채널 (b) 스트리밍만
- chosen: (a), 실측 때는 거절당한 그 채널을 뺀다
- why: 연결 중인 채널도 카메라 쪽 세션 자리를 잡고 있을 수 있고, 예산은 넉넉히 세는 쪽이 안전하다. 하트비트(sessionCounts)와 같은 정의를 쓴다.
- effect: `openSessionsLocked` · `sessionCounts`.

## 8. 녹화 채널이 막혀 라이브 단계를 닫았을 때 다시 시도하는 간격
- options: (a) 첫 백오프 간격(1초 ±20%) (b) 보통 백오프(늘어나는 간격)
- chosen: (a) — 닫은 라이브 단계가 있을 때만. 없으면 보통 백오프
- why: 세션을 내줬으니 곧 될 것이고, 녹화 공백을 줄이는 것이 우선이다(PRD 우선순위 녹화 > 라이브). TEARDOWN 이 먼저 닿도록 0 이 아니라 1초다.
- effect: `onClosed` 의 limit 분기.

## 9. 서버 조립(app/server.cpp)의 피어 세션 배선은 하지 않는다
- options: (a) 주입 지점만 두고 기본 빈 맵 (b) server.cpp 에 배선
- chosen: (a)
- why: 계약이 "H1 은 다른 factory 의 몫, 여기서는 주입 지점만" 이라 했고 server.cpp 는 맡은 경로 밖이다.
- effect: H1 이 `CameraSessionManager::setPeerSessionCounts` 와 `live::DbLadderSource::setPeerSessionCounts` 에 같은 함수(하트비트 camera_sessions)를 넘기고, 하트비트 응답에 `sessionCounts()` 를 싣는다.

## 10. TCP 연결 거부 = session_limit 과 기존 rtsp 시험 · 카메라 재부팅
- options: (a) 목표대로 RtspClient 는 거부를 session_limit 으로 내고, 기존 시험 `RtspClientClose.StopGivesNoCallbacksAndConnectFailureIsNetwork` 의 기대값을 session_limit 으로 바꾼다 (b) 거부는 network 로 둔다
- chosen: (a). 다만 ingest 는 그 카메라에 열린 세션이 하나도 없을 때(피어 포함 0)의 TCP 연결 거부는 한도로 보지 않는다 — 실측 한도를 남기지 않고 팬아웃 · 라이브 단계 닫기도 하지 않으며 보통 백오프로 다시 시도한다.
- why: 목표가 "TCP 연결 거부를 session_limit 으로 분류" 를 명시했다(시험은 tests/rtsp/** 로 맡은 경로 안이고 이름도 바꿨다 — RtspClientClose.StopGivesNoCallbacksAndConnectRefusedIsSessionLimit). 그러나 재부팅 중인 카메라도 연결을 거부하므로, 그대로 두면 "최소 1" 규칙 때문에 observed_max_sessions 가 1 로 굳어 라이브 단계가 영영 막힌다(실측 한도는 올라가지 않는다).
- effect: `onClosed` 의 `lim` 계산. 거부를 언제나 한도로 보려면 그 조건을 `lim = limit` 으로 바꾼다.
