# CI (GitHub Actions)

서버 · 클라이언트는 Windows · Linux 크로스 플랫폼이므로 두 OS 에서 같은 저장소 검사(구성 · Release 빌드 · ctest)를 돌린다.
판정은 로컬과 같은 스크립트의 종료 코드다 — CI 만의 검사 단계는 없다.

## 구조

| 파일 | 하는 일 |
| --- | --- |
| `.github/workflows/ci.yml` | push · pull_request 마다. 행렬 `windows-2022` · `ubuntu-24.04`. checkout → 의존 준비(캐시) → check → (실패 시) ctest 로그 아티팩트 |
| `.github/workflows/nightly.yml` | 매일 KST 03:00(`cron: 0 18 * * *`, UTC) + 손으로 실행(workflow_dispatch). ci.yml 과 같은 검사, 장시간 · 퍼징 대상 자리 |
| `.github/actions/setup-deps/action.yml` | 두 워크플로가 함께 쓰는 의존 준비: 캐시 되살리기 → `scripts/ci/setup-deps.*` → 캐시 저장, `NVR_DEPS` · `VCPKG_BINARY_SOURCES` 설정 |
| `scripts/ci/deps.env` | 의존 고정값(Qt · aqtinstall 판, FFmpeg · mediamtx 주소와 sha256). 두 setup-deps 스크립트가 읽는다 |
| `scripts/ci/setup-deps.ps1` · `setup-deps.sh` | `cmake/NvrDeps.cmake` 가 찾는 nvr-deps 배치를 만든다(아래) |
| `scripts/check.ps1` · `scripts/check.sh` | 저장소 검사. Windows 는 Visual Studio 17 2022 생성기, Linux 는 Ninja. ctest `--timeout 300`, `QT_QPA_PLATFORM=offscreen` |

- 권한은 `contents: read` 만, 비밀은 쓰지 않는다. 서드파티 액션은 전체 커밋 SHA 로 고정하고 옆 주석에 판을 적었다
  (`actions/checkout` v7.0.1 · `actions/cache` v6.1.0 · `actions/upload-artifact` v7.0.2 · `actions/setup-python` v7.1.0).
- 같은 브랜치(PR)에 새로 push 하면 그 전 실행은 취소된다(`concurrency`).
- **Linux 작업은 `continue-on-error`** 다 — Linux 이식(→ [linux-port-checklist.md](linux-port-checklist.md))이 끝나기 전에는
  Linux 실패가 CI 를 빨갛게 만들지 않는다. 이식이 끝나면 두 워크플로의 `continue-on-error` 줄을 지운다.
- 실패한 작업은 `build/**/Testing/Temporary/*.log`(ctest 의 `LastTest.log` 등)를 `ctest-logs-<os>` 아티팩트로 14일 남긴다.
- 클라이언트(`apps/nvr-client`)는 아직 main 에 없지만 Qt 를 항상 준비하므로 들어오면 그대로 빌드된다.

## nvr-deps 배치

`setup-deps` 는 `NVR_DEPS`(또는 `-Deps` · 첫 인자) 폴더에 아래를 만든다. 지금 개발 PC 의 `nvr-deps` 와 같은 배치 · 같은 판이다.

| 폴더 | 출처 | 확인 |
| --- | --- | --- |
| `vcpkg/` | microsoft/vcpkg 의 `vcpkg.json` `builtin-baseline` 커밋 하나를 얕게 받아 `bootstrap-vcpkg` | git 커밋 해시, 부트스트랩이 vcpkg 실행 파일의 SHA512 확인 |
| `Qt/6.8.3/msvc2022_64` · `Qt/6.8.3/gcc_64` | aqtinstall 3.3.0(임시 venv) `install-qt … win64_msvc2022_64` · `linux_gcc_64`, 기본 모듈만. 기본 미러가 끊기면 `QT_FALLBACK_BASES` 의 미러로 다시 받는다 | aqtinstall 이 download.qt.io 의 `.sha256` 으로 아카이브마다 확인(미러를 바꿔도 해시는 download.qt.io 에서 받는다) |
| `ffmpeg/` (bin · lib · include) | BtbN/FFmpeg-Builds `autobuild-2026-10-22-13-06`, `n8.1.3-23-g5c4f5744cd` win64 · linux64 **lgpl-shared-8.1** | `deps.env` 의 sha256(직접 받아 계산, 배포처 checksums.sha256 과 같음) |
| `mediamtx/` | bluenviron/mediamtx v1.21.2 windows_amd64 · linux_amd64 | `deps.env` 의 sha256 |
| `dl/` | 받은 압축 파일(다시 받지 않으려고 남긴다) | |

- 구성 요소마다 `<폴더>/.nvr-ci-stamp` 에 고정값을 적는다. 다음 실행에서 고정값과 같으면 건너뛰고, 다르면 **그 폴더만 지우고**
  다시 만든다. 그러니 기존 개발용 `nvr-deps` 에 돌리면(도장이 없어) 같은 판이라도 한 번 다시 받아 덮어쓴다 — 새 폴더에 돌린다.
- Windows 의 FFmpeg DLL · import lib 는 지금 `nvr-deps\ffmpeg` 의 것과 sha256 이 같다(같은 빌드). FFmpeg 고정 확인
  (`deps/ffmpeg.lock`)이 들어와도 CI 에서 그대로 통과한다.
- Linux 의 FFmpeg 는 `lib/lib*.so`(판 붙은 파일로의 심볼릭 링크)로 가져온다(`cmake/NvrDeps.cmake` 의 `nvr_import_ffmpeg`).
  Qt 는 `Qt/6.*/gcc_64` 를 `CMAKE_PREFIX_PATH` 에 넣는다.

## 로컬에서 같은 검사 돌리기

Windows(PowerShell, Visual Studio 2022 · Python 3 · git 필요):

```powershell
$env:NVR_DEPS = "D:\nvr-deps-new"          # 새 빈 폴더
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/ci/setup-deps.ps1
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1
```

Linux(Ubuntu 24.04 기준):

```bash
sudo apt-get install -y build-essential git curl zip unzip tar python3-venv cmake \
  ninja-build pkg-config libgl-dev libegl-dev libxkbcommon-dev libfontconfig1 libdbus-1-3
export NVR_DEPS=$HOME/nvr-deps
bash scripts/ci/setup-deps.sh
bash scripts/check.sh            # [<빌드 폴더>=build/check] [<구성>=Release]
```

`NVR_DEPS` 를 주지 않으면 두 check 스크립트 모두 저장소에서 위로 올라가며 `nvr-deps` 폴더를 찾는다(`cmake/NvrDeps.cmake` 와 같다).
CI 와 같은 vcpkg 바이너리 캐시를 쓰려면 `VCPKG_BINARY_SOURCES=clear;files,<폴더>,readwrite` 를 준다(주지 않으면 vcpkg 기본
캐시 — Windows `%LOCALAPPDATA%\vcpkg\archives`, Linux `~/.cache/vcpkg/archives`).

## 캐시

| 캐시 | 경로 | 키 | 저장 시점 |
| --- | --- | --- | --- |
| nvr-deps | `$RUNNER_TEMP/nvr-deps`(`dl/` 제외) | `nvr-deps-<OS>-<hash(deps.env, vcpkg.json)>`, restore-keys `nvr-deps-<OS>-` | setup-deps 직후(정확히 맞은 키가 없을 때) |
| vcpkg 바이너리 | `$RUNNER_TEMP/vcpkg-bin`(`files` 공급자) | `vcpkg-bin-<OS>-<러너 ImageVersion>-<hash(vcpkg.json)>`, restore-keys `vcpkg-bin-<OS>-` | check 뒤 `always()` — 실패해도 그때까지 빌드된 패키지는 남긴다 |

- vcpkg 의 `x-gha` 공급자는 vcpkg 에서 제거되었다(이 baseline 의 vcpkg 2026-09-26 도 "x-gha 가 제거되었다" 오류를 낸다).
  그래서 `files` 공급자 + `actions/cache` 로 한다.
- 고정값을 바꾸면 키가 바뀌지만 restore-keys 로 이전 폴더를 되살리고, 도장이 다른 구성 요소만 다시 받는다.
- vcpkg 패키지 ABI 에는 컴파일러 판이 들어가므로 러너 이미지가 바뀌면(대개 매주) 바뀐 패키지만 다시 빌드해 새 키로 저장한다.
  `files` 캐시는 이전 ABI 파일도 함께 들고 가므로 조금씩 커진다 — 크면 Actions → Caches 에서 `vcpkg-bin-` 을 지운다.
- 저장소 캐시 한도는 10 GB(넘으면 오래 안 쓴 것부터 지워진다), 7일 동안 안 쓴 캐시도 지워진다.

## 의존 고정값 바꾸기

1. 새 파일을 받아 sha256 을 계산하고(배포처 checksums 와 대조) `scripts/ci/deps.env` 의 주소 · 해시를 바꾼다.
2. 개발 PC 의 `nvr-deps` 도 같은 판으로 바꾸고, FFmpeg 이면 `deps/ffmpeg.lock`(있으면)을 같은 커밋에서 고친다.
3. vcpkg 는 `vcpkg.json` 의 `builtin-baseline` 만 바꾸면 된다.

**FFmpeg 주의**: BtbN 은 날마다 만든 빌드를 약 2주 뒤 지우고 월말 빌드(`autobuild-YYYY-MM-(말일)-…`)만 남긴다. 지금 고정한
2026-10-22 빌드는 2026-11 초에 내려받을 수 없게 된다. CI 는 nvr-deps 캐시(restore-keys)로 계속 돌지만 캐시가 비면(7일 안 씀 ·
지움) 실패한다. 2026-10-31 월말 빌드가 나오면 위 1~2 로 옮긴다.

## 비공개 저장소의 Actions 사용 분

비공개 저장소는 GitHub 플랜에 든 Actions 분(예: Free 2,000분/월, Pro 3,000분/월)을 쓰고, **Windows 러너는 1분을 2분으로 센다**
(Linux 1배, macOS 10배). 넘으면 결제 설정에 따라 멈추거나 과금된다.

- 한 번 실행 = Windows 작업 + Linux 작업. 캐시가 찬 뒤 Windows 빌드 · 시험이 수십 분이면 그 2배가 청구 분이다. vcpkg 캐시가 빈
  첫 실행은 패키지 빌드까지 해서 훨씬 길다. 실제 시간은 첫 실행 뒤 Actions 의 작업 시간으로 확인한다.
- **nightly 는 매일 돌므로 한 달에 그 30배**다. 플랜 분이 모자라면 `cron` 을 주 1회(예: `0 18 * * 0`)로 바꾸거나 nightly 를 끈다
  (Actions → nightly → Disable workflow).
- push 와 pull_request 를 둘 다 받으므로 PR 브랜치에 push 하면 두 번 돈다. 분이 모자라면 `push` 에 `branches: [main]` 을 단다.
- 문서만 바꾼 커밋도 돈다. 필요하면 `paths-ignore: ['docs/**', '**/*.md']` 를 단다.
