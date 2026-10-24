# PLAN — c2 헤디드 E2E 기반(앱 내장 시험 드라이버 · scripts/e2e · 캔버스 비교 이미지)

## 목표
contracts 의 'E2E(c2 소유)': NVR_E2E_DRIVER 옵션 + e2e 프리셋, src/e2e 드라이버(127.0.0.1 줄 단위 JSON), scripts/e2e.ps1(빌드 → 서버 · 카메라 → 시나리오 → 결과 표 → 정리), scripts/e2e-compare.ps1(캔버스 ↔ 클라이언트 비교 PNG), README · 견본 시나리오 s1-smoke, tests/e2e_driver. scripts/check.ps1 종료 코드 0.

## 진행
- [x] CMake: `apps/nvr-client/CMakeLists.txt` — `option(NVR_E2E_DRIVER OFF)`, src/e2e 를 nvrcli 에서 빼고 ON 일 때만 nvr-client 에(+Qt6::Test, NVR_E2E_DRIVER=1), 시험 nvr_client_e2e_driver_test 에는 늘 직접 컴파일
- [x] `CMakePresets.json` — configure/build 프리셋 `e2e`(build/e2e, Release, NVR_BUILD_TESTS OFF, NVR_E2E_DRIVER ON, 대상 nvr-server · nvr-client)
- [x] `src/app/main.cpp` — `#ifdef NVR_E2E_DRIVER` 안에서만 `--e2e-port <n>` 과 드라이버(로그인 대화 상자보다 먼저 listen). 실패하면 종료 코드 2
- [x] `src/e2e/e2e_protocol.{h,cpp}` — 순수 파서 · 응답 줄 · 값 비교
- [x] `src/e2e/e2e_driver.{h,cpp}` — QTcpServer, find · click · dblclick · rightclick · type · key · drag · wait · grab · state · invoke(ScreenHost)
- [x] `src/e2e/native_drag_{win,linux}.cpp` — Windows 실제 마우스 끌기(SendInput, 별도 스레드)
- [x] `tests/e2e_driver/e2e_driver_test.cpp` — 12개 시험(파서 3 + 위젯 트리 9)
- [x] `scripts/e2e/dc-render.js` — .dc.html 최소 런타임, `scripts/e2e-compare.ps1`
- [x] `scripts/e2e.ps1`, `apps/nvr-client/e2e/scenarios/s1-smoke.json`, `apps/nvr-client/e2e/README.md`, `.gitignore`(/data/e2e/)
- [x] scripts/e2e.ps1 실제 실행 → s1-smoke 통과 · 비교 이미지 열어 봄
- [x] scripts/check.ps1 종료 코드 0

## 남은 일 · 알려진 점
- 로그인 화면(S0) 카드가 대화 상자를 바꾸면 s1-smoke.json 의 1–4 단계를 S0 요소 ID 로 바꾼다(DECISIONS 4).
- 화면 카드들이 objectName(화면 ID · 요소 ID · tileState)을 달아야 시나리오가 그 화면을 조작할 수 있다. 지금 라이브 쪽은 livePage · liveTabs 정도만 있다.
- 실제 마우스 끌기(Windows)는 실제 화면에서 아직 시나리오로 돌려 보지 않았다(offscreen 합성 경로만 시험). 카메라 트리 카드가 첫 사용자다.
- 첫 실행(-Reset 상태)에서는 run-demo 의 녹화 수신 확인이 "0/10대" 로 끝날 수 있다(60초 제한) — 시나리오에는 영향 없었다.

## 새로 온 사람이 알아야 할 것
- 드라이버 명령 · 시나리오 형식 · 실행법: `apps/nvr-client/e2e/README.md`
- 결정: `DECISIONS.md`(응답 시점 · 실제 마우스 끌기 · 로그인 방법 · 포트 · 캔버스 렌더 방법 …)
- .dc.html 은 support.js(저장소에 없음) 템플릿이라 브라우저로 그대로 열면 빈 화면 — dc-render.js 가 대신 푼다.
- PowerShell 5.1 은 BOM 없는 UTF-8 .ps1 의 한글을 깨뜨린다 — scripts/*.ps1 은 UTF-8 BOM.
- 인라인 `<script>` 에 런타임을 실을 때 `</` 는 `<\/` 로 바꾼다(dc-render.js 안에 `</` 글자 정규식을 쓰지 않는다 — `/[<]/g`).

## 검증(명령과 결과)
- `cmake --build build/check --config Release --target nvr_client_e2e_driver_test nvr-client` → 성공(경고 없음)
- `build/check/bin/Release/nvr_client_e2e_driver_test.exe`(QT_QPA_PLATFORM=offscreen) → 12 tests PASSED
- `scripts/e2e-compare.ps1 -Board S1`(클라이언트 없이) → Main 캔버스가 제대로 그려짐(AppBar · 트리 · 4×4 병합 그리드 · 이벤트 패널 · PTZ)
- `scripts/e2e.ps1`(처음, 빌드 포함) → 데모 스택 뒤에서 멈춤: `| Out-Host` 파이프를 서버 · 시뮬레이터가 물려받아 닫히지 않았다 → Start-Process -NoNewWindow + WaitForExit 로 고침
- `scripts/e2e.ps1 -NoBuild` → s1-smoke 통과 10/10 · 25.7초 · 종료 코드 0, 남은 nvr-server/nvr-client/mediamtx 없음. 산출물 data/e2e/s1-smoke/{grid,window}.png · data/e2e/compare/s1-smoke-S1.png(1280×800 @1x)
- 일부러 실패하는 시나리오($TEMP, 없는 objectName wait) → 실패 행 · 이유 · failure.png · 종료 코드 1
- OFF 빌드(build/check) nvr-client.exe 에 "e2e-port" 글자 0개, e2e 빌드 1개
- `scripts/check.ps1` → 100% tests passed, 0 failed out of 654(드라이버 시험 12개 포함), 종료 코드 0

## 비교 이미지에서 본 차이(s1-smoke-S1.png, 왼쪽 캔버스 · 오른쪽 클라이언트)
- 클라이언트에 아직 없는 것: 왼쪽 카메라 트리(지역 · 그룹 · 전체, 검색, 필터 칩), 오른쪽 실시간 이벤트 패널 · PTZ, 메뉴 줄(파일 보기 …) · 분할 프리셋 줄 · 순환 · 편집 단추, 아래 상태 줄(노드 · 연결 · 녹화 · 저장 · 암호 모듈).
- AppBar: 캔버스는 로고 + "NVR Client 관제센터 A" · 오른쪽에 작업 공간 탭(라이브 재생 이벤트 검색 설정) · 자원 칩 · 테마 · admin. 클라이언트는 햄버거 + "Open NVR — admin" · 작업 공간 탭이 왼쪽 · 진단 탭이 더 있다 · 자원은 경고 아이콘 글자.
- 그리드: 캔버스는 4×4 병합(큰 칸 1 + 12) 탭 "정문 감시"…, 클라이언트는 데모 레이아웃 2×2 탭(실제 영상 4개). 타일 머리글(이름 · REC)과 아래 시각 · 스트림 표시는 비슷한 자리에 있다. 타일 테두리(선택 파랑 · 이벤트 주황)는 클라이언트에 없다.

## 이번 시도(t-20261024-194610-f4c5) — 되돌려진 앞선 시도를 통합 브랜치에서 다시 검증
앞선 시도(9b24b21)는 병합 뒤 검사에서 시험 1개가 실패해 되돌려졌다(205acd1). 실패한 시험 이름은 보고에 잘려 남지 않았다.
이번에는 앞선 시도의 파일 16개를 그대로 되살리고(git show 9b24b21:<경로>), c1 · c7 이 들어간 지금 코드에서 다시 검증했다(DECISIONS 10).

### 검증(이번 세션)
- `scripts/check.ps1` 1회차 → 빌드 중 `error C1060: 컴파일러의 힙 공간이 부족합니다`(다른 작업자들과 동시 빌드로 메모리 부족 — 코드 문제 아님)
- `scripts/check.ps1` 2회차(증분) → `100% tests passed, 0 tests failed out of 666`, 종료 코드 0
- 드라이버 시험 흔들림 확인: `nvr_client_e2e_driver_test.exe --gtest_repeat=15` 를 6개 동시에(QT_QPA_PLATFORM=offscreen) → 90회 모두 12 tests PASSED
- `scripts/e2e.ps1`(e2e 프리셋 빌드부터) → s1-smoke 통과 10/10 · 33.2초 · 종료 코드 0, 끝난 뒤 nvr-server · nvr-client · mediamtx 프로세스 없음
- 비교 이미지 `data/e2e/compare/s1-smoke-S1.png`(1280×800 @1x, 왼쪽 캔버스 Main.dc.html · 오른쪽 클라이언트)를 열어 봄 — 차이는 위 "비교 이미지에서 본 차이" 와 같다(클라이언트는 2×2 데모 레이아웃에 실제 영상 4개, 카메라 트리 · 이벤트 패널 · PTZ · 메뉴 줄 · 분할 프리셋 줄은 아직 없음, AppBar 배치 다름)
- OFF 빌드(build/check) nvr-client.exe 의 "e2e-port" 글자 0개, e2e 빌드 1개
