# 빌드 옵션 · 기능 플래그(PRD R21.5 · R17.4). cmake/NvrDeps.cmake 가 project() 앞에서 include 한다 —
# release 프리셋 검사가 컴파일러 탐색 · vcpkg 설치보다 먼저 멈추게 하려는 것이다.
# KC_STRICT_INTEGRITY 는 libs/kcrypto 가 정의한다(Release 구성에서 켠다).
include_guard(GLOBAL)

option(NVR_INSECURE_DEV "평문 수신(7080) · suite 0 쓰기 · 시험용 패스프레이즈 · fsync_policy=none 을 컴파일한다(개발 전용)" OFF)
option(NVR_TEST_HOOKS "시험 훅(kcrypto_testhooks 등)을 만든다 — 시험 대상만 쓰고 전역 define 은 없다" ON)
option(NVR_ENABLE_SCALEOUT "확장형 역할(중계 · 보관 · /api/v1/nodes/* · 디렉터리)을 컴파일한다" OFF)
option(NVR_LOAD_TESTS "부하 시험(*_load_test.cpp, 라벨 load)을 만든다" OFF)
option(NVR_FUZZ "퍼징 대상을 만든다" OFF)
set(NVR_PRESET "none" CACHE STRING "구성에 쓴 CMakePresets.json 프리셋 이름(nvr_buildinfo.h 의 NVR_BUILD_PRESET)")

if(NVR_INSECURE_DEV)
  add_compile_definitions(NVR_INSECURE_DEV=1)
endif()

# 출시 빌드의 유일한 경로는 release 프리셋이다. 프리셋 값을 -D 로 덮어쓰면 여기서 멈춘다.
include(${CMAKE_CURRENT_LIST_DIR}/NvrReleaseGuard.cmake)
if(NVR_PRESET STREQUAL "release")
  nvr_release_guard()
endif()
