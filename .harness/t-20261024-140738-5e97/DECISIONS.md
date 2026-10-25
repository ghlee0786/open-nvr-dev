# DECISIONS — c01 기반 정리

## 1. 영역 서비스를 부르는 라우트 파일(api/routes_*.cpp)을 어떻게 링크하나
- options: ① nvrsrv_api 가 영역(nvrsrv_*) 전부를 링크(정적 라이브러리 순환 — 영역들이 nvrsrv_api 를 링크한다) ② /system/health 처럼 다른 영역을 부르는 라우트는 server.cpp 에 남긴다 ③ RouteContext 에 함수 객체(std::function)를 두어 링크 의존을 끊는다
- chosen: ① — `apps/nvr-server/CMakeLists.txt` 가 모든 영역을 등록한 뒤 `target_link_libraries(nvrsrv_api PUBLIC <NVR_SERVER_MODULES - api>)`, `LINK_INTERFACE_MULTIPLICITY 4`
- why: 계약이 routes_system.cpp 에 health 를 두고 RouteContext 에 Recorder · StorageManager · ClockMonitor 같은 영역 서비스 포인터를 두라고 한다. 뒤 카드는 CMakeLists 를 고칠 수 없으므로(api/CMakeLists 는 아무 카드의 owns 도 아니다) 지금 모든 영역을 링크해 두어야 routes_*.cpp 가 어느 서비스든 부를 수 있다. CMake 는 정적 라이브러리 순환을 허용하고 링크 줄에서 되풀이해 푼다.
- effect: nvrsrv_api 를 링크하는 시험 실행 파일(api · cluster · ingest · media · onvif · playback 시험 등)이 영역 전부를 링크한다(링크 시간 조금 증가). 순환이 문제가 되면 `apps/nvr-server/CMakeLists.txt` 의 그 세 줄을 지우고 ② 나 ③ 으로 바꾼다.

## 2. 시험이 쓰는 옛 `registerCoreRoutes(ApiServer&, const CoreDeps&)` 를 어떻게 남기나
- options: ① CoreDeps 를 그대로 두고 RouteContext 를 만들어 프로세스 끝까지 보관 ② 시험(api_test.cpp)을 RouteContext 로 바꾼다(소유 밖 파일이라 못 한다) ③ 라우트가 RouteContext 를 값으로 복사해 붙잡게 한다
- chosen: ① — 정적 `std::deque<std::unique_ptr<RouteContext>>` 에 보관. `CoreDeps::cluster_nodes` 는 쓰지 않는다(노드 목록은 `RouteContext::cluster` 에서 얻는다 — 기존 호출부는 빈 값만 넘긴다)
- why: 계약은 등록 함수가 `RouteContext&` 를 받고, 등록 함수 안에서 만든 서비스를 포인터에 넣으면 다른 라우트가 보도록 하라고 한다 — 참조로 붙잡아야 한다. 옛 호출부는 그 수명을 맡지 않는다.
- effect: 시험 프로세스에서 ApiServer 하나에 RouteContext 하나(포인터 묶음)가 끝까지 남는다. 옛 어댑터를 지우는 카드가 CoreDeps 와 이 함수를 지우면 된다.

## 3. /me · /me/layout 을 어느 파일에 두나
- options: ① routes_auth.cpp ② routes_users.cpp
- chosen: ① (원래 authRoutes 안에 있었다)
- why: 계약의 파일 목록에 /me 가 없다. 로그인한 자기 세션에 관한 라우트라 인증 쪽에 두고, 원래 묶음을 바꾸지 않는다.
- effect: /me 를 고치는 카드는 routes_auth.cpp 를 owns 에 가져야 한다.

## 4. 시험 실행 파일 묶음 규칙(perf · load)
- options: ① 폴더의 *_test.cpp 를 모두 한 실행 파일로 ② *_perf_test.cpp 는 `<이름>_perf_test`(라벨 perf · RUN_SERIAL), *_load_test.cpp 는 NVR_LOAD_TESTS 일 때 `<이름>_load_test`(라벨 load)로 따로
- chosen: ②
- why: 기존 nvrsrv_media_perf_test · nvr_rtsp_perf_test 가 그렇게 따로 있고 라벨 perf 로 기본 검사에서 빠진다. 공통 규칙이 성능 단언은 perf, 대량 부하는 load 라벨에만 두라고 하는데 뒤 카드는 CMakeLists 를 고칠 수 없으니 파일 이름 규칙으로 정한다(cmake/NvrGlob.cmake 의 nvr_glob_tests 와 같은 규칙).
- effect: 대상 이름은 그대로다. 규칙은 `apps/nvr-server/CMakeLists.txt` 의 nvr_server_test 에 있다.

## 5. tests/fuzz/CMakeLists.txt 를 glob 으로 바꾸나
- options: ① 대상 폴더를 glob ② 그대로
- chosen: ② 그대로
- why: 퍼징 대상마다 링크 대상 · 계측할 소스 · 추가 씨앗 폴더가 달라 glob 으로 모을 수 없다. 이미 대상마다 `<대상>/fuzz.cpp` 규칙이다.
- effect: 새 퍼징 대상은 fuzz/CMakeLists.txt 에 한 줄을 더해야 한다(그 카드가 owns 에 가져야 한다).

## 6. 0001_base.sql 이 user_version 을 어떻게 다루나
- options: ① SQL 끝에 `PRAGMA user_version=1` ② migrate.cpp 가 따로 올린다 ③ user_version 을 더는 쓰지 않는다
- chosen: ① — 새 DB 도 user_version=1 이 된다
- why: 기존 시험(database_test)이 새 DB 의 user_version==1 을 본다. 옛 판 실행 파일이 새 DB 를 열어도 0001 을 다시 돌리지 않는다. 특별한 코드 분기 없이 파일 하나로 끝난다.
- effect: 0002 이후 파일은 user_version 을 건드리지 않는다. 번호 표(schema_migrations)가 유일한 기준이다.
