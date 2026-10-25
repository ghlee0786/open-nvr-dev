# 결정 기록 — c8 S4 재생

## 1. 배속 단추 목록(카드 문구 0.1·0.25·…·32 와 캔버스 ◀8 ◀4 ◀1 · 0.1 0.5 … 6 …)이 다름
- options: (a) 카드 목록만 (b) 캔버스 목록만 (c) 둘을 합침
- chosen: (c) ◀8 ◀4 ◀1 · 0.1 · 0.25 · 0.5 · 1 · 2 · 4 · 6 · 8 · 16 · 32
- why: 카드는 0.25 를, 캔버스(우선)는 6 과 역재생을 요구한다. 서버는 −32~32(0 제외) 아무 값이나 받는다.
- effect: 단추 13개. `screens/playback/playback_logic.cpp` 의 `speedSteps()` 한 곳만 바꾸면 된다.

## 2. 재생 Media 연결을 티켓 HELLO 가 아닌 token HELLO 로 연다
- options: (a) 카메라마다 티켓 연결 (b) token 연결 하나
- chosen: (b)
- why: 서버의 티켓 HELLO 는 연결을 티켓의 카메라 하나에 묶어(`playbackRange` 가 다른 카메라를 거절) 동기 재생(OPEN_PLAYBACK 하나에 여러 카메라)이 안 된다. 권한은 서버가 OPEN 마다 사용자 권한으로 다시 본다.
- effect: 3단계(세션 저장소 없는 노드, 티켓 필수)에서는 OPEN_PLAYBACK 의 `tickets` 필드를 채워야 한다 — `PlaybackEngine::connectMedia` · `openStreams` 에서 바꾼다.

## 3. 역재생 표시
- options: (a) GOP 를 모아 거꾸로 디코딩 · 표시(video/ 파이프라인 변경 필요) (b) 역재생 때 I-frame 만 넣는다
- chosen: (b)
- why: GOP 를 거꾸로 표시하려면 공용 `video/LivePipeline` 을 바꿔야 하는데 이 카드의 경로 밖이다. 캔버스의 배지도 "역재생 · I-frame".
- effect: ◀1 · ◀4 도 I-frame 간격으로 움직인다. 파이프라인에 GOP 역순 표시가 생기면 `PlaybackEngine::onFrame` 의 키 프레임 거르기를 빼면 된다.

## 4. 동기 끔의 뜻
- options: (a) 끄면 타일마다 따로 열고 제어는 고른 타일만 (b) 끄면 제어 단추가 모든 스트림에 따로 같은 명령
- chosen: (a)
- why: 카드 "끄면 각자" — 각자 다른 시각 · 배속으로 볼 수 있어야 뜻이 있다.
- effect: 동기를 바꾸면 지금 위치에서 다시 연다. 타일 머리에 그 타일의 배속 · ❚❚ 가 보인다.

## 5. E2E 에서 카메라 놓기
- options: (a) 목록 항목 끌기(드라이버는 objectName 으로만 찾아 항목을 못 고른다) (b) playback.open 의도(서버가 정하는 카메라 id 를 시나리오가 모른다) (c) 검색 칸 Enter = 맨 위 카메라 놓기
- chosen: (c) — 검색 칸에서 Enter 를 누르면 맨 위에 보이는 카메라를 다음 칸에 놓는다(사용자에게도 키보드 놓기가 된다)
- why: 시나리오는 더미 카메라 이름(tools/onvif-sim/cameras.json)만 안다.
- effect: `PlaybackPage::buildCameraPanel` 의 returnPressed 연결.

## 6. 시각 직접 입력 "-15m" 의 기준
- options: (a) 지금(벽시계) 기준 (b) 지금 재생 위치 기준
- chosen: (a)
- why: "어제 14:30" 과 같이 지금을 기준으로 읽는 편이 한 가지 규칙이라 헷갈리지 않는다. 지금 뒤 시각은 거절한다.
- effect: `parseGotoTime` 의 now_us 인자에 재생 위치를 주면 (b)가 된다.

## 7. 캔버스 요소 중 이 카드에서 뺀 것
- options: 모두 구현 / 서버 · 공용 부품이 있는 것만
- chosen: 디지털 줌 · 스냅샷 단추, 카메라 지역/그룹 묶음(전체 목록 + 검색만), 이벤트 패널의 썸네일 · 유형 칩, S4-13 세그먼트 정보, 9단계 축척(c7 타임라인은 7단계)은 넣지 않았다.
- why: 카드 목표 목록에 없고, 썸네일(`GET /events/{id}/snapshot`)과 세그먼트 정보는 서버에 없으며, 축척 단추는 c7 의 공용 타임라인이 정한다. 아이콘 SVG(res/icons)는 이 카드의 경로 밖이라 전송 단추는 캔버스와 같은 글자(⏮ ◀ ◁| ❚❚ |▷ ▶ ⏭)로 그렸다.
- effect: 비교 이미지에서 이 차이가 보인다(보고에 적음).

## 8. 다른 경로에 필요한 변경(이 카드에서 고치지 않음)
- 서버 필요: `GET /api/v1/bookmarks?cameras=&from=&to=` → `{"bookmarks":[{"id","camera","at_us","end_us"?,"name"?}]}` · `POST /api/v1/bookmarks {camera, at_us, end_us?, name?}` — 지금은 404 라 '서버 준비 중'.
- 서버 필요: `GET /api/v1/events/{id}/snapshot`(이벤트 패널 썸네일), 카메라 세그먼트 · GOP · 암호 정보(S4-13)를 PLAYBACK 권한으로 읽는 길.
- 서버 필요: timeline 의 `gap_reason`(장애 공백 · 스케줄 외 · 권한 밖 · 다른 노드 구분) — 지금 레인은 연속 · 이벤트 · 없음 세 가지뿐.
- Media 재생 명령(play · pause · seek · speed · step)은 서버에 모두 있다 — 모르는 op 응답(bad_request "모르는 op …")이 오면 화면이 '서버 준비 중' 으로 보이게만 해 두었다.

## 9. "재생" 메뉴 항목을 넣지 않음
- options: (a) `host->addMenuAction("재생", playback.*)` (b) 넣지 않음(단축키 · 화면 단추만)
- chosen: (b)
- why: `apps/nvr-client/tests/app/app_test.cpp` 의 `ScreensInstalledAfterLoginBuildMenu` 가 주 메뉴의 하위 메뉴 수를 정확히 2개로 단언한다(화면 모듈이 메뉴를 더하지 않던 때 쓴 시험). (a)면 3개가 되어 저장소 검사가 깨진다. 이 시험은 이 카드의 경로 밖이다.
- effect: 바꿀 곳 — 그 시험의 `EXPECT_EQ(...findChildren<QMenu*>(...).size(), 2)` 를 "두 번 만들어도 늘지 않는다"(buildMenu 전후 수 비교)로 고친 뒤 `screens/playback/install.cpp` 끝에 addMenuAction 반복문을 되살리면 된다.
