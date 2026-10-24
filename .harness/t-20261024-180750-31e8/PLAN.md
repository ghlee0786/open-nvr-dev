# PLAN — c7 타임라인 위젯(24h~1m 배율 · 레인 · 이벤트 깃발 · 재생 헤드 · 북마크)

## 목표
계약의 timeline/ 인터페이스를 그대로 만든다(TimelineWidget · RecordingIndexClient). 모양은 docs/designs/wireframes/Playback.dc.html
의 타임라인(눈금 줄 24px · 레인 36px · 이름 칸 140px · 막대 15~27 · 바탕 줄 rs · 깃발 머리 ◆▲● · 빨간 재생 헤드 2px + 머리 삼각형).
Main.dc.html 에는 타임라인 그림이 따로 없어 재생 캔버스를 기준으로 했다. 화면 카드가 아니므로 E2E 는 c6 · c8 이 쓴다.

## 계약(factory 계획 원문)
timeline/(c7 소유): class TimelineWidget : QWidget — setRange(qint64 from_us, qint64 to_us) · setScale(Scale{H24,H12,H6,H1,M30,M10,M1})
· setLanes(QList<Lane{QString camera; QList<Span{qint64 s,e; SpanKind{Continuous,Event,Gap}}> spans}>)
· setFlags(QList<Flag{qint64 at_us; QString type; QString severity; QString camera}>) · setBookmarks(QList<Bookmark{qint64 s,e; QString name}>)
· setPlayhead(qint64) · signals seekRequested(qint64) · rangeSelected(qint64 s, qint64 e) · flagActivated(Flag) · scaleChanged.
timeline/recording_index.h: 서버 녹화 구간 · 이벤트를 받아 Lane/Flag 로 바꾸는 RecordingIndexClient(rest).
(작업 지시의 계약 글은 잘려 있어 factory 계획 세션 기록에서 찾았다.)

## 진행
- [x] `src/timeline/timeline_model.{h,cpp}` — 자료형(Scale · SpanKind · Span · Lane(+label) · Flag(+id) · Bookmark · Window · Tick · FlagCluster)
      과 순수 함수: allScales · scaleName · scaleSpanUs · tickStepUs(캔버스 간격표: 2h 1h 30m 5m 5m 1m 10s) · zoomed · visibleWindow
      (배율 ≥ 범위면 범위 전체, 아니면 재생 위치 가운데 + 범위 안으로) · timeToX · xToTime · ticks(현지 시각 배수, 10분 이하 "HH:MM:SS"
      그 밖 "HH:MM" — formatTime(Time) 사용) · clusterFlags(첫 깃발에서 10px 안을 묶고 가장 높은 심각도) · severityRank · severitySymbol
- [x] `src/timeline/timeline_widget.{h,cpp}` — 배율 버튼 7개(`timelineScale-24h` …, QButtonGroup) + 그리는 면(`timelineCanvas`).
      레인 막대: 연속 lane · 이벤트 laneev · 공백 hatch1/hatch2 빗금 + ln2 테두리. 깃발 세로선 + 머리 모양 + 묶음 숫자(rect/evt/ac).
      북마크: 눈금 줄 아래 pu 띠 + 레인 위 옅은 pu. 선택 구간: ac 18%. 툴팁: 깃발(최대 5줄) · 북마크 · 막대.
      마우스: 눈금 줄 · 재생 헤드(±4px) 끌기 → 놓을 때 seekRequested 한 번(끄는 동안 보이는 구간 고정, setPlayhead 는 미룸) ·
      깃발 클릭 → flagActivated(묶음의 첫 깃발) · 레인 위 3px 이상 끌기 → rangeSelected(보이는 구간으로 자름) · 제자리 클릭 → seekRequested.
      휠 → 한 단계 확대/축소 + scaleChanged. themeChanged 에 다시 그림.
- [x] `src/timeline/recording_index.{h,cpp}` — `GET /api/v1/recordings/timeline?cameras=&from=&to=&res_ms=` → lanesFromTimeline
      (kind 3 = Event, 그 밖 Continuous, [from, min(to,지금)) 의 틈 = Gap, 요청 순서 · 응답에 없는 카메라 뺌) · flagsFromTimeline
      ([ts,type,id,severity], 3↑ critical · 2 warning · 그 밖 info). 판정은 kit::classifyProbe(404/405/501 ServerPending · 403 NoPermission · 그 밖 Error).
- [x] 시험 `tests/timeline/timeline_test.cpp`(12개)
- [x] scripts/check.ps1 전체 종료 코드 0 — 아래 검증 참조

## 결정
DECISIONS.md 1–6(필드 추가 · severity 값 · 공백 계산 · 배율 버튼 위치 · seek 시점 · 북마크 조회 제외).

## 발견 · 주의
- 서버 timeline 응답은 지금 `{id, spans, events}` 만 준다(forbidden · elsewhere · untrusted 없음). 공백 원인 구분은 서버 필요.
- 서버 `/bookmarks` 없음.
- 깃발 묶음은 레인(camera)별이다 — clustersForLane.

## 새로 온 사람이 볼 곳
- 쓰는 법: `TimelineWidget tl; tl.setRange(day0, day0+24h); tl.setLanes(r.lanes); tl.setFlags(r.flags); tl.setPlayhead(t);`
  `RecordingIndexClient idx(ctx.rest); idx.fetch(cams, from, to, res_ms, [&](auto& r){ if (kit::applyProbe(state, r.probe, r.api, {RecordingIndexClient::endpoint()})) … });`

## 검증(이 세션에서 돌린 것)
- `cmake --build build/check --config Release --target nvr_client_timeline_test` → 처음에 `ThemeManager::color(QLatin1String)` 변환 오류 → QString 로 고침
- `nvr_client_timeline_test.exe`(offscreen) → 11/12, PlayheadDrag 시험이 실제 버그를 잡음(놓을 때 미룬 setPlayhead 를 지워 버림) → 고친 뒤 12/12 통과
- 임시 스크린샷 시험(24h · 1h · 1m, 지운 파일)으로 그린 모양을 직접 봄: 눈금 줄 · 레인 막대(연속 파랑 · 이벤트 주황 · 공백 빗금) · 깃발 머리 ◆▲● · 묶음 숫자 · 북마크 보라 띠 · 빨간 재생 헤드가 캔버스 배치대로 나옴.
  오프스크린 플랫폼에는 한글 글꼴이 없어 글자가 네모로 보임(환경 문제). 다크의 hatch1/hatch2 빗금은 토큰 값 자체가 어두워 대비가 약하다(토큰 그대로 씀).
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1 -BuildDir $TEMP\check` → 종료 코드 0, "100% tests passed, 0 tests failed out of 654"(TimelineTest 12개 포함).
  기본 build/check 는 처음 손으로 구성할 때 생긴 캐시가 "generator platform x64 불일치" 를 내는데 그 폴더는 소유 경로 밖이라 지울 수 없어 $TEMP 빌드 폴더를 썼다.
  첫 $TEMP 빌드는 다른 작업자와 겹쳐 C1060(컴파일러 힙 부족)으로 멈췄고, 같은 명령을 다시 돌려 통과.

## 남은 일
- c6(메인 아래 타임라인) · c8(재생)이 위젯을 끼우고 E2E 를 쓴다.
