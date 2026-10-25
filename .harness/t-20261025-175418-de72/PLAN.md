# PLAN — S1-08 카메라 트리 (factory f-20261025-175157-cdd2 · 카드 c2)

## 목표
설계 문서 S1-08 · wireframes/Main.dc.html 의 왼쪽 트리를 `apps/nvr-client/src/screens/camera_tree` 에 만들고
`installCameraTree` 에서 `ctx.host->addLeftDock("cameraTree", …)` 로 붙인다. 보기 지역 · 그룹 · 전체, 검색(이름 · 주소 · 경로),
상태 필터(온라인 · 오프라인 · 녹화 중 · 알람 · 권한 없음), 상태 아이콘 · 개수 배지, 다중 선택 끌어 놓기(makeCameraMime, 그룹 = 그 그룹 카메라 전부),
더블클릭 `live.focusCamera`, 오른쪽 클릭(재생 · 설정 · 진단 · 지도, 권한 없으면 비활성 + 툴팁), 의도 `camera.locate {camera}`,
화면 상태(불러오는 중 · 빈 상태 · 오류 · 권한 없음 · 서버 전환 중), 실시간 이벤트 + 주기 갱신.
시험: `tests/screens_camera_tree`(offscreen, 가짜 서버 listen(0), 조건 대기), E2E `e2e/scenarios/s1-camera-tree-*.json`.

## 쓰기 범위
`apps/nvr-client/src/screens/camera_tree/**` · `apps/nvr-client/tests/screens_camera_tree/**` · `apps/nvr-client/e2e/scenarios/s1-camera-tree*.json` · 이 폴더.

## 코드 위치(새로 온 사람용)
- `src/screens/camera_tree/tree_model.{h,cpp}` — 순수 계산: 서버 JSON → Camera/Region/Group, 진단 JSON → LiveState,
  `statusOf`(아이콘) · `passes`(필터) · `matches`(검색: 이름 · host · 모델 · 지역 경로 · 그룹 이름) · `countStates` ·
  `buildRows`(모드별 행, 폴더 배지 = 보이는 카메라 수, 폴더 상태 = 가장 급한 것) · `folderPathOf`(찾아가기용 폴더 경로).
- `src/screens/camera_tree/camera_tree.{h,cpp}` — 위젯 `CameraTree`(루트 objectName `cameraTree`). 행은 `TreeRow` 위젯
  (`S1-08-row-<n>`, 속성 kind · key · label · tag · status · count · selected) — E2E 드라이버가 objectName 으로만 누르고 끌 수 있어서.
  요소: `S1-08-header` · `S1-08-count`(연결/전체) · `S1-08-mode-region|group|all` · `S1-08-search` ·
  `S1-08-filter-all|online|offline|recording|alarm|no_permission` · `S1-08-switching`(서버 전환 중 띠) · `S1-08-body`(ScreenState, 속성 screenState) ·
  `S1-08-list` · `S1-08-menu`(오른쪽 클릭, 항목 `S1-08-menu-playback|download|settings|diagnose|emap`). 루트 속성 `treeState`.
- `src/screens/camera_tree/install.cpp` — 도크 `cameraTree` · 의도 `camera.locate` · 기본 동작 `tree.search`(Ctrl+Shift+F) → 검색 칸 ·
  세션 신호(sseEvent → handleSse, stateChanged(Reconnecting) → setSwitching, loggedIn/sessionRestored → reload).
- 데이터: `GET /api/v1/cameras`(effective_perms 로 LIVE · PLAYBACK · EXPORT 판정) · `/regions` · `/groups`(S11 과 같은 계약) ·
  `GET /api/v1/cameras/{id}/diagnostics`(camera.manage, record/live 채널 streaming · backoff) · `GET /api/v1/events?from&acked=false&severity=3&limit=1000`.
  10초마다 다시 받는다(`kRefreshMs`, `setRefreshInterval`). 앞 갱신이 돌고 있으면 건너뛴다(늦은 서버에서 굶지 않게).

## 진행
- [x] 앞 시도(237ce2d / b3b9000, 되돌려짐)의 파일을 찾아 바탕으로 삼음 — DECISIONS 1
- [x] tree_model: 필터 5종 · 경로 검색 · 폴더 상태 · 그룹 없음 · 진단 파싱 · folderPathOf
- [x] CameraTree: 다중 선택(클릭 · Ctrl · Shift · Shift+위/아래 · Ctrl+A) · 끌기 MIME(LIVE 없는 카메라 뺌) · 메뉴(권한 비활성 + 툴팁) ·
      locate · 주기 갱신 · SSE · 서버 전환 중 · 일시 오류 유지 · 빈 상태 [카메라 추가] → camera.add
- [x] install.cpp
- [x] 시험 tests/screens_camera_tree/camera_tree_test.cpp(모델 6 + 위젯 11)
- [x] E2E s1-camera-tree-search.json · s1-camera-tree-drag.json
- [x] 빌드 · 단위 시험 통과 확인(17/17, 5개 동시 × 4회 = 20회 모두 통과)
- [x] scripts/check.ps1 — 종료 코드 0, 994/994
- [x] E2E s1-camera-tree-search 49/49 통과(데모 -Reset 뒤 포함) · 비교 이미지 확인
- [ ] E2E s1-camera-tree-drag — c3(타일 objectName) 합류 전이라 9단계에서 멈춤, 실제 마우스 놓기는 GridView/드라이버 쪽 문제(DECISIONS 10 · 11)

## 추가 지시(turn 2) — a97b804 · d3001ef
- [x] `git show` / `git rev-parse` 로 비교: 두 커밋은 237ce2d · b3b9000 의 머지이고 카메라 트리 파일이 이번 작업의 바탕과 같다(DECISIONS 1 · 12).
- [x] 되돌림 원인 쪽 시험 점검: 모든 비동기 대기는 `waitUntil(…, 15000)`, 가짜 서버는 `listen()`(빈 포트). 남아 있던 `qWaitForWindowExposed` 기본 5초 상한을 15초로.
- [x] 다시 빌드 · 시험: `nvr_client_screens_camera_tree_test` 5개 동시 × 4회 → 실패 0, `[ PASSED ] 17 tests`.

## 검증 기록
vcpkg 잠금에 다른 작업자 10여 개가 줄 서 있어, 빠른 확인용 빌드는 이미 설치된 패키지를 읽기만 하는 별도 폴더로 구성했다:
`cmake -S . -B $TEMP/ct -G "Visual Studio 18 2026" -A x64 -DNVR_DEPS=C:\workspace_cpp
vr-deps -DVCPKG_MANIFEST_INSTALL=OFF -DVCPKG_INSTALLED_DIR=C:/workspace_cpp/open-nvr-dev/build/check/vcpkg_installed`
(E2E 용 build/e2e 도 같은 방식 + `-DNVR_PRESET=e2e -DNVR_BUILD_TESTS=OFF -DNVR_E2E_DRIVER=ON` — 이 PC 에는 VS 2022 가 없어 프리셋의 생성기를 덮어씀).

- 단위 시험: `nvr_client_screens_camera_tree_test.exe`(QT_QPA_PLATFORM=offscreen) → `[ PASSED ] 17 tests`. 부하 확인으로 5개를 동시에 4번(20회) → 실패 0.
  - 처음 실행에서 고친 것: 한글을 QLatin1String 으로 비교한 시험 실수, 카메라 0대일 때 빈 지역 폴더 대신 빈 상태, 지워진 행 위젯 포인터를 쓴 시험,
    목록 응답 셋 중 일부만 온 사이에 다시 그려 '오류' 가 잠깐 보이던 것(응답을 모아 onLoaded 에서 한꺼번에 반영), 갱신 응답이 SSE 값을 덮던 시험 순서(busy() 조건 대기).
- 전체 검사: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → `100% tests passed, 0 tests failed out of 994`, 종료 코드 0.
  (고치기 전 코드로 돈 첫 실행은 카메라 트리 3건 + `MediaTlsTest.OneTicketConnectionOpensTwoCamerasWithPerOpenTickets` 1건 실패 — 뒤의 것은 서버 시험으로 이 변경과 무관하고 다음 실행에서 통과.)
- E2E: `scripts/e2e.ps1 -NoBuild -Scenario apps/nvr-client/e2e/scenarios/s1-camera-tree-search.json` → 49/49 통과(3회, 마지막은 `-Reset` 으로 데모 새로 만든 뒤).
  비교 이미지 `data/e2e/compare/s1-camera-tree-search-S1.png` 를 열어 봄 — 머리(카메라 10/10 · ?) · 지역/그룹/전체 · 검색 칸 · 필터 칩 · '지역 없음' 폴더(배지 10) · 녹화 중 점이 캔버스와 같은 자리.
  첫 비교에서 칩 글자가 셋씩 놓여 잘려("온…0") 둘씩 세 줄로 바꿨다. 다른 점: 데모에 지역 · 그룹이 없어 '지역 없음' 하나, 더미 카메라가 모두 PTZ 라 태그가 PTZ, 도크 제목 "카메라" 가 머리 위에 한 번 더(기반 MainWindow 도크).
- E2E 드래그: `s1-camera-tree-drag.json` → 9단계 `S1-10-3-3` 을 찾지 못함(c3 합류 전). 임시 변형($TEMP, livePage 로 끌기)은 단계는 모두 통과했으나
  화면을 보니 그리드에 놓이지 않았다 — 임시 진단 로그로 QDrag 는 트리에서 시작 · 진행되지만 결과가 IgnoreAction 임을 확인(DECISIONS 11). 진단 코드는 지웠다.
  서버 과부하(CPU 100%)로 세션이 '다시 연결 중' 이 된 실행에서 트리의 '서버 전환 중' 띠가 뜨는 것도 화면으로 확인했다.

## 남은 일 · 다른 곳에 필요한 것
- `settings.open {page:'camera', camera}` 의 camera 를 S10 이 받도록 — screen_host.cpp 또는 camera_settings/install.cpp (DECISIONS 5).
- 서버: 목록에 `camera_state` · `recording_state` 를 싣거나 상태 SSE 를 보내면 주기 진단 요청을 줄일 수 있다(DECISIONS 2).
- 드래그 E2E 는 c3(타일 objectName `S1-10-r-c` · `tileState`)가 합쳐져야 돈다(DECISIONS 10).
- 실제 마우스 끌기가 그리드에 놓이지 않는 것 — GridView 의 OLE 놓기 · E2E 드라이버 확인 필요(DECISIONS 11).
- 처음 구성 시도에서 worktree 에 `build/ct` 가 반쯤 생겼다(.gitignore 의 /build/, 하네스 가드가 지우기를 막음) — 필요 없으면 지워도 된다.
