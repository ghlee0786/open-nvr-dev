# PLAN — t-20261024-081637-887e: GitHub Actions CI (Windows · Linux)

## 목표
Open NVR 저장소에 GitHub Actions CI 를 만든다. 이 PC 에는 Linux 가 없으므로 "CI 틀 · 의존 준비를 정확히, Windows 는 여기서
같은 스크립트로 검증, Linux 는 첫 CI 에서 드러날 문제를 목록으로". 쓰기 범위: `.github/**` · `scripts/ci/**` · `scripts/check.sh` ·
`cmake/NvrDeps.cmake` · `docs/ci/**`.

## 진행
- [x] 기존 nvr-deps 출처 확인: FFmpeg = BtbN `n8.1.3-23-g5c4f5744cd-20261022` win64 lgpl-shared(→ `autobuild-2026-10-22-13-06`),
      mediamtx v1.21.2(nvr-deps\dl\mediamtx.zip 이 공식 windows_amd64.zip 과 sha256 동일), Qt 6.8.3 = aqtinstall 3.3.0 기본 모듈,
      vcpkg = vcpkg.json builtin-baseline `23b8a8e…`.
- [x] Windows · Linux 파일을 모두 받아 sha256 계산 → 배포처 checksums.sha256 과 대조 → `scripts/ci/deps.env`.
- [x] `scripts/ci/setup-deps.ps1` · `setup-deps.sh`(도장 `.nvr-ci-stamp` 로 바뀐 구성 요소만 다시 만든다).
- [x] `scripts/check.sh`(Ninja, LD_LIBRARY_PATH 에 ffmpeg/lib · Qt/lib, QT_QPA_PLATFORM=offscreen, ctest --timeout 300).
- [x] `cmake/NvrDeps.cmake`: Linux 에서 `Qt/6.*/gcc_64`, FFmpeg `lib/lib<이름>.so` 가져오기.
- [x] `.github/actions/setup-deps/action.yml`(공용) · `.github/workflows/ci.yml` · `nightly.yml`.
- [x] `docs/ci/README.md`.
- [x] `docs/ci/linux-port-checklist.md`(서브에이전트가 작성, 직접 검토 · 확인한 사실로 [추측] 몇 개를 바꿈 · ffmpeg.lock 항목 추가).
- [x] 검증: 새 빈 NVR_DEPS 로 setup-deps.ps1 → check.ps1 종료 코드 0.
- [x] 저장소 검사(기본 nvr-deps 로) `scripts/check.ps1` 종료 코드 0.

## 추가 지시(작업 중 받음) 반영
- main 에 `.gitattributes`(`*.sh text eol=lf`, 커밋 bc211df)가 생겼다 — 이 브랜치에서는 만들지 않는다. `scripts/check.sh` ·
  `scripts/ci/setup-deps.sh` 는 LF 로 썼다(`grep -c $'\r'` → 0). 다른 새 파일(yml · env · md · ps1)도 LF.
- 공개 허용 목록: `.github/` · `scripts/ci/` · `scripts/check.sh` · `docs/ci/README.md`(+ `cmake/`) 공개, `docs/ci/linux-port-checklist.md` 비공개.
  공개 파일에서 비공개 점검표 링크(ci.yml 주석 · README)와 `deps/ffmpeg.lock` 경로를 지웠다(DECISIONS 7).
  `grep -nE "PRD|\bR[0-9]+|linux-port|ffmpeg\.lock|harness|factory|t-2026|f-2026"` 공개 파일 → 내 변경분에 없음
  (`cmake/NvrDeps.cmake:2` 의 "하네스 작업" 주석은 원래 있던 줄이라 두었다).
- 고친 뒤 다시: actionlint 0 · shellcheck 0 · bash -n 통과 · setup-deps.ps1 PowerShell 구문 분석 통과.

## 발견
- Windows PowerShell 5.1 은 BOM 없는 UTF-8 .ps1 을 CP949 로 읽어 한국어 문자열이 있으면 구문 오류가 난다 → setup-deps.ps1 은 UTF-8 BOM 으로 저장.
  (check.ps1 은 BOM 이 없지만 우연히 구문이 깨지지 않는다 — 문자열 메시지는 깨져 보인다.)
- BtbN 은 일별 빌드를 약 14일만 남기고 월말 빌드만 오래 남긴다(릴리스 목록으로 확인). DECISIONS 1.
- 병렬 작업(factory f-20261024-041346-92f1)이 `deps/ffmpeg.lock`(DLL · lib sha256) 과 `nvr_verify_ffmpeg_lock()` 을 넣는 중. 그 lock 은
  Windows 파일만 적혀 있어 **Linux 에서는 `bin/avcodec-62.dll` 이 없어 구성이 실패할 것** → linux-port-checklist 에 적는다.
- vcpkg(2026-09-26 도구)는 `x-gha` 바이너리 캐시를 제거했다(실행 파일 문자열로 확인) → files + actions/cache.
- download.qt.io 가 이 PC(한국)를 돌려보내는 미러 ftp.jaist.ac.jp 가 qtbase · qttools 받기에서 읽기 시간 초과로 세 번 연속 끊겼다
  (aqt 는 이 경우 다시 시도하지 않는다) → 같은 미러로 다시 도는 것은 소용없어, 실패하면 `deps.env` 의 `QT_FALLBACK_BASES`
  (qt.mirror.constant.com · ftp.fau.de) 를 `--base` 로 차례로 쓴다. aqt 3.3.0 의 `.sha256` 은 `trusted_mirrors`(download.qt.io)
  에서만 받으므로(`aqt/helper.py:331`) 무결성 기준은 같다.
- Git Bash(Windows)에서 Linux FFmpeg tar 를 풀면 심볼릭 링크를 못 만들어 실패한다 — Windows 에서만의 현상, Linux 에서는 해당 없음.
- 이 PC(Windows)에서 커밋하면 .sh 에 실행 비트가 없다 → 워크플로는 `bash scripts/...` 로 부른다.

- 기존의 불안정 시험(이 작업과 무관, 고치지 않음): `MediaTicket.IssueVerifyRoundTripAndErrors`
  (`apps/nvr-server/tests/media/media_server_test.cpp:422-424, 450`). `tamperLastChar` 가 서명 base64url 의 마지막 글자를
  'A'↔'B' 로 바꾸면 32바이트 HMAC 의 마지막 글자는 채움 비트 2개만 달라져 같은 바이트로 풀린다 → 위조로 안 잡힘.
  발급 시각(`now`)에 따라 약 2/64 확률로 실패한다. CI 를 가끔 빨갛게 만들 수 있다 — 소스 담당 작업이 고칠 것
  (예: 마지막 글자 대신 가운데 글자를 바꾼다).

## 확인한 명령과 결과
- 해시: 모든 FFmpeg · mediamtx 파일을 `curl` 로 받아 `sha256sum` → 배포처 `checksums.sha256` 과 같음. Windows FFmpeg 의
  DLL 5 · lib 5 가 nvr-deps\ffmpeg(= deps/ffmpeg.lock)와 같음.
- `scripts/ci/setup-deps.ps1 -Deps $TEMP\nvr-deps-ci`(새 빈 폴더) → **종료 0**, 547초. Qt 는 기본 미러(jaist) 실패 →
  qt.mirror.constant.com 로 성공. 다시 돌리면 네 구성 요소 모두 "최신 — 건너뛴다", 1.5초, 종료 0.
- `NVR_DEPS=$TEMP\nvr-deps-ci` 로 `scripts/check.ps1 -BuildDir build/ci-newdeps`:
  1회차 종료 8 — 314/315 통과, `MediaTicket.IssueVerifyRoundTripAndErrors` 실패(위 '기존의 불안정 시험'). 
  2회차(같은 빌드) **종료 0, `100% tests passed, 0 tests failed out of 315`**(Disabled 2건은 원래 꺼짐).
  vcpkg 패키지 11개는 기존 바이너리 캐시 `%LOCALAPPDATA%\vcpkg\archives` 에서 복원했다(목표가 허용한 재사용).
  vcpkg 자체 · Qt · FFmpeg · mediamtx 는 새 폴더에 새로 받았다.
- `actionlint` 1.7.12(+ shellcheck 0.11.0 연동) → 종료 0, 오류 0. `shellcheck scripts/ci/setup-deps.sh scripts/check.sh` → 0.
  `bash -n` 두 스크립트 → 통과. PyYAML 로 워크플로 2 + 복합 액션 1 파싱 → 통과.
- Git Bash 로 `setup-deps.sh` 의 FFmpeg · mediamtx 경로(받기 · sha256 · 풀기)를 돌려 봄: 받기 · 해시 확인은 됐고, 풀기는
  Windows 가 심볼릭 링크를 못 만들어 실패(Linux 에서는 해당 없음). 실행 비트(`-rwxr-xr-x`)가 tar 안에 있음을 확인.
- Linux FFmpeg ELF 동적 구역을 직접 읽음: `lib/*.so.*` 에는 RPATH · RUNPATH 없음, `bin/ffmpeg` 는 RPATH `$ORIGIN/../lib`.
  configure 에 `--enable-libopenh264` · `--enable-libkvazaar` 있음.
- 기본 nvr-deps 로 저장소 검사 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1`(NVR_DEPS 없음, build/check)
  → **종료 0, `100% tests passed, 0 tests failed out of 315`**, 10.9분.
- 남은 것: `build/ci-newdeps`(검증용 빌드 폴더, .gitignore 의 /build/ 안)는 하네스 쓰기 범위 밖이라 지우지 못했다.
  `$TEMP\nvr-deps-ci` 는 하네스가 작업 끝에 지운다.

## 남은 일 · 첫 CI 실행에서 볼 것
- Linux 작업은 `continue-on-error`. 첫 실행 로그로 linux-port-checklist 의 항목을 하나씩 지운다(소스는 다른 작업이 고친다).
- FFmpeg 2026-10-22 일별 빌드는 2026-11 초에 사라진다 → 2026-10-31 월말 빌드로 deps.env · nvr-deps · ffmpeg.lock 을 함께 옮긴다.
- 액션 SHA 는 2026-10-24 의 최신 릴리스(checkout v7.0.1 · cache v6.1.0 · upload-artifact v7.0.2 · setup-python v7.1.0).
