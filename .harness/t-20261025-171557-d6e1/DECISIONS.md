# 결정 기록 — t-20261025-171557-d6e1 (계약 5: 서버 카메라 검색 대상 설정)

## 1. 설정 파싱 · 설치판 거부를 어디서 하나
- options: (a) config.cpp 안에서 직접 읽기 · (b) onvif/discovery 에 `parseDiscoveryOptions(json onvif, const Edition&)` 를 두고 config.cpp 가 부름
- chosen: (b)
- why: config.cpp 는 `Edition::current()`(시험 빌드는 늘 개발 판)만 보므로 설치판 거부를 시험하려면 판을 인자로 받는 함수가 필요하다. 검색 옵션의 형식(`IPv4[:포트]`)을 아는 곳도 discovery 다(pattern: follow-recommended · reuse).
- effect: config.cpp 는 한 줄로 부른다. 나중에 config 쪽으로 옮기려면 함수만 옮기면 된다.

## 2. targets 값 형식
- options: (a) IPv4 리터럴 `[:포트]` · (b) 호스트 이름도 받기(DNS 조회)
- chosen: (a) — 포트를 빼면 3702, 1..65535, 그 밖은 형식 오류
- why: 개발 · 시험용(시뮬레이터 · 127.0.0.1)이라 이름 조회가 필요 없고, 시작 때 DNS 를 기다리지 않는다. 계약에 없는 기능을 만들지 않는다.
- effect: 호스트 이름이 필요해지면 `parseTarget`(discovery.cpp)에서 resolver 를 쓰면 된다.

## 3. 설치판에서 "쓰면" 의 범위
- options: (a) `onvif.discovery` 키가 있으면 값과 무관하게 거부 · (b) 기본값과 다른 값일 때만 거부
- chosen: (a)
- why: 설치판 설정에 개발용 키가 들어간 것 자체가 실수다 — 판 분리(R22.14)의 다른 거부(포트 · 경로)처럼 단순하게 막는다. `onvif` 의 다른 키는 건드리지 않는다.
- effect: (b) 로 바꾸려면 `parseDiscoveryOptions` 의 `!ed.isDev()` 검사를 파싱 뒤로 옮기면 된다.

## 4. "multicast=false 면 멀티캐스트를 보내지 않음" 을 어떻게 시험하나
- options: (a) 결과에 대상 장치만 나오는지로만 · (b) 그룹(239.255.255.250:3702)에 가입한 수신기로 discover 가 보낸 MessageID 가 그룹에 안 보이는지 확인 · (c) 멀티캐스트 주소를 바꾸는 시험용 옵션 추가
- chosen: (a) 와 (b) 를 함께. (b) 는 먼저 multicast=true 로 이 PC 에서 그룹 루프백 수신이 되는지 보고, 안 되는 환경(3702 를 같이 쓸 수 없음 · 멀티캐스트 경로 없음 — 예 일부 CI 컨테이너)이면 그 시험만 GTEST_SKIP
- why: MessageID 로 가리므로 다른 프로세스의 검색 Probe 와 섞이지 않는다. (c) 는 목표에 없는 옵션이다.
- effect: (a) 시험(`UnicastTargetOnlyWithoutMulticast`)은 어디서나 단언한다.

## 5. loadConfig 시험을 onvif 시험 실행 파일에서 어떻게 돌리나
- options: (a) helper 만 시험 · (b) `app/config.cpp` 를 nvrsrv_onvif_test 에 SOURCES 로 같이 묶어 loadConfig 까지 시험
- chosen: (b) — tests/onvif/CMakeLists.txt 에 `SOURCES ${NVR_SERVER_SRC_DIR}/app/config.cpp`, DEPS 에 nvrsrv_record
- why: 설정 파일 → Config::discovery 배선까지 실제로 확인한다(pattern: verify). app 은 실행 파일뿐이라 라이브러리가 없다.
- effect: config.cpp 의 의존이 늘면 이 줄의 DEPS 도 늘려야 한다.
