# PLAN — O22 서버 · nvr-export · 빌드 부분(설치판 · Dev 판 분리) — 재시도

## 이번 회차(t-20261024-232948-0fa0)
앞선 시도 t-20261024-214432-7c95(커밋 0777852)는 통합 브랜치 병합 뒤 check 실패 1건으로 되돌려졌다(a575898).
되돌림 사유의 실패 출력은 잘려 있었지만, 앞선 시도에서도 범위 밖 `MediaTlsTest` 가 부하로 흔들렸다.
이번 회차는 0777852 의 변경(.harness 제외)을 `git diff 0777852^ 0777852 | git apply` 로 c09 가 들어간 현재 트리에 그대로 다시 적용했다(충돌 없음).
코드 내용은 앞선 시도와 같다 — 아래 기록과 DECISIONS.md 도 그대로 유효하다.

### 이번 회차 검증
- 전체 `scripts/check.ps1` → 종료 코드 8: 731 중 729 통과. 실패 2건 모두 이 작업과 무관한 시간 상한 초과:
  - `LivePipeline.ResetClearsSlotAndCounters`(apps/nvr-client 영상 시험, 10초 조건 대기 초과)
  - `MediaTlsTest.StreamIdRangeAndStreamLimits`(Media 서버 시험, 15초 조건 대기 초과 — 앞선 시도 2회차와 같은 경우)
  check.ps1 의 ctest 는 직렬로 돈다. 이 PC 에서 다른 작업들이 동시에 빌드 · 시험을 돌려 부하가 크다.
- 따로 다시 돌림: `nvrsrv_media_test --gtest_filter=MediaTlsTest.StreamIdRangeAndStreamLimits --gtest_repeat=5` → 5/5 통과(4~7초).
  `ctest -R LivePipeline.ResetClearsSlotAndCounters --repeat until-fail:3`(check.ps1 과 같은 Qt · FFmpeg PATH) → 통과.
- 이 작업 시험: `build.edition_guard` 통과(check 안), `nvrcore_test --gtest_filter=Edition.*` 6/6, `nvr_export_test` 13/13,
  `nvr_server_integration_test --gtest_filter=Edition.*` 2 통과 · 1 건너뜀(설치판 빌드 전용).
- `scripts/coexist-test.ps1` 은 UTF-8 BOM 이 있다(EF BB BF 확인).


## 목표
작업 목록 O22 중 서버 · nvr-export · 빌드 부분(클라이언트 · 아이콘 · 설치 관리자 공존 시험 실행은 제외).
계약 [판 — c10]:
`namespace nvr { enum class EditionKind{Installed, Dev}; struct EditionPorts{int rest, media, peer, plain;}; const Edition& edition(); }`
Edition 은 kind · product_name · service_name · ports() · portsFromBase(int) · defaultDataDir(instance) · defaultLogDir · registryKey · windowTitleSuffix 와 거부 검사 함수를 낸다(c15 가 씀).
계약 원문: `.git/harness/factory/f-20261024-135341-e663/run.json` 의 `/plan/contracts`(작업 프롬프트에는 잘려 있었다).

## 진행
- [x] `libs/nvrcore` — `edition.h` · `edition.cpp`(표 · 거부 검사) · `edition_win.cpp` / `edition_linux.cpp`(환경 변수 읽기만)
- [x] cmake — `NvrOptions.cmake`: `NVR_EDITION` 캐시(기본 dev), dev 면 `NVR_EDITION_DEV=1` · `NVR_DEV_ROOT="<저장소>"` 정의, `NVR_TEST_HOOKS` 기본값이 판을 따름. `NvrEdition.cmake`: `nvr_edition_guard()`. `NvrGlob.cmake`: `nvr_glob_sources` 가 `*_win.cpp` / `*_linux.cpp` 를 플랫폼으로 거름. `NvrBuildInfo.cmake`: ctest `build.edition_guard` 등록. `cmake/tests/edition_guard_test.cmake`.
- [x] `CMakePresets.json` — base `NVR_EDITION=dev`, release `installed`
- [x] 서버 `main.cpp` · `config.{h,cpp}` — `--config`(없으면 판의 기본 설정 파일) · `--data-dir` · `--instance` · `--port-base`, 모든 인자에 `rejectOption` 먼저(개발 판의 `--install-service` 거부, 설치판의 `--data-dir`/`--instance`/`--port-base` 거부), `loadConfig(file, ConfigOverrides)` 가 data_dir · 포트 · 로그 기본값을 판에서 꺼내고 data_dir · log_dir · volumes · 포트를 판의 거부 검사로 봄. 개발 판 첫 실행 자체 서명(`active.pem` 없을 때 `runCertCommand`).
- [x] `apps/nvr-server/config/nvr-server.dev.json`(data_dir · 포트 없음, bind 127.0.0.1)
- [x] nvr-export — `--data-dir` 없으면 판의 서버 데이터 폴더, `--instance`(개발 판만), 다른 판 폴더 거부
- [x] `server_env.cpp` — REST · Media 는 이미 명시, `peer_port` 도 `allocatePort` 로 명시하게 고침
- [x] 시험: `libs/nvrcore/tests/edition_test.cpp`(두 판 표 · 저장소 밖 · 교차 거부 · 빌드 판 · 정적 검사), `apps/nvr-server/tests/integration/edition_test.cpp`(개발 판 인자로 기동 + 자체 서명 · 교차 거부 · 설치판 인자 거부), `apps/nvr-export/tests/export_test.cpp` 에 `DataDirComesFromEditionAndOtherEditionIsRejected`, `build.edition_guard`
- [x] `scripts/coexist-test.ps1`(UTF-8 BOM) · `.sh` 틀 — 설치 파일이 없으면 건너뜀(종료 0)


## 판 표(단위 시험 `Edition.InstalledTable` · `Edition.DevTable` 과 같음)
| 항목 | 설치판 | 개발 판 |
|---|---|---|
| 포트(base) | 7000 → 7443 · 7081 · 7444, 평문 0 | 17000 → 17443 · 17081 · 17444 · 17080 |
| 서버 데이터 | `%ProgramData%\OpenNVR\Server` · `/var/lib/opennvr` | `<저장소>/data/dev/<인스턴스>`(저장소 밖: `%LOCALAPPDATA%\OpenNVR-Dev\<인스턴스>` · `~/.local/share/OpenNVR-Dev/<인스턴스>`) |
| 설정 파일 | `<데이터>\nvr-server.json` · `/etc/opennvr/nvr-server.json` | `<저장소>/apps/nvr-server/config/nvr-server.dev.json`(저장소 밖: 없음) |
| 로그 | `<데이터>\logs` · `/var/log/opennvr` | `<데이터>/logs` |
| 서비스 | `nvr-server` | 없음 |
| 레지스트리 | `HKLM\SOFTWARE\OpenNVR` | `HKCU\Software\OpenNVR-Dev` |
| 단일 실행 · AUMID | `Local\OpenNVR.Client` · `OpenNVR.Client` | `Local\OpenNVR-Dev.Client.<인스턴스>` · `OpenNVR.Dev.Client.<인스턴스>` |
| 창 제목 꼬리 | "" | " [DEV]" |
기본 인스턴스 이름은 `default`.

## 결정
`DECISIONS.md` 참고(가드 분리 · 시험 등록 위치 · 정의 방식 · 프리셋 · 거부 범위 · 함수 모양 · 기본 설정 파일 · nvr-export · 자체 서명 위치).

## 범위 밖으로 남긴 것
- 클라이언트(`client.dev.json` · 창 제목 · 단일 실행 사용) · DEV 아이콘 · 실제 공존 시험 실행 — 2단계 · 설치 관리자 카드.
- `tests/build/release_guard_test.cmake` 와 판 가드 통합 — 범위 밖 파일(DECISIONS 1 · 2).
- Linux GCC 빌드는 이 PC 에 툴체인이 없어 돌려 보지 못했다(플랫폼 분기는 `_WIN32` · `*_linux.cpp` 로 나눔).

## 검증 기록
- `cmake -DNVR_SOURCE_DIR=<wt> -DWORK_DIR=$TEMP/eg -P cmake/tests/edition_guard_test.cmake` → 9건 모두 통과(가드 7 + 실제 release 프리셋 구성 실패 2), 1초.
- `cmake -S . -B $TEMP/eg2 --preset release -DNVR_INSECURE_DEV=ON` → "NVR_INSECURE_DEV=ON 은 NVR_EDITION=dev 에서만 …" FATAL_ERROR(구성 실패).
- `nvrcore_test --gtest_filter=Edition.*` → 6/6 통과.
- `nvr_export_test --gtest_filter=*Edition*:*Usage*` → 2/2 통과.
- `nvr_server_integration_test --gtest_filter=Edition.*` → 2 통과 · 1 건너뜀(설치판 빌드 전용 시험).
- 수동: `NVR_KEK_PASSPHRASE=x nvr-server --data-dir $TEMP/devrun --port-base 27000`(설정 파일 인자 없음) → 저장소의 nvr-server.dev.json 을 읽고 `server.dev_self_signed` → `tls.certificate_activated` → `server.start api=https://127.0.0.1:27443 media=tls://127.0.0.1:27081`.
- 전체 `scripts/check.ps1` 두 번: 빌드 성공, ctest 708 중 707 통과(`build.edition_guard` 포함 이 작업의 시험 모두 통과).
  두 번 모두 실패 1건은 `MediaTlsTest`(apps/nvr-server/tests/media/media_tls_test.cpp)의 서로 다른 경우였다 —
  1회차 `OneTicketConnectionOpensTwoCamerasWithPerOpenTickets`, 2회차 `StreamIdRangeAndStreamLimits`(15초 조건 대기 시간 초과).
  이 시험은 판 · 설정 코드를 쓰지 않는다. 혼자 돌리면 `nvrsrv_media_test --gtest_filter=MediaTlsTest.* --gtest_repeat=10` → 10회 모두 11/11 통과.
  다른 작업과 함께 도는 4코어 PC 의 부하 때문에 흔들리는 것으로 보며, 범위 밖이라 고치지 않았다.
- [x] 전체 check — 위와 같음(남은 실패는 범위 밖 MediaTlsTest 흔들림)
