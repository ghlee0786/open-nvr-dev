# 결정 기록 — c1 클라이언트 빌드 골격 · 공용 타입 · 시험 기반

## 1. ResourceMetric::kind 의 기본값
- options: 계약 문구 그대로 `ResourceKind kind;`(초기화 없음) / `= ResourceKind::Cpu` 기본값
- chosen: `ResourceKind kind = ResourceKind::Cpu;`
- why: 계약의 다른 필드는 모두 기본값이 있고, 초기화 없는 enum 은 기본 생성 때 쓰레기 값이 된다. 집합 초기화 `ResourceMetric{kind, …}` 는 그대로 된다.
- effect: 기본 생성한 지표가 CPU 로 보인다. 바꾸려면 resource_types.h 한 줄.

## 2. toBytes 가 잘못된 UTF-8 을 만났을 때
- options: nlohmann 기본(예외 type_error.316) / `error_handler_t::replace`(U+FFFD 로 바꿈)
- chosen: replace
- why: 계약상 toBytes 는 예외를 말하지 않고, 저장 · 요청 경로(레이아웃 저장 등)가 문자열 하나 때문에 예외로 끊기는 것보다 낫다.
- effect: 깨진 바이트는 � 로 저장된다. json_util.cpp 의 dump 인자 하나로 바꿀 수 있다.

## 3. 시험 main 의 앱 이름
- options: 실행 파일과 같은 "nvr-client" / 시험 전용 "nvr-client-test"
- chosen: 조직 "nvr-client" · 앱 "nvr-client-test"
- why: 시험이 NVR_CLIENT_DATA_DIR 없이 appDataDir() 를 불러도 사용자의 실제 데이터 폴더(%LOCALAPPDATA%/nvr-client/nvr-client)를 건드리지 않는다.
- effect: 시험의 QStandardPaths 경로가 …/nvr-client/nvr-client-test 가 된다. qt_gtest_main.cpp 한 줄.

## 4. "CMAKE_PREFIX_PATH 비움" 으로는 Qt 를 숨길 수 없음 — 건너뜀 확인 방법
- options: -DCMAKE_PREFIX_PATH= / -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON / -DNVR_BUILD_CLIENT=OFF
- chosen: -DCMAKE_DISABLE_FIND_PACKAGE_Qt6=ON 과 -DNVR_BUILD_CLIENT=OFF 로 확인
- why: cmake/NvrDeps.cmake 가 NVR_DEPS 의 Qt 폴더를 CMAKE_PREFIX_PATH 에 늘 덧붙이므로(list(APPEND)) 명령줄에서 비워도 Qt 가 찾아진다. find_package 실패를 그대로 흉내 내는 것은 CMAKE_DISABLE_FIND_PACKAGE_Qt6 이다.
- effect: 없음(확인 방법만). Qt 가 없는 PC(NVR_DEPS 에 Qt 폴더 없음)에서는 같은 경로로 건너뛴다.
