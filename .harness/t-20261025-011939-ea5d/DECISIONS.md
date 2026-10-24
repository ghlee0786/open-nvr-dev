# 결정 기록 — c5 타일 상태 T0–T13 · 타일 모양

## 1. property("tileState") 에 상태가 여럿 겹칠 때 무엇을 쓰나
- options: (a) 대표 상태 하나(우선순위) (b) 겹친 상태를 모두 이어 쓴 문자열 하나 (c) 둘 다
- chosen: (c) — `tileState` = 대표 하나, `tileStates` = 전부(enum 순서, 공백으로 구분, 예 "T1 T2")
- why: E2E 드라이버의 `wait` 는 글자 그대로 비교하므로 "T1" 처럼 하나를 기다리는 시나리오가 자연스럽다. 겹침을 봐야 하는 경우(최대화 + T7 등)는 `tileStates` 로 본다.
- effect: 우선순위는 `primaryTileState`(tile_widget.cpp `kOrder`) 한 곳 — T9 > T6 > T12 > T5 > T4 > T0 > T3s > T3 > T11 > T13 > T8 > T7 > T2 > T1 > T10. 바꾸려면 그 표만 고친다. 상태가 없으면(빈 칸 · 녹화 상태 모름) 빈 문자열.

## 2. 이벤트(T3 · T3s)를 언제 지우나
- options: (a) 10초 깜박인 뒤 유지, 명시적 확인(clearEvent)으로만 해제 (b) 10초 뒤 자동 해제(이전 동작)
- chosen: (a) — `TileWidget/GridView::clearEvent`. 깜박임은 1초 주기(0.5초 켜짐 · 0.5초 꺼짐) 10초, 그 뒤 늘 켬.
- why: 설계 문서 · 캔버스 "10초 깜박임 후 유지 · 정보 이벤트는 확인하면 해제". 확인 화면(실시간 이벤트 패널 S1-14 · 알람 메모 S1-19)은 다른 카드라 여기서는 해제 API 만 낸다.
- effect: 조립(AppController)이 아직 clearEvent 를 부르지 않으므로 지금은 이벤트가 난 타일이 확인 화면이 붙을 때까지 T3 로 남는다. 자동 해제로 되돌리려면 `refresh()` 에서 경과 시간으로 clearEvent 하면 된다. 심각 알람(T3s)이 떠 있으면 뒤이은 정보 이벤트가 덮지 않는다.
- 움직임 줄이기 설정(캔버스: 깜박이지 않고 3px 10초)은 클라이언트에 그 설정이 아직 없어 넣지 않았다.

## 3. T0(연결 중)의 단계 · 10초 초과 판정
- options: (a) LiveStatus 에 단계 필드를 더해 소스가 채움 (b) 타일이 지금 있는 정보로 판단
- chosen: (b) — Conn::Connecting = "스트림 요청", Conn::Live 인데 첫 화면 없음 = "첫 I-frame 대기". 경과 ms 는 타일이 T0 에 들어간 시각부터 잰다. 10초(kConnectTimeoutMs)를 넘으면 T4 "연결 끊김 · 시간 초과".
- why: AppLiveSource(app/)는 이 카드가 고칠 수 없고, 지금 상태만으로 캔버스 표기를 낼 수 있다. "세션 열기" 단계는 AppLiveSource 가 알려 주지 않아 따로 보이지 않는다.
- effect: 세션 단계를 따로 보이려면 LiveStatus 에 stage 를 더하고 AppLiveSource 가 채우면 된다(조립 카드).

## 4. 새 상태 API 의 모양
- options: (a) `setCameraState(camera, struct)` 하나 (b) 상태마다 따로
- chosen: (b) — `GridView::setRecordingState(camera, RecordingState{Unknown,Recording,NotRecording,Gap}, gap_since_us)` · `flashEvent(camera, type, ts, critical=false)` · `clearEvent(camera)` · `setFailover(bool)` · `setTileLocked(bool)`, 신호 `gridEditRequested(tab)`. 기존 `setRecording(camera, bool)` · `flashEvent(camera, type, ts)` 는 그대로 쓰인다.
- why: SSE `recording_state` 의 세 값과 서버 전환 · 조작 잠금은 출처가 서로 달라 하나로 묶으면 부르는 쪽이 매번 나머지를 채워야 한다.
- effect: 서버 전환(T12)이 시작되면 그리드가 아는 녹화 상태를 모두 버린다 — 끝난 뒤 새 recording_state 가 올 때까지 "녹화 상태 모름".

## 5. 조립에 이어야 할 것(이 카드가 고칠 수 없는 곳 — app/app_controller.cpp)
- `GridView::gridEditRequested(tab)` → `screens_->invoke("grid.edit", {{"tab", tab}})` (makeGrid 안에서 connect). 잇기 전에는 빈 탭 안내의 [분할 편집] 이 아무것도 하지 않는다.
- SSE `recording_state` 의 `state == "gap"` → `setRecordingState(camera, RecordingState::Gap, since_us)` (지금은 gap 도 setRecording(false) = T10 으로 보인다).
- 알람 연결 이벤트 · 심각도 → `flashEvent(..., critical)`, 확인 → `clearEvent(camera)`.
- 서버 전환 시작 · 끝 → `setFailover(true/false)`, 조작 잠금(S1-18) → `setTileLocked(true/false)`.

## 6. 캔버스와 다르게 그린 곳
- options: 캔버스 그대로 vs 영상 감시에 필요한 만큼 고침
- chosen: T8(디코더 과부하)의 가운데 안내는 띠 전체가 아니라 글 둘레만 vov 로 덮는다. 나머지(T0 · T4 · T5 · T6 · T9 · T12)는 캔버스처럼 위아래 띠 사이를 vov 로 덮는다.
- why: T8 은 영상이 살아 있는 상태라 띠 전체를 덮으면 관제가 막힌다(캔버스는 정지 그림이라 차이가 안 보인다).
- effect: tile_widget.cpp 의 가운데 안내 그리기 한 줄(`T8DecoderOverload` 분기)만 지우면 캔버스와 같아진다.
- 이벤트(T3 · T3s) · T7 · T8 칸에서도 녹화 배지(REC)를 이벤트 배지 오른쪽에 함께 둔다(캔버스는 한 칸에 배지 하나만 그렸다). 녹화 여부는 늘 보여야 한다는 설계 결정 1번("연결됨 ≠ 녹화됨")을 따랐다.
- 스트림 칩에는 목표대로 fps 를 붙인다(캔버스 "SUB 640×360" → "SUB 640×360 · 25fps"). "녹화 상태 모름"(서버가 아직 알려 주지 않음)은 앞선 작업의 결정을 지켰다(캔버스에 없는 상태).
- 자물쇠 아이콘은 res/icons 에 없고 이 카드는 res 를 고칠 수 없어 캔버스의 선 그림을 QPainter 로 옮겼다.

## 7. 타일 objectName
- options: (a) 모두 "S1-10" (b) "S1-10-<행>-<열>"
- chosen: (b)
- why: 드라이버는 objectName 으로만 찾고 같은 이름이 여럿이면 보이는 것 중 첫째를 고른다 — 칸 하나를 집을 수 없다.
- effect: 빈 탭 안내 카드 = "S1-13", 단추 = "S1-13-edit" · "S1-13-close".

## 8. 되돌려진 앞선 시도를 다시 쓰나, 새로 만드나
- options: (a) 1eb43ea 파일을 그대로 되살림 (b) 새로 짬
- chosen: (a)
- why: 되돌림 사유(검사 1개 실패)는 이 변경과 무관한 서버 시험(h265 종단)이었고, 이번 세션 전체 검사에서 676개 모두 통과했다. 목표 · 범위도 같다.
- effect: 결정 1–7 은 그대로 유효하다. 같은 서버 시험이 또 흔들리면 그 시험만 다시 돌려 확인한다.
