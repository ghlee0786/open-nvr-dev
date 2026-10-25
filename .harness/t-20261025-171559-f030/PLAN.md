# PLAN — t-20261025-171559-f030 (factory f-20261025-152126-deaa · 카드 c08 · 계약 6)

## 목표
nvr-client 에 `--settings-dir <폴더>` 옵션(NVR_CLIENT_DATA_DIR 와 같은 뜻, 옵션이 앞섬, ThemeManager 등 설정을 읽는 무엇보다 먼저 적용).
클라이언트 전체의 기계 전역 자원(레지스트리 · named mutex/pipe · QLocalServer · QLockFile · QSharedMemory · 고정 이름 임시 파일 ·
appDataDir 밖 TOFU 지문 · 로그)을 점검해 설정 폴더 아래로 옮긴다. 시험: 우선순위 · 두 설정 폴더 격리. 완료 = check.ps1 종료 코드 0.

## 진행
- [x] `apps/nvr-client/src/common/paths.{h,cpp}` — `setSettingsDir()` 추가, `appDataDir()` 우선순위: 옵션 → `NVR_CLIENT_DATA_DIR` → GenericDataLocation/<조직>. 상대 경로는 절대 경로로 바꿔 둔다.
- [x] `apps/nvr-client/src/app/main.cpp` — `--settings-dir` 옵션, `args.process` 직후 `setSettingsDir`, `ui::ThemeManager::instance()` 를 그 뒤로 옮김(앞에서는 client.ini 를 읽었다).
- [x] 기계 전역 자원 점검(아래 표)
- [x] 시험 `apps/nvr-client/tests/common/common_test.cpp`: `Paths.SettingsDirOverridesEnv`, `Paths.SettingsDirsDoNotShareIniOrFingerprints`
- [x] check.ps1 종료 코드 0 확인(아래 '검증')

## 기계 전역 자원 점검 결과(src 전체 grep: QSettings · NativeFormat · RegOpenKey/RegCreateKey · CreateMutex/OpenMutex · CreateNamedPipe · CreateFileMapping · QLocalServer/QLocalSocket · QLockFile · QSharedMemory · QSystemSemaphore · QTemporaryFile/Dir · GetTempPath · QStandardPaths · qInstallMessageHandler · 로그 파일)
| 자원 | 결과 |
|---|---|
| 레지스트리(인자 없는 QSettings · NativeFormat) | 없음 — QSettings 는 theme.cpp · window_actions.cpp 두 곳 모두 `appDataDir()/client.ini` IniFormat |
| named mutex/pipe · QLocalServer · QSharedMemory · QSystemSemaphore | 없음 |
| QLockFile · 단일 인스턴스 잠금 | 없음(그래서 해시를 넣을 이름도 없음) |
| 고정 이름 임시 파일 | 없음 — 저장은 모두 QSaveFile(대상 파일 옆 임시 파일): nodes.json · layout-cache.json · known_servers.json, 모두 appDataDir 아래 |
| TOFU 지문(net/tls_trust) | 이미 `appDataDir()/known_servers.json`. appDataDir 가 바뀌면 다시 읽는다(known_path_) — 고칠 것 없음 |
| 로그 | 없음 — 파일 로그 · 메시지 핸들러가 없고 stderr/qWarning 만 |
| 기타 | sysmon(local_sampler_linux)도 appDataDir 를 기준으로 쓴다. e2e 드라이버 포트는 이 카드 밖(포트 슬롯 카드) |

## 코드 위치(새로 온 사람용)
- 설정 폴더 규칙: `apps/nvr-client/src/common/paths.h`
- 옵션 해석 순서: `apps/nvr-client/src/app/main.cpp` (`args.process` → `setSettingsDir` → `ThemeManager::instance`)
- 설정 파일 쓰는 곳: `src/ui/theme.cpp`(client.ini ui/theme), `src/screens/multimonitor/window_actions.cpp`(client.ini), `src/net/session_manager.cpp`(nodes.json), `src/app/app_controller.cpp`(layout-cache.json), `src/net/tls_trust.cpp`(known_servers.json)
- 시험 등록: `apps/nvr-client/CMakeLists.txt` 가 tests/<폴더> 마다 `nvr_client_<폴더>_test` 를 자동으로 만든다(tests/common → nvr_client_common_test).

## 결정
DECISIONS.md 참고(1. setSettingsDir 로 전달, 2. 테마 복원을 옵션 해석 뒤로).

## 검증
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → `100% tests passed, 0 tests failed out of 980`, 종료 코드 0.
  그 안에서 `Paths.AppDataDirFollowsEnv` · `Paths.SettingsDirOverridesEnv` · `Paths.SettingsDirsDoNotShareIniOrFingerprints` 통과.
- 실행 파일 손 확인(build/check/bin/Release, PATH 에 nvr-deps 의 Qt · ffmpeg bin, QT_QPA_PLATFORM=offscreen, timeout 5 — 로그인 대화 상자에서 멈춰 rc=124):
  - `NVR_CLIENT_DATA_DIR=$TEMP/sd-manual/env nvr-client.exe --settings-dir $TEMP/sd-manual/opt` → `opt` 만 있고 `env` 는 생기지 않음(옵션이 앞섬, 테마 복원 전 적용)
  - 같은 환경 변수로 옵션 없이 → `env` 가 생김
  - `nvr-client.exe --help` 에 `--settings-dir <폴더>` 표시
- 참고: 시험 exe 를 ctest 밖에서 바로 돌리면 gtest.dll · Qt DLL 을 못 찾는다(ctest 는 PATH 를 넣어 준다).

## 남은 일
- 없음. 포트(e2e 드라이버 --e2e-port 등) 격리는 다른 카드의 몫이다.
