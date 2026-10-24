# PLAN — c5 타일 상태 T0–T13 · 타일 모양(Tile 캔버스) — 다시 올림(t-20261025-011939-ea5d)

## 이번 작업(두 번째 시도)
- 앞선 시도(t-20261024-232435-ec68, 커밋 1eb43ea)는 통합 브랜치에 합친 뒤 검사 1개 실패로 되돌려졌다(5614337).
  그 시도 보고에 적힌 실패는 서버 시험 `Codecs/EndToEnd.RecordsLiveAndPlaysBackThroughServerProcess/h265` 하나였고(부하 때 흔들림),
  실패 개수(675 통과 / 1 실패)도 되돌림 사유와 같다.
- 이번에는 1eb43ea 의 gridview 파일 7개 · 시나리오 3개를 `git show 1eb43ea:<경로> > <경로>` 로 그대로 되살렸다(코드 변경 없음).
  되돌린 뒤 지금까지 src/gridview · tests/gridview 를 고친 커밋은 없어 충돌이 없다.
- 검증(이번 세션):
  - `scripts/check.ps1` 전체 — 빌드 성공, `100% tests passed, 0 tests failed out of 676`(h265 서버 시험도 통과).
  - `nvr_client_gridview_test.exe`(offscreen) — 23개 모두 통과.
  - 갤러리 → `scripts/e2e-compare.ps1 -Board Tile -Client $TEMP/tile/tile-gallery.png -Out data/e2e/compare/c5-Tile.png` 생성, 직접 열어 봄 — 아래 "검증" 의 차이 목록과 같다.


## 목표
`docs/designs/wireframes/Tile.dc.html` 과 설계 문서(S1-10 ~ S1-13 · "카메라 타일 상태 T0–T13" 표)대로
`apps/nvr-client/src/gridview` 의 TileWidget · GridView 를 다시 그린다. 상태는 `property("tileState")` 로 낸다.
빈 칸 '+' · 빈 탭 안내 + [분할 편집] [탭 닫기]. 기존 공개 API 는 지키고 새 상태용 API 만 더한다. 영상 위 색은 `ui::videoColor` 만.
시험 `tests/gridview/` 를 넓히고, 시나리오 `e2e/scenarios/s1-tile-*.json`, 비교 이미지(Tile 보드).

## 관련 코드
- `apps/nvr-client/src/gridview/live_source.h/.cpp` — `TileState`(T0 … T13 · T3s), `tileStateId`, `RecordingState`.
- `apps/nvr-client/src/gridview/tile_widget.h/.cpp` — 상태 판정 `tileStates`(순수 함수) · 대표 상태 `primaryTileState` · 깜박임 `eventBorderVisible`,
  `TileOverlay::paintEvent`(상단 띠 · 하단 칩 · 가운데 띠 · 테두리), 상태 글(`badges` · `osdText` · `streamText` · `messageText`).
- `apps/nvr-client/src/gridview/grid_view.h/.cpp` — 타일 objectName `S1-10-<행>-<열>`, 빈 탭 카드 `S1-13`, 잠금 · 서버 전환 · 녹화 상태 전달.
- 부르는 쪽(고칠 수 없음): `src/app/app_controller.cpp`(setRecording · flashEvent · makeGrid), `src/screens/live/live_page.cpp`.

## 진행
- [x] 캔버스 · 설계 문서 읽기, 상태별 표기 정리(아래 표)
- [x] TileState 확장(T0 · T3s · T10 · T11 · T12 · T13), tileStateId
- [x] TileWidget 다시 그리기(캔버스 배치: 상단 띠 이름 + 잠김 + 배지 / 하단 왼쪽 OSD 칩 · 오른쪽 스트림 칩 / 가운데 vov 띠)
- [x] T0 단계 · 경과 ms · 10초 초과 → T4, T3/T3s 10초 깜박임(1초 주기) 후 유지 · clearEvent
- [x] T10 · T11(경과 초 증가) · T12(정지 화면 · 확인 중) · T13(자물쇠 · 조작 막기)
- [x] GridView: 빈 탭 안내(S1-13) + [분할 편집](신호) [탭 닫기](모델), 잠금 중 선택 · 키 · 끌어 놓기 · 칸 편집 막기
- [x] property("tileState") · ("tileStates")
- [x] 시험 넓히기(상태 전이 · 대표 상태 · 깜박임 시간 · 잠금 · 빈 탭 · 그리기 스모크 · 상태 갤러리)
- [x] 시나리오 s1-tile-live · s1-tile-empty-tab · s1-tile-maximize-main
- [x] 빌드 · gridview 시험 통과(아래 "검증")
- [x] 상태 갤러리 PNG → `scripts/e2e-compare.ps1 -Board Tile` 비교 이미지, 직접 보고 차이 적기
- [ ] E2E 시나리오 실행(실서버 · 실제 창 필요 — 이 작업에서는 돌리지 않음, 아래 참고)

## 상태별 표기(캔버스 기준)
| 상태 | 상단 배지 | 가운데 띠 | 하단 오른쪽 | 테두리 |
|---|---|---|---|---|
| T0 | "… 연결 중"(vtx3) | 단계 + "n ms" | SUB | — |
| T1 | record-fill + REC | — | SUB 640×360 · fps | — |
| T2 | (그대로) | — | | 검정 1px + vac 2px |
| T3 | flag-fill + "유형 HH:mm:ss" | — | | vevl 2px, 10초 깜박 후 유지 |
| T3s | diamond-fill + "심각 유형 시각" | — | | vrecl 1px 이중선 |
| T4 | x-circle-fill + 끊김(오류) | "연결 끊김 · 원인 · n회차\nn초 후 재시도"(vrec) | — | vbl 1px |
| T5 | x-circle-fill + 인증 | "카메라 인증 실패 · 재시도 멈춤\nn초 후 다시 시도" | — | vbl 1px |
| T6 | 없음 | 볼 권한 없음 | — | — |
| T7 | (녹화 배지) | — | MAIN WxH · fps · 자동(· 전환 중) | 전환 중 vwl 1px |
| T8 | (녹화 배지) | I-frame 전용 표시 중(글 둘레만) | I-ONLY n fps | vwl 1px |
| T9 | — | 놓으면 배치/바꾸기(· Shift 교환) | | vac 2px 점선 |
| T10 | circle + 녹화 안 됨 | — | | — |
| T11 | triangle-fill + 녹화 공백 n초 | — | | vbl 1px |
| T12 | "… 확인 중" | arrows-clockwise + 서버 전환 중\n정지 화면(vev) | SUB | vwl 1px |
| T13 | 자물쇠 + 잠김(vact) + 녹화 배지 | — | | — |
빈 칸 = 테마 pn 바탕 + 가운데 '+'(tx4). 칸 너비 < 260 이면 이름만 · 배지는 기호만.

## 결정
`DECISIONS.md` 참고(대표 상태 우선순위 · 이벤트 유지 · T0 판정 · API 모양 · 조립에 이을 것 · 캔버스와 다른 곳 · objectName).

## 검증
- 빌드: `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:\workspace_cpp\nvr-deps` 후
  `cmake --build build/check --config Release --target nvr_client_gridview_test` — 오류 없음.
- 시험: `QT_QPA_PLATFORM=offscreen build/check/bin/Release/nvr_client_gridview_test.exe` — 23개 모두 통과
  (기존 13 + 새 10: 상태 전이 · 대표 상태 · 깜박임 시간 · 속성 · 이벤트 유지/해제 · 공백/서버 전환 · 잠금 · 빈 탭 · 테두리 픽셀 · 갤러리).
  기존 시험 중 캔버스로 글이 바뀐 단언(스트림 "SUB 320×240", 빈 칸 '+', T4 안내 두 줄, I-ONLY/MAIN 이 배지 대신 스트림 칩)만 새 표기로 고쳤다.
  StatusAndFlags 시험은 첫 화면 전이 T0 이 되었으므로 영상을 넣고 첫 화면을 기다린 뒤 같은 단언을 한다.
- 비교 이미지: `NVR_TILE_GALLERY=data/e2e/tile QT_QPA_FONTDIR=C:\Windows\Fonts` 로 `--gtest_filter=*Gallery*` →
  `scripts/e2e-compare.ps1 -Board Tile -Client data/e2e/tile/tile-gallery.png -Out data/e2e/compare/c5-Tile.png`.
  (오프스크린은 글꼴이 없어 QT_QPA_FONTDIR 를 줘야 글자가 보인다.) 직접 열어 본 차이:
  - 배치(상단 띠 이름 · 배지, 하단 왼쪽 OSD · 오른쪽 스트림 칩, 가운데 vov 띠, 테두리 색 · 두께 · 이중선 · 점선)는 캔버스와 같다.
  - 이벤트 · T7 · T8 칸에 REC 배지가 함께 있다(DECISIONS 6). 스트림 칩에 fps 가 붙는다.
  - 시험 영상(testsrc)은 4:3 이라 좌우가 비고, 캔버스는 꽉 채운 그림이다. OSD 는 고정폭 글꼴 대신 앱 글꼴 + 고정폭 숫자.
  - T5 안내는 "카메라 인증 실패 · 재시도 멈춤 / n초 후 다시 시도"(캔버스 "5분 대기").
  - 캔버스 위쪽 AppBar · 도움말 ? 단추는 갤러리에 없다(부품 보드 장식).
- 전체 검사: `scripts/check.ps1` — 빌드 성공, 676개 중 675 통과. 실패 1개는 서버 시험
  `Codecs/EndToEnd.RecordsLiveAndPlaysBackThroughServerProcess/h265`(41.99초, 부하 중)이고, 같은 시험을
  `ctest -R "RecordsLiveAndPlaysBackThroughServerProcess|GridView|TileState"` 로 혼자 다시 돌리면 24/24 통과 —
  병렬 부하에서 흔들리는 서버 시험이며 이 변경(gridview)과 무관하다.

## 남은 일 · 이어받는 사람에게
- 조립(app_controller.cpp)에 이을 것: DECISIONS.md 5번.
- E2E 시나리오(s1-tile-live · s1-tile-empty-tab · s1-tile-maximize-main)는 실서버 + 더미 카메라 + 실제 창이 필요해
  `scripts/check.ps1` 에 들지 않는다. 이 작업에서는 다른 작업과 포트(17180 …)가 겹칠 수 있어 돌리지 않았다 —
  `powershell -File scripts/e2e.ps1 -Scenario "apps/nvr-client/e2e/scenarios/s1-tile-*.json"` 로 돌린다.
  s1-tile-live 는 데모 레이아웃(.dev/run-demo.ps1 의 2×2 탭)과 서버 recording_state 로 T1 이 오는 것을 전제로 한다.
