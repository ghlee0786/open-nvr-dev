# PLAN — c01 빌드 기반(작업 목록 O2 · O11 · O1 의 빌드 부분)

factory f-20261024-041346-92f1 의 카드 c01. 명세: `git show 46f7450:docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md`(O1 · O2 · O11),
PRD `git show 46f7450:docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md` 의 R21.1 · R21.3 · R21.5 · R22.5.
쓰기 소유: `cmake/**` · `CMakePresets.json` · `deps/ffmpeg.lock` · nvrstore · nvrcore 의 CMakeLists(모듈 · tests) · `tests/CMakeLists.txt` · `tests/build/**`.
루트 `CMakeLists.txt` 는 고치지 않는다(계약).

## 진행
- [x] `cmake/NvrOptions.cmake` — 옵션 5개(NVR_INSECURE_DEV OFF → 전역 `NVR_INSECURE_DEV=1` · NVR_TEST_HOOKS ON · NVR_ENABLE_SCALEOUT OFF · NVR_LOAD_TESTS OFF · NVR_FUZZ OFF) + `NVR_PRESET` 캐시 변수. `cmake/NvrDeps.cmake` 맨 앞에서 include(= project() 앞).
- [x] `cmake/NvrReleaseGuard.cmake` — `nvr_release_guard()`: NVR_INSECURE_DEV · NVR_TEST_HOOKS · NVR_ENABLE_SCALEOUT · NVR_BUILD_TESTS = OFF, KC_STRICT_INTEGRITY = ON. 어긋나거나 정의 안 됨 → FATAL_ERROR(어긋난 것 모두 나열). `NVR_PRESET=release` 일 때 NvrOptions 가 부른다.
- [x] `CMakePresets.json` — dev · release · fuzz(VS 17 2022 x64, `build/<프리셋>`, `NVR_DEPS=$env{NVR_DEPS}`), 빌드 · 시험 프리셋.
- [x] `cmake/NvrBuildInfo.cmake` + `nvr_buildinfo.h.in` + `nvr_version.rc.in` — INTERFACE 대상 `nvr_buildinfo`(헤더 `<빌드>/generated/nvr_buildinfo.h`: NVR_PRODUCT_NAME · NVR_PRODUCT_VERSION · NVR_BUILD_NUMBER · NVR_GIT_COMMIT(git, 없으면 unknown) · NVR_BUILD_TIME_UTC · NVR_BUILD_PRESET · NVR_PROTO_VERSION=1). 루트 처리 끝 `cmake_language(DEFER)` 로 모든 exe/dll 에 VERSIONINFO. `libs/nvrcore/CMakeLists.txt` 에서 include.
- [x] O11 — `cmake/NvrFFmpegLock.cmake` 의 `nvr_verify_ffmpeg_lock(lock dir)`, `nvr_import_ffmpeg()` 가 대상을 만들기 전에 부른다. `deps/ffmpeg.lock` 은 현재 `<nvr-deps>/ffmpeg` 의 DLL 5 + import lib 5 해시.
- [x] glob — `cmake/NvrGlob.cmake` 의 `nvr_glob_sources(<out> <dir>)`(kwk_dpapi WIN32 만 · kwk_systemd 비 WIN32 만 · kwk_test NVR_INSECURE_DEV 만) · `nvr_glob_tests(<name> LIBS …)`(*_test.cpp → <name>, *_load_test.cpp → NVR_LOAD_TESTS 일 때 `<base>_load_test` 라벨 load). nvrcore · nvrstore(+WIN32 crypt32) 와 그 tests 가 쓴다.
- [x] 루트 `tests/CMakeLists.txt` — smoke 시험 유지 + CMakeLists.txt 있는 하위 폴더 자동 add_subdirectory.
- [x] `tests/build/` — `build.release_guard`(cmake -P) · `build.ffmpeg_lock`(cmake -P) · `nvr_buildinfo_test`(매크로 존재 · 값 형식 · nvr-server.exe 와 자기 exe 의 VERSIONINFO = 헤더 값).
- [x] `scripts/check.ps1` 종료 코드 0 확인(아래 "검증").

## 검증(이 세션에서 돌린 것)
- `cmake -DNVR_SOURCE_DIR=<wt> -P tests/build/release_guard_test.cmake` → 12경우 모두 통과, 종료 0. 가드에서 NVR_BUILD_TESTS 검사를 일부러 망가뜨리면 4경우 실패 · 종료 1(시험이 실제로 잡는지 확인 후 되돌림).
- `cmake -DNVR_SOURCE_DIR=<wt> -DWORK_DIR=$TEMP/lockt -P tests/build/ffmpeg_lock_test.cmake` → 7항목 통과, 종료 0.
- 실제 lock 대조: `cmake -D_LOCK=deps/ffmpeg.lock -D_DIR=D:/workspace_cpp/nvr-deps/ffmpeg -P tests/build/ffmpeg_lock_test.cmake` → 종료 0.
- `cmake --preset release -B $TEMP/rel -DNVR_TEST_HOOKS=ON` → project() 전(컴파일러 탐색 전) FATAL_ERROR "NVR_TEST_HOOKS=OFF(현재 "ON")", 종료 1.
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → **종료 코드 0**, `100% tests passed, 0 tests failed out of 320`(비활성 2건 ProcessHelper.* 는 원래 Disabled). 새 시험 `BuildInfo.MacroValues` · `BuildInfo.ServerResourceVersionMatchesHeader` · `BuildInfo.OwnResourceVersionMatchesHeader` · `build.release_guard` · `build.ffmpeg_lock` 모두 통과, 기존 시험도 모두 통과.
- `cmake --preset release -B $TEMP/rel2`(강제 값 그대로) → 구성 성공, 헤더 `NVR_BUILD_PRESET "release"`, 리소스는 kcrypto · kcrypto_bench · kcrypto_cavp · kcrypto_integrity_gen · nvr-export · nvr-server(시험 대상 없음).
- 임시 프로젝트로 project() 앞 `add_compile_definitions(NVR_INSECURE_DEV=1)` 이 하위 디렉터리로 전파되는지 확인 → 전파됨.
- `check.ps1` 구성 단계: `build/check/generated/nvr_buildinfo.h` 생성(커밋 54d8e0a…, 프리셋 none), `generated/version/*.rc` 26개(모든 exe/dll).

## 새로 온 사람에게
- 옵션 · 가드는 project() 앞에서 돈다(루트 → `cmake/NvrDeps.cmake` → `NvrOptions.cmake`). 그래서 `NVR_BUILD_TESTS`(루트가 project() 뒤 정의)와 `KC_STRICT_INTEGRITY`(kcrypto 정의)는 프리셋이 주지 않으면 가드 시점에 정의돼 있지 않다 → 어긋남으로 본다(DECISIONS 2).
- `nvr_buildinfo` 는 nvrcore 처리 중에 생긴다. libs/kcrypto 는 그보다 먼저 돌므로 대상 이름으로만 링크한다(DECISIONS 3).
- VERSIONINFO: 대상이 이미 .rc 를 가지면 건너뛴다. 리소스에는 커밋 · 시각을 넣지 않는다(DECISIONS 4).
- 자식 cmake 의 오류 출력은 콘솔 코드 페이지(CP949)로 올 수 있어 시험은 ASCII 조각(옵션 이름 · 파일 이름)만 대조한다.
- 출시 산출물 문자열 검사(O2 완료 기준)는 c38 이 한다.

## 남은 일
- 없음(이 카드 범위). 출시 산출물 문자열 검사는 c38, `nvr-server --version` · `GET /system/version` · `kc_module_info` 의 버전 연결은 각 소유 카드(O1 코드 부분 · c03).
