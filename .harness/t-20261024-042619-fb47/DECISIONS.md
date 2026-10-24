# 결정 기록 — c01 빌드 기반(O1 빌드 부분 · O2 · O11)

## 1. CMake 가 "release 프리셋으로 구성 중" 임을 아는 방법
- options: ① 캐시 변수 `NVR_PRESET`(프리셋마다 dev · release · fuzz, 기본 `none`) ② 바이너리 폴더 이름(`build/release`)으로 추정 ③ 옵션 값만 보고 판정(프리셋 구분 없음)
- chosen: ① — 앞선 작업(t-20261024-020140-6a6c · t-20261024-025814-7803)과 같은 결정. 값은 `nvr_buildinfo.h` 의 `NVR_BUILD_PRESET` 에도 들어간다.
- why: ②는 `-B` 로 깨지고, ③은 dev 구성까지 막는다. 계약이 "release 는 강제, 어긋나면 FATAL_ERROR" 이므로 release 일 때만 검사한다.
- effect: `cmake --preset release -DNVR_TEST_HOOKS=ON` → project() 전에 FATAL_ERROR. 다른 이름이 필요하면 `cmake/NvrOptions.cmake` 의 `NVR_PRESET` 만 바꾸면 된다.

## 2. 가드에서 "정의되지 않은" 값의 취급
- options: ① 어긋남으로 본다 ② 기본값으로 본다
- chosen: ① — `NVR_BUILD_TESTS`(루트가 project() 뒤에 정의, 기본 ON) · `KC_STRICT_INTEGRITY`(kcrypto 가 정의, 기본 OFF)는 가드가 도는 시점(project() 앞)에 프리셋이 주지 않으면 정의돼 있지 않다.
- why: 정의되지 않으면 나중에 각 CMakeLists 의 기본값이 쓰이는데, 그 값이 강제 값과 같다는 보장이 없다. 프리셋이 늘 명시하므로 정상 경로에 영향이 없다.
- effect: release 프리셋에서 강제 변수를 지우면 구성이 멈춘다. `cmake/NvrReleaseGuard.cmake` 의 `NOT DEFINED` 분기로 바꿀 수 있다.

## 3. nvr_buildinfo 정의 위치
- options: ① `libs/nvrcore/CMakeLists.txt` 에서 `cmake/NvrBuildInfo.cmake` include ② NvrDeps.cmake(project() 앞)에서 정의 ③ 루트 끝 지연 호출에서 정의
- chosen: ① (카드 goal 이 허용한 방법)
- why: 헤더에 제품 버전(project() 의 VERSION)이 필요해 project() 앞(②)은 안 되고, ③은 모듈이 `if(TARGET nvr_buildinfo)` 를 쓸 수 없다. 루트를 고치지 않고 project() 뒤 가장 먼저 도는 공용 모듈이 nvrcore 다.
- effect: libs 는 이름순이라 `libs/kcrypto` 가 nvrcore 보다 먼저 돈다 — kcrypto(c03)는 `target_link_libraries(... nvr_buildinfo)` 처럼 **대상 이름으로만** 링크해야 한다(생성 단계에서 풀린다). `if(TARGET nvr_buildinfo)` 는 kcrypto 안에서는 거짓이다.

## 4. VERSIONINFO 를 붙이는 대상과 내용
- options: ① 출시 구성요소만(nvr-server · nvr-export · kcrypto …) ② 모든 exe/dll(시험 · 도구 포함) — .rc 를 이미 가진 대상은 건너뜀
- chosen: ② (계약 문구 "모든 exe/dll") — 루트 끝 `cmake_language(DEFER)` 로 전체 대상을 훑는다.
- why: 새 대상이 저절로 리소스를 받고 목록 관리가 없다. 리소스에는 제품명 · 제품 버전 · 빌드 번호 · 파일 이름만 넣고 커밋 · 빌드 시각은 넣지 않았다(넣으면 커밋 · 재구성마다 모든 exe/dll 이 다시 링크된다). 커밋 · 시각은 헤더에만 있다.
- effect: 대상이 자기 .rc 를 가지면 자동 리소스를 건너뛴다(예: 클라이언트가 아이콘 · 자체 VERSIONINFO 를 두면). 범위를 줄이려면 `_nvr_attach_version_resources` 에서 거르면 된다.

## 5. NVR_BUILD_NUMBER 의 형식
- options: ① 정수(0~65535, 캐시 변수, 표시는 `b%04d`) ② 문자열 `"b0001"`
- chosen: ① — VERSIONINFO 네 번째 칸(16비트)에 그대로 들어가고, 표시 형식은 쓰는 쪽이 정한다.
- effect: CI 는 `-DNVR_BUILD_NUMBER=<n>` 으로 준다. 범위 밖이면 구성 실패.

## 6. fuzz 프리셋 내용
- options: ① `NVR_FUZZ=ON` 만 ② 전역 `/fsanitize=address /fsanitize=fuzzer` 플래그까지
- chosen: ① — 퍼징 대상 · 플래그는 O16 카드 소관이다(이 PC 의 MSVC libFuzzer 는 대상별로 붙이는 편이 다른 대상 빌드를 깨지 않는다).
- effect: O16 이 `if(NVR_FUZZ)` 안에서 퍼징 대상을 만들고 대상별 플래그를 준다. 전역 플래그가 필요하면 프리셋 `cacheVariables` 에 더한다.

## 7. dev 프리셋의 NVR_INSECURE_DEV
- options: ① OFF(= check.ps1 기본 구성) ② ON(평문 개발 편의)
- chosen: ① — 앞선 작업의 결정 유지. 계약: "check.ps1 의 기본 구성은 운영 경로 그대로 시험".
- effect: 평문이 필요한 개발자는 `cmake --preset dev -DNVR_INSECURE_DEV=ON`.

## 8. kwk_test.cpp 예외의 범위
- options: ① `src/` 의 소스 glob 에만 적용 ② `tests/` 의 시험 glob 에도 적용
- chosen: ① — 작업 목록 S3 에서 `kwk_test.cpp` 는 `src/` 의 시험용 KWK 공급자(`NVR_INSECURE_DEV`)이고, 시험은 `tests/keys_test.cpp` 다.
- effect: 도우미는 `cmake/NvrGlob.cmake` 의 `nvr_glob_sources` · `nvr_glob_tests`. 다른 모듈도 쓸 수 있다.

## 9. deps/ffmpeg.lock 의 대상 파일과 형식
- options: ① 링크 · 실행에 쓰는 DLL 5개 + import lib 5개 ② FFmpeg 폴더 전체(헤더 · exe 포함)
- chosen: ① — `nvr_import_ffmpeg()` 가 노출하는 것과 같다. 형식은 `<sha256> <상대 경로>` 줄 + `#` 주석(버전 · 받은 아카이브 해시 · configure 옵션 위치).
- why: PRD R22.5 는 내려받기 주소도 적으라고 하나 nvr-deps 를 만들 때 주소가 남지 않았다 — lock 에 "기록 없음" 으로 적었다.
- effect: FFmpeg 를 바꾸면 lock 을 같은 커밋에서 고친다. 해시 불일치 → `nvr_import_ffmpeg()` 를 부르는 구성(nvr-export)이 FATAL_ERROR.
