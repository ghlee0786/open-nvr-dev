# PLAN — c1 클라이언트 빌드 골격 · 공용 타입 · 시험 기반 (factory f-20261024-002920-8040)

## 목표
apps/nvr-client 를 처음 만든다. 계약 1(빌드)과 계약 3(src/common)을 그대로 구현한다.
계약 전문은 계획 세션 기록에 있다(이 작업 프롬프트에서는 계약 1 끝이 잘려 있었다):
`C:\Users\lsiri\.claude\projects\D--workspace-cpp-nvr--harness-worktrees-f-20261024-002920-8040-plan\*.jsonl` 의 "contracts" 필드.

## 진행
- [x] apps/nvr-client/CMakeLists.txt — NVR_BUILD_CLIENT OFF → return · Qt 6.8(Core Gui Widgets Network OpenGL OpenGLWidgets Test) 또는 FFmpeg::avcodec 없음 → STATUS "…건너뜀" + NVR_BUILD_CLIENT OFF(CACHE FORCE) + return · AUTOMOC · nvrcli(GLOB_RECURSE CONFIGURE_DEPENDS src/*.cpp src/*.h, main.cpp 제외, include 기준 src, PUBLIC nvrcore Qt6 6종 FFmpeg avcodec/avformat/avutil/swscale pdh dxgi d3d11 dxguid) · nvr-client(WIN32) · nvrcli_test_support(tests/support/*.cpp 중 qt_gtest_main.cpp 제외, include 기준 tests, nvrcli Qt6::Test GTest::gtest nvr_test_support, NVR_SOURCE_DIR) · tests/<dir>(support 제외)에 .cpp 가 있으면 nvr_client_<dir>_test + gtest_discover_tests(PRE_TEST, TIMEOUT 300, ENVIRONMENT QT_QPA_PLATFORM=offscreen)
- [x] src/app/main.cpp — QApplication · 앱/조직 이름 "nvr-client" · registerMetaTypes · 빈 QMainWindow "NVR 클라이언트"(c11 이 바꾼다)
- [x] src/common — clock · json_util · paths · workspace · media_types(registerMetaTypes) · resource_types · layout_remote.h(ILayoutRemote, Q_OBJECT 헤더 전용 — AUTOMOC 가 mocs_compilation 에 넣음)
- [x] tests/support — qt_gtest_main.cpp(QT_QPA_PLATFORM 비면 offscreen → InitGoogleTest → QApplication → registerMetaTypes → RUN_ALL_TESTS) · qt_test_util.h/.cpp(waitFor = QTest::qWaitFor, tempDataDir = QTemporaryDir 를 프로세스 끝까지 보관하고 NVR_CLIENT_DATA_DIR 로 설정)
- [x] tests/common/common_test.cpp — 10개 시험(json 왕복 · 잘못된 JSON · 한글 UTF-8 · levelOf 경계 · 리소스 이름 · workspace id 왕복 · appDataDir 환경 변수 · 메타 타입 QVariant · 시계 · offscreen QApplication)
- [x] 건너뜀 확인(아래)
- [x] scripts/check.ps1 전체 — 결과는 아래 "검증"

## 알아 둘 것
- 루트 CMakeLists.txt 는 apps/* 를 이름순으로 더한다 → nvr-client 가 nvr-server 보다 먼저 구성된다. nvr_test_support 는 이름으로만 링크하므로 생성 단계에서 풀린다. nvr_import_ffmpeg() 는 TARGET 이 이미 있으면 바로 돌아오므로 nvr-client 가 먼저 불러도 nvr-export · 서버와 충돌하지 않는다.
- 시험 실행에는 Qt · FFmpeg bin 이 PATH 에 있어야 한다(check.ps1 이 넣는다). DLL 을 실행 파일 옆에 복사하지 않는다 — Qt6Core.dll 을 옮기면 플러그인(platforms/qoffscreen.dll)을 못 찾는다.
- "CMAKE_PREFIX_PATH 비움" 으로는 Qt 를 숨길 수 없다(NvrDeps.cmake 가 덧붙임) → DECISIONS 4.
- VS 생성기에서 파일을 **지우면** 첫 빌드가 C1083 으로 한 번 실패하고(MSBuild 가 이미 읽은 프로젝트) 다음 빌드부터 정상. 파일을 **더하는** 것은 첫 빌드에 바로 들어간다.

## 검증(이 세션에서 돌린 것)
- `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=D:\workspace_cpp\nvr-deps` → 구성 성공.
- `cmake --build build/check --config Release --target nvr-client nvr_client_common_test` → 경고 0(warning 줄 없음), 두 대상 빌드.
- `ctest --test-dir build/check -C Release -R "^(JsonUtil|ResourceTypes|Workspace|Paths|MediaTypes|Clock|QtApp)\."`(PATH 에 Qt · ffmpeg bin) → 10/10 통과.
- 건너뜀: `-DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON`($TEMP/cfg-noqt) → "-- nvr-client: Qt 6.8(…)을 찾지 못해 건너뜀", 구성 종료 코드 0, 캐시 NVR_BUILD_CLIENT:BOOL=OFF, nvr-client.vcxproj 없음. `-DNVR_BUILD_CLIENT=OFF`($TEMP/cfg-off) → 종료 코드 0, nvr-client 프로젝트 없음.
- 자동 포함: src/common/zz_probe.cpp 를 잠시 만들고 nvrcli 를 빌드 → 다시 구성되며 컴파일됨. 지운 뒤 한 번 C1083(위 참고), 다음 빌드 정상.
- 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1`
  - 1회차: 경고 0, 307개 중 306 통과 · 1 실패 `MediaTicket.IssueVerifyRoundTripAndErrors`(apps/nvr-server/tests/media/media_server_test.cpp:449 — 티켓 마지막 글자를 바꿔도 base64 패딩 비트만 바뀌면 같은 바이트로 풀려 검증이 통과하는 무작위 의존 시험). 같은 exe 를 30번 돌려 2번 실패 — 이 카드와 무관한 기존 불안정 시험이고 서버 코드는 이 카드의 쓰기 범위 밖이라 고치지 않았다.
  - 2회차: 종료 코드 0, "100% tests passed, 0 tests failed out of 307".

## 남은 일
없음(이 카드 범위). 화면 · 연결 · 디코딩 등은 c2–c11.
