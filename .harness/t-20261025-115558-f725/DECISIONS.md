# DECISIONS — c02 O22 설치판 · Dev 판 분리(nvr::Edition)

앞선 시도(커밋 `afe164f`, 되돌림 `5d31a11`)는 코드 문제가 아니라 그때 흔들리던 시험(c01 이 고침) 때문에 되돌려졌다.
그 시도의 결정(판 검사 함수 분리 · 거부 함수 모양 · 우선순위 · 첫 실행 자체 서명 등)을 그대로 이어받고, 이번 계약 ·
소유 경로에 맞춰 달라진 곳만 아래에 적는다.

## 1. 계약의 API 모양과 앞선 시도의 API 가 다를 때
- options: ① 계약(`Edition::current()` · `uint16_t` 포트 · `defaultPorts()` · `defaultConfigPath()` · `logDir()` · `updatesEnabled()`)만 ② 앞선 시도 그대로(`nvr::edition()` · `int` 포트 · `ports()`) ③ 계약 + 앞선 시도의 추가 함수(거부 검사 · 인스턴스 이름 · 단일 실행 이름)
- chosen: ③ — 계약 이름은 모두 계약대로, 계약에 없는 것만 더함(`rejectPort` · `rejectPortBase` · `rejectDataDir` · `rejectServiceName` · `rejectInstance` · `rejectOption` · `singleInstanceName` · `appUserModelId` · `portBase` · `logDirFor` · 판을 지정하는 생성자)
- why: 계약을 쓰는 다른 카드(O12 · O13 서비스 등록 등)가 그대로 컴파일되어야 하고, 교차 거부 · 표 시험 · 클라이언트 판 분리(다른 factory)는 거부 함수와 PRD R22.14 표의 이름을 필요로 한다. (pattern: reuse · follow-recommended)
- effect: `libs/nvrcore/include/nvrcore/edition.h`. `logDir()` 은 기본 데이터 폴더 기준, 실제 데이터 폴더 기준은 `logDirFor(data_dir)`.

## 2. 판 정의를 어디로 넘기나
- options: ① 앞선 시도처럼 전역 `add_compile_definitions` ② nvrcore 대상에만(`libs/nvrcore/CMakeLists.txt`, 이번에는 소유 경로)
- chosen: ② — `NVR_EDITION_DEV=1` 은 PUBLIC(링크하는 시험이 판을 볼 수 있게), 저장소 경로 `NVR_DEV_ROOT` 는 PRIVATE
- why: 저장소 경로는 `Edition` 만 쓰면 된다. 다른 코드는 매크로 대신 `Edition::current()` 를 보게 한다.
- effect: 바꾸려면 `libs/nvrcore/CMakeLists.txt` 의 `target_compile_definitions` 한 줄.

## 3. 판 시험을 어디에 두나
- options: ① 앞선 시도처럼 `cmake/tests` + `NvrBuildInfo.cmake` 에서 add_test, 서버 교차 거부는 `apps/nvr-server/tests/integration` ② `tests/edition/`(새 폴더 — `tests/CMakeLists.txt` 가 자동으로 넣는다)
- chosen: ② — `build.edition_guard`(cmake -P) · `nvr_edition_static_test`(정적 검사) · `nvr_edition_server_test`(nvr-server 를 띄워 교차 거부 · 자체 서명). 표 · 거부 규칙 단위 시험은 `libs/nvrcore/tests/edition_test.cpp`
- why: 목표가 정적 검사를 `tests/edition/` 에 두라고 했고, `apps/nvr-server/tests/**` 는 이번 소유 경로 밖이다. (pattern: reuse — tests/build 의 cmake -P 방식 그대로)
- effect: 서버 시험은 `nvr_test_support`(apps/nvr-server/tests/support)를 링크한다 — 그 대상이 없으면(테스트 빌드 끔) 만들지 않는다.

## 4. 정적 검사의 범위
- options: ① 이 카드가 고친 파일만 ② 서버 · nvr-export · `libs/*`(src · include) 전체, 주석 제외 ③ 저장소 전체(클라이언트 · 시험 · 설치 관리자 포함)
- chosen: ② — 금지어: `OpenNVR`/`open-nvr`(대소문자 무시) · 7443 · 7081 · 7444 · 7080 · 17443 · 17081 · 17444 · 17080. 주석은 빼고 문자열 리터럴은 본다. `edition.h` · `edition.cpp` 만 예외
- why: PRD R22.14 "다른 코드에 OpenNVR 이름 · 포트 숫자를 직접 쓰지 않는다". 클라이언트(`apps/nvr-client` — 아직 `OpenNVR` 상수가 있다)는 다른 factory 의 판 분리 몫이라 지금 넣으면 깨진다. 시험 코드는 다른 판 값을 일부러 쓴다. 주석(예: `endpoint_routes.h` 의 `"tls://<자기 주소>:7081"` 설명)은 값이 아니다. 7000 · 17000 은 시간(ms) 등 다른 뜻으로도 흔해 넣지 않았다. (pattern: broad — 다만 남의 작업을 깨지 않는 선)
- effect: 다른 카드가 서버 · 라이브러리 코드에 `"OpenNVR"` 나 기본 포트 숫자를 쓰면 이 시험이 막는다 — `Edition` 에서 꺼내야 한다. 클라이언트를 넣으려면 `tests/edition/edition_static_test.cpp` 의 폴더 목록에 `apps/nvr-client/src` 를 더한다.

## 5. e2e 프리셋
- options: ① 지금 e2e 프리셋을 새로 만듦 ② base 프리셋에 `NVR_EDITION=dev` 를 두고 release 만 installed 로 덮어씀(e2e 프리셋이 생기면 base 를 물려받아 저절로 dev)
- chosen: ②
- why: e2e 프리셋은 E2E 드라이버 카드(R24)의 몫이고, 그 옵션(드라이버 대상 등)을 이 카드가 지어내지 않는다. `build.edition_guard` 가 "release 는 installed, 나머지 숨김 아닌 프리셋은 모두 dev" 를 상속까지 따라가 확인하므로 e2e 프리셋이 dev 가 아니면 그때 막힌다.
- effect: `CMakePresets.json`.

## 6. 개발 판이 거부하는 설치판 폴더의 범위
- options: ① 서버 데이터 · 프로그램 폴더만(앞선 시도) ② ①+ 설치판 클라이언트 사용자 폴더(`%APPDATA%\OpenNVR` · `%LOCALAPPDATA%\OpenNVR` · `~/.config/OpenNVR` · `~/.local/state/OpenNVR`)
- chosen: ②
- why: PRD R22.12 표의 설치판 데이터 위치 전부. 개발 판 사용자 폴더 `OpenNVR-Dev` 는 경로 구분자까지 맞춰 비교하므로 걸리지 않는다(단위 시험으로 확인).
- effect: `libs/nvrcore/src/edition.cpp` 의 `installedRoots()`.

## 7. 소유 경로 밖에서 바뀌어야 할 것(이 카드는 고치지 않음)
- `apps/nvr-server/tests/integration/server_env.cpp`: `peer_port` 를 설정에 적지 않아 개발 판 기본값(17444)이 된다. 지금 서버는 노드 간 포트를 열지 않아 문제가 없지만, 이중화 카드(H1~)가 7444/17444 리스너를 열면 함께 도는 시험 서버끼리 겹친다 → 그 카드가 `{"peer_port", nvr::test::allocatePort()}` 를 더해야 한다.
- `apps/nvr-server/src/media/endpoint_routes.h:14` 주석의 `7081` 은 설치판 값 설명일 뿐이라 그대로 둔다.
- 설치 관리자(`installer/server/open-nvr-server.iss`)는 서비스 이름 `nvr-server` · `%ProgramData%\OpenNVR\Server` 를 자기 상수로 가진다 — Edition 의 값과 같다(단위 시험 `Edition.InstalledTable` 이 그 값을 못 박는다).
