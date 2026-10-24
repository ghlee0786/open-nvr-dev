# DECISIONS — O22 서버 · nvr-export · 빌드

## 1. 판 검사를 기존 release 가드에 넣을지, 따로 둘지
- options: ① `nvr_release_guard` 의 강제 목록에 `NVR_EDITION installed` 추가 ② 새 `cmake/NvrEdition.cmake` 의 `nvr_edition_guard()`
- chosen: ②
- why: ① 은 `tests/build/release_guard_test.cmake`(이 작업 범위 밖)의 "강제 값이 모두 맞으면 통과" 경우가 `NVR_EDITION` 을 주지 않아 깨진다. ② 는 release 프리셋의 installed 강제와 "평문 · 시험 훅은 dev 만" 을 한 함수에서 본다.
- effect: release 프리셋 + `NVR_EDITION=dev` 는 `nvr_edition_guard` 가 멈춘다. 나중에 release_guard_test 를 고칠 수 있는 카드가 두 가드를 합쳐도 된다.

## 2. 판 가드 시험을 어디에 두고 어떻게 ctest 에 등록하나
- options: ① `tests/build/`(범위 밖) ② `cmake/tests/edition_guard_test.cmake` + `cmake/NvrBuildInfo.cmake` 에서 `add_test(build.edition_guard)` ③ gtest 안에서 cmake 실행
- chosen: ②
- why: 소유 범위(cmake/**) 안에서 다른 CMakeLists 를 고치지 않고 등록할 수 있는 곳이 project() 뒤 처음 도는 공용 cmake 파일(NvrBuildInfo.cmake, libs/nvrcore 범위)뿐이다. 스크립트는 `cmake -P` 로 가드 함수 7경우 + (Windows) 실제 `cmake --preset release -DNVR_EDITION=dev` · `-DNVR_INSECURE_DEV=ON` 구성 실패 2경우를 본다.
- effect: 시험 파일을 tests/build 로 옮기려면 `tests/build/CMakeLists.txt` 에 add_test 를 옮기고 NvrBuildInfo.cmake 의 블록을 지우면 된다.

## 3. 빌드 판과 저장소 경로를 코드에 넣는 방법
- options: ① 전역 `add_compile_definitions(NVR_EDITION_DEV=1 NVR_DEV_ROOT="<저장소>")`(dev 일 때만) ② nvr_buildinfo.h ③ nvrcore 대상에만 정의(범위 밖 CMakeLists 수정 필요)
- chosen: ①
- why: nvrcore 는 nvr_buildinfo 를 링크하지 않고 libs/nvrcore/CMakeLists.txt 는 범위 밖이다. 기존 `NVR_INSECURE_DEV` 와 같은 방식이다. 설치판 바이너리에는 저장소 경로가 들어가지 않는다.
- effect: 정의는 `cmake/NvrOptions.cmake` 에 있다.

## 4. NVR_EDITION 을 어느 프리셋에 쓰나(e2e 프리셋이 아직 없다)
- options: ① dev · fuzz 에 각각 ② base 에 dev, release 만 installed 로 덮어씀
- chosen: ②
- why: e2e 프리셋(2단계 카드)이 생기면 base 를 물려받아 저절로 dev 가 된다. 프리셋 없이 구성하는 check.ps1 은 캐시 기본값 dev 를 쓴다.
- effect: `NVR_TEST_HOOKS` 의 기본값도 판을 따른다(dev=ON, installed=OFF) — installed 로만 바꿔 구성해도 바로 멈추지 않게.

## 5. "설치판 포트" · "개발 판 데이터 경로" 의 범위
- options: 포트 — ① 설치판 기본 포트(7443 · 7081 · 7444)만 ② 7000~7999 전체 / 경로 — 설치판 바이너리가 저장소 위치를 모르므로 ① `OpenNVR-Dev` 이름만 ② 그것 + 이어진 `data/dev` 두 이름
- chosen: 포트 ①, 경로 ②
- why: 설치판 포트는 설치 때 정한 설정 값이고 기본값만이 판이 아는 값이다(시험 · 개발자가 쓰는 임의 포트를 막지 않는다). 개발 판 데이터 기본 위치는 `<저장소>/data/dev/<인스턴스>` 와 사용자 폴더 `OpenNVR-Dev` 두 곳이라 둘 다 알아본다. 개발 판이 거부하는 설치판 경로는 `%ProgramData%\OpenNVR` · `%ProgramFiles%\OpenNVR`(Linux `/etc/opennvr` · `/var/lib/opennvr` · `/var/log/opennvr` · `/opt/open-nvr`) 아래 전부.
- effect: `libs/nvrcore/src/edition.cpp` 의 `rejectPort` · `looksLikeDevData` · `installedRoots` 만 바꾸면 된다.

## 6. 거부 검사 함수의 모양(c15 가 쓴다)
- options: ① bool ② 예외 ③ `std::optional<std::string>`(거부 사유)
- chosen: ③ — `rejectPort` · `rejectPortBase` · `rejectDataDir` · `rejectServiceName` · `rejectInstance` · `rejectOption`
- why: 호출하는 쪽(서버 main · config, nvr-export, 서비스 등록)이 각자 종료 코드 · 로그 방식을 고르고 사유 문장은 한 곳에서 낸다. `--install-service` 거부는 `rejectOption("--install-service")` 로 본다(서버 main 이 모든 인자에 먼저 부른다 — c15 가 인자를 더해도 그대로 거부된다).
- effect: 거부된 실행 인자는 종료 코드 2, 설정 값 거부는 `server.config_failed` 로그 + 종료 코드 1.

## 7. 개발 판의 기본 설정 파일 · 기본 인스턴스 · 실행 인자 우선순위
- options: 설정 파일 없이 실행하면 ① 오류 ② 저장소의 `apps/nvr-server/config/nvr-server.dev.json`(저장소 밖이면 설정 파일 없이 기본값)
- chosen: ②. 기본 인스턴스 이름은 `default`. 우선순위는 실행 인자 > 설정 파일 > 판 기본값(`--port-base` 는 설정 파일의 포트 셋을 모두 덮는다).
- why: 개발 판은 빌드 폴더에서 바로 돌린다. 설정 파일에 data_dir · 포트를 적지 않아야 `--instance` · `--port-base` 로 노드 여럿을 띄울 수 있다. 설치판은 설정 파일 기본 경로(`%ProgramData%\OpenNVR\Server\nvr-server.json` · `/etc/opennvr/nvr-server.json`)를 쓴다 — 설치 관리자가 `--config` 없이 부르는 명령(`--install-service` 등)에 맞다.
- effect: `loadConfig` 는 `data_dir` 가 없어도 오류가 아니다(판 기본값). 설정 파일에 `data_dir` 를 쓰면 `--instance` 보다 앞선다.

## 8. nvr-export 의 `--data-dir`
- options: ① 설치판도 서버처럼 `--data-dir` 거부 ② 받되 다른 판 폴더는 거부, 없으면 판의 서버 데이터 폴더
- chosen: ②
- why: nvr-export 는 백업 사본 등 다른 폴더의 키로도 열어야 하고, "설치판은 --config 만" 은 서버 실행 규칙이다. `--instance` 는 개발 판만 받는다.
- effect: `apps/nvr-export/src/main.cpp` 의 `parseArgs`.

## 9. 개발 판 첫 실행 자체 서명 인증서를 어디서 만드나
- options: ① server.cpp(범위 밖) ② main.cpp 에서 `runCertCommand(cfg, passphrase, CertCommand{})`
- chosen: ②
- why: 이미 있는 `--gen-cert` 경로를 그대로 쓴다. `<data_dir>/tls/active.pem`(CertStore 의 활성 인증서 파일)이 없을 때만, TLS 를 켠 개발 판에서만 만든다.
- effect: 로그 이벤트 `server.dev_self_signed`.
