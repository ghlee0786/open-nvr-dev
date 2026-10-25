# PLAN — c02 O22 설치판 · Dev 판 분리(nvr::Edition)

factory f-20261025-105715-5b12 의 카드 c02. 명세: PRD R22.14(설치판 · Dev 판 분리), 작업 목록 O22.
앞선 시도: 커밋 `afe164f`(factory f-20261024-135341-e663 c10) — 코드는 통과했으나 당시 흔들리던 시험(c01 이 고침) 때문에
`5d31a11` 로 되돌려졌다. 이번 작업은 그 변경을 이번 계약(`Edition::current()` · `uint16_t` 포트 등)과 소유 경로에 맞게 다시 넣은 것이다.

## 목표
- `nvr::Edition`(libs/nvrcore) 하나에서 이름 · 경로 · 포트 기본값을 낸다. `NVR_EDITION`(dev|installed) 빌드 옵션.
- 서버 · nvr-export 의 기본값을 Edition 에서만 꺼내고, 실행 인자 `--config` · `--data-dir` · `--instance` · `--port-base` 와 교차 거부.
- 시험: 표 · 교차 거부 단위 시험, 정적 검사, 구성 실패 시험, 공존 시험 골격. `scripts/check.ps1` 종료 코드 0.

## 진행
- [x] `libs/nvrcore/include/nvrcore/edition.h` · `src/edition.cpp` — 계약 API + 거부 검사 함수
- [x] `libs/nvrcore/CMakeLists.txt` — dev 판이면 nvrcore 에 `NVR_EDITION_DEV=1`(PUBLIC) · `NVR_DEV_ROOT`(PRIVATE, 저장소 경로)
- [x] `cmake/NvrOptions.cmake` — `NVR_EDITION` 캐시 변수(기본 dev), `NVR_TEST_HOOKS` 기본값이 판을 따름, `nvr_edition_guard()` 호출
- [x] `cmake/NvrEdition.cmake` — `nvr_edition_guard()`: 값 검사 · release 프리셋은 installed · 평문/시험 훅은 dev 만(FATAL_ERROR)
- [x] `CMakePresets.json` — base 에 `NVR_EDITION=dev`, release 에 `installed`
- [x] `apps/nvr-server/src/app/config.{h,cpp}` — `ConfigOverrides`, 기본 포트 · 데이터 · 로그 폴더를 Edition 에서, 다른 판 경로 · 포트 거부
- [x] `apps/nvr-server/src/app/main.cpp` — `--data-dir` · `--instance` · `--port-base`, `rejectOption` 으로 다른 판 인자 거부(종료 코드 2), `--config` 없으면 판의 기본 설정 파일, 개발 판 첫 실행 자체 서명 인증서(`server.dev_self_signed`)
- [x] `apps/nvr-server/config/nvr-server.dev.json` — 개발 판 기본 설정(데이터 · 포트는 일부러 없음)
- [x] `apps/nvr-export/src/main.cpp` — `--data-dir` 없으면 판의 데이터 폴더, `--instance`(개발 판만), 다른 판 폴더 거부 + 시험 1개
- [x] `libs/nvrcore/tests/edition_test.cpp` — 두 판의 표(PRD R22.14) · 저장소 밖 개발 판 · 교차 거부 · 빌드 판
- [x] `tests/edition/` — `build.edition_guard`(cmake -P: 가드 7경우 + 프리셋 값 + 실제 `--preset release -D…` 구성 실패 2경우) · `nvr_edition_static_test`(정적 검사) · `nvr_edition_server_test`(서버 교차 거부 · `--port-base` 기동 · 자체 서명)
- [x] `scripts/coexist-test.ps1` · `.sh` — 골격(설치판 없으면 "건너뜀" 보고 · 종료 코드 0)
- [~] 전체 `scripts/check.ps1` — 이 카드 시험은 모두 통과, 이전부터 있던 클라이언트 E2E 실패 1개로 종료 코드 8(아래 "검증")

## 판 기본값(PRD R22.14 — `Edition.InstalledTable` · `Edition.DevTable` 이 못 박음)
| 항목 | 설치판 | 개발 판 |
|---|---|---|
| 포트(base) | 7000 → 7443 · 7081 · 7444 · 평문 없음(0) | 17000 → 17443 · 17081 · 17444 · 평문 17080 |
| 서버 데이터 | `%ProgramData%\OpenNVR\Server` · `/var/lib/opennvr` | `<저장소>/data/dev/<인스턴스>`(저장소 밖이면 `%LOCALAPPDATA%\OpenNVR-Dev\<인스턴스>` · `~/.local/share/OpenNVR-Dev/<인스턴스>`) |
| 설정 파일 | `<데이터>\nvr-server.json` · `/etc/opennvr/nvr-server.json` | `<저장소>/apps/nvr-server/config/nvr-server.dev.json`(저장소 밖이면 없음) |
| 로그 | `<데이터>\logs` · `/var/log/opennvr` | `<데이터>/logs` |
| 서비스 | `nvr-server` | 없음(`--install-service` 거부) |
| 레지스트리 | `HKLM\SOFTWARE\OpenNVR` | `HKCU\Software\OpenNVR-Dev` |
| 단일 실행 · AUMID | `Local\OpenNVR.Client` · `OpenNVR.Client` | `Local\OpenNVR-Dev.Client.<인스턴스>` · `OpenNVR.Dev.Client.<인스턴스>` |
| 창 제목 · 업데이트 | "" · 켬(정책대로) | " [DEV]" · 끔 |

우선순위: 실행 인자 > 설정 파일 > 판 기본값. `--port-base` 는 설정 파일의 포트 셋을 모두 덮는다.
거부: 설치판은 `--data-dir` · `--instance` · `--port-base`(종료 코드 2), 17000~17999 포트, 개발 판 데이터 경로(`OpenNVR-Dev` 또는 `data/dev` 가 들어간 경로)를 거부.
개발 판은 `--install-service` · `--uninstall-service`(종료 코드 2), 설치판 기본 포트(7443 · 7081 · 7444), 설치판 폴더(서버 · 클라이언트 데이터 · 프로그램 폴더) 아래, 서비스 이름 `nvr-server` 를 거부. 설정 값 거부는 `server.config_failed` 로그 + 종료 코드 1.

## 검증(이 세션에서 돌린 명령과 결과)
- 구성: VS 2026 이 설치된 PC 라 `cmake --fresh -S . -B build/check -G "Visual Studio 18 2026" -A x64 -DNVR_DEPS=C:\workspace_cpp\nvr-deps` → 성공. (처음에 VS 2022 생성기로 잘못 구성해 `--fresh` 로 다시 만들었다. check.ps1 은 생성기를 스스로 고른다.)
- 빌드: `cmake --build build/check --config Release --target nvrcore_test nvr-server nvr-export nvr_export_test nvr_edition_static_test nvr_edition_server_test` → 성공(경고는 기존 C4996 등뿐).
- `nvrcore_test --gtest_filter=Edition*` → 5/5 통과.
- `nvr_edition_static_test` → 2/2 통과.
- `nvr_edition_server_test` → 2 통과 · 1 건너뜀(설치판 빌드 전용 `InstalledServerAcceptsOnlyConfig`).
- `ctest -R "build\.edition_guard|ExportTest|build\.release_guard"` → 13/13 통과. `build.edition_guard -V` 로 12개 경우(가드 7 · 프리셋 3 · 실제 release 구성 실패 2) 모두 "통과" 확인.
- `scripts/coexist-test.ps1` · `bash scripts/coexist-test.sh` → 둘 다 "건너뜀: 설치판이 없다…" · 종료 코드 0.
- 전체 `scripts/check.ps1`(NVR_BUILD_JOBS=8): 빌드 성공, ctest **746개 중 745개 통과 · 종료 코드 8**.
  - 실패 1개: `RealServer.LoginLayoutAndLiveVideoFromServerProcess`(`apps/nvr-client/tests/e2e/real_server_test.cpp:95`, 탭 t4 대기 90초 초과, `state=0 tabs=0`).
  - `ctest -R "RealServer\." --repeat until-fail:2` 로 따로 돌려도 같은 자리에서 실패(결정적).
  - 이전부터 있던 실패다: 시작점 c01 의 커밋(`9d557dd`) 보고에 같은 시험이 "따로 돌려도 매번 실패" 로 적혀 있고, t-20261025-103340 · t-20261025-104457 이 같은 실패를 다뤘다. 이 시험이 띄우는 서버는 `server_env` 설정(data_dir · 포트를 모두 적음)으로 정상 기동하고 REST 로그인도 된다 — 실패는 클라이언트(AppController) 로그인 쪽이며, 클라이언트 코드는 판 정의(`NVR_EDITION_DEV` 등)를 쓰지 않는다.
  - apps/nvr-client 는 이 카드 범위 밖이라 고치지 않았다. 그 외 이 카드가 더한 시험(`build.edition_guard` · `Edition.*` · `EditionStatic.*` · `EditionServer.*` · `ExportTest.DataDirComesFromEdition…`)은 전체 검사 안에서도 모두 통과.

## 남은 일 · 다음 사람에게
- 공존 시험 본체(설치 → 개발 판 서버 2개 · 클라이언트 → ①~⑥)는 설치 관리자 · 클라이언트 판 분리가 붙은 뒤 야간 러너에서 채운다(골격만 있음).
- 클라이언트 판 분리 · DEV 아이콘은 다른 factory 몫 — `Edition` 의 `singleInstanceName` · `appUserModelId` · `windowTitleSuffix` · `registryKey` 를 쓰면 된다. 그때 정적 검사 범위에 `apps/nvr-client/src` 를 더한다(DECISIONS 4).
- 이중화 카드가 노드 간 리스너를 열면 `server_env.cpp` 에 `peer_port` 를 넣어야 한다(DECISIONS 7).
- Linux GCC 빌드는 이 PC 에 도구가 없어 확인하지 못했다. `int{uint16_t}` 축소 없는 변환 · `std::u8string` 만 썼다.
