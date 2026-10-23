# DECISIONS — c11 조립(src/app)

## 1. SSE 이벤트를 타일에 어떻게 옮기나("형식은 문서화한 가정")
- options: (a) PRD R12.4 표의 이름 · 필드를 그대로 쓴다 / (b) 새 형식을 정한다 / (c) camera_state 에도 녹화 필드를 가정한다
- chosen: (a) — `recording_state {camera, state}` → `GridView::setRecording(camera, state == "recording")`, `event {camera_id, type, start_us}` → `GridView::flashEvent`. `camera_state` 는 타일에 옮기지 않는다.
- why: 서버에 SSE 가 아직 없어도 PRD 표가 유일한 목록이라고 적혀 있다. camera_state 에는 녹화 정보가 없고, 카메라 끊김은 타일의 Media 연결 상태(T4)가 이미 보인다.
- effect: `src/app/app_controller.cpp` `AppController::onSse` 한 곳. 형식이 바뀌면 그 함수만 고친다.

## 2. 활성 탭이 분리 창에 있을 때 메인 창 라이브 화면
- options: (a) 메인 창에도 같은 탭 그리드를 둔다(같은 카메라를 두 번 엶) / (b) 안내 글("이 탭은 분리된 창에 표시 중이다")
- chosen: (b)
- why: 같은 라이브를 두 번 열면 Media 연결 · 디코딩이 두 배다. 되붙이면(tabReattached) 다시 그리드가 나온다.
- effect: `AppController::showActiveTab`. 다른 탭으로 자동 전환이 필요하면 거기서 고른다.

## 3. tab.rotation.toggle 의 범위
- options: (a) layout.live.rotation.enabled 만 바꾸고 알림 / (b) dwell_s 마다 탭을 돌리는 타이머까지
- chosen: (a)
- why: 목표는 "화면 세부(S0–S23)는 만들지 않는다" 이고 동작 연결만 요구했다. 순환 화면(일시 정지 · 이벤트 시 멈춤)은 2차 화면 카드의 일이다.
- effect: `AppController::connectActions` 의 `tab.rotation.toggle`. 순환을 넣을 때 같은 곳에 타이머를 둔다.

## 4. sessionRestored 때 어떤 라이브를 다시 여나
- options: (a) 끊긴 것만 / (b) AuthFailed · Forbidden 을 뺀 모두
- chosen: (b)
- why: 목표가 "sessionRestored 에 열려 있던 라이브를 모두 다시 엶". 장애 조치로 노드가 바뀌면 살아 있던 연결도 옛 노드에 붙어 있다. AuthFailed · Forbidden 은 "재시도 멈춤" 이므로 뺀다(타일을 다시 열면 새로 시도).
- effect: `AppLiveSource::resumeAll`.

## 5. 티켓 만료 판단
- options: (a) 티켓 만료 시각을 따로 계산 / (b) 새 연결은 늘 새 엔드포인트(새 티켓)를 받는다
- chosen: (b)
- why: 서버는 티켓을 HELLO 에서만 검사한다(apps/nvr-server/src/media/media_server.cpp). 같은 연결의 resize(CLOSE + OPEN_LIVE)는 티켓과 상관없고, 다시 연결할 때만 새 티켓이 필요하다.
- effect: `AppLiveSource::attempt` 가 늘 fetchMediaEndpoint 부터 한다.

## 6. 공개 API 변경
- 다른 영역의 공개 API 는 바꾸지 않았다. 계약 12 의 `WindowManager::setContentFactory` 는 실제 구현에서 생성자 인자(`ContentFactory = tab → TabContent`)이고 `windowsChanged()` 는 인자가 없다(c9 의 결정) — 그 모양 그대로 썼다.
