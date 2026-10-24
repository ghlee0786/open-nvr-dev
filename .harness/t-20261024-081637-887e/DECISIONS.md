# 결정 기록 — t-20261024-081637-887e (GitHub Actions CI)

## 1. CI 의 FFmpeg 를 어느 BtbN 빌드로 고정하나
- options: (a) 지금 nvr-deps\ffmpeg 와 같은 일별 빌드 `autobuild-2026-10-22-13-06`(n8.1.3-23-g5c4f5744cd) · (b) 오래 남는 월말 빌드 `autobuild-2026-09-30-13-08`(n8.1.3-9-g29e619e767)
- chosen: (a)
- why: 목표가 "nvr-deps 에 있는 것과 같은 배포"이고, 병렬 작업(f-20261024-041346-92f1)이 넣고 있는 `deps/ffmpeg.lock` 이 지금 nvr-deps 의 DLL · import lib sha256 을 고정한다 — (b) 로 하면 그 lock 이 들어오는 순간 CI 구성이 실패한다. 받아서 풀어 본 (a) 의 DLL 5개 · lib 5개가 lock 의 해시와 모두 같았다.
- effect: BtbN 은 일별 빌드를 약 2주 뒤 지운다 → 2026-11 초부터 이 주소는 404. CI 는 nvr-deps 캐시(restore-keys)로 계속 돌지만 캐시가 비면 실패한다. 2026-10-31 월말 빌드가 나오면 `scripts/ci/deps.env` 의 FFMPEG_* 4줄 + 개발 PC nvr-deps\ffmpeg + `deps/ffmpeg.lock` 을 같은 커밋에서 바꾼다(docs/ci/README.md '의존 고정값 바꾸기').

## 2. Qt 아카이브의 sha256 확인을 어떻게 하나
- options: (a) aqtinstall(판 고정 3.3.0)이 download.qt.io 의 `.sha256` 으로 아카이브마다 확인하는 것을 쓴다 · (b) Qt 아카이브(모듈별 .7z 수십 개) 해시를 저장소에 직접 고정한다
- chosen: (a)
- why: aqtinstall 은 아카이브마다 공식 저장소의 sha256 을 HTTPS 로 받아 맞춰 본 뒤 푼다(로그의 "Attempt to download checksum"). (b) 는 OS 마다 수십 개 해시를 따로 관리해야 하고 aqtinstall 판이 바뀌면 깨진다.
- effect: Qt 무결성은 download.qt.io 를 믿는다. 더 엄격히 하려면 aqt 대신 고정 해시 목록으로 .7z 를 받는 단계를 setup-deps 에 더한다.

## 3. Linux 시스템 패키지(apt)를 어디서 까나
- options: (a) 워크플로(공용 액션 `.github/actions/setup-deps`)에서 `sudo apt-get install` · (b) `scripts/ci/setup-deps.sh` 안에서
- chosen: (a)
- why: setup-deps 는 목표대로 "nvr-deps 배치만" 만들게 두고, sudo 가 필요한 시스템 변경은 러너 쪽에 둔다. 로컬 Linux 개발자는 README 의 한 줄로 같은 패키지를 깐다.
- effect: 로컬에서는 docs/ci/README.md 의 apt 명령을 먼저 돌려야 한다. 스크립트로 옮기려면 액션의 "시스템 패키지(Linux)" 단계를 setup-deps.sh 앞부분으로 옮긴다.

## 4. 두 워크플로가 같은 의존 준비 단계를 어떻게 함께 쓰나
- options: (a) 로컬 복합 액션 `.github/actions/setup-deps/action.yml` · (b) nightly 가 ci.yml 을 `workflow_call` 로 부른다 · (c) 두 파일에 복사
- chosen: (a)
- why: concurrency · 트리거 · 시간 상한 · 장시간 시험 자리는 워크플로마다 다르고, 캐시 · setup-deps 단계만 같다. (b) 는 호출된 워크플로의 concurrency · 컨텍스트가 호출자 기준이라 헷갈린다.
- effect: vcpkg 바이너리 캐시 저장은 패키지가 check 중에 빌드되므로 각 워크플로가 check 뒤에 한다(액션 outputs 사용).

## 5. push 와 pull_request 를 거르지 않고 둘 다 받나
- options: (a) 목표 그대로 둘 다 거르지 않는다 · (b) push 는 main 만
- chosen: (a)
- why: 목표 원문이 "push · pull_request". 
- effect: PR 브랜치에 push 하면 두 번 돈다(비공개 저장소 분 소모). README '비공개 저장소의 Actions 사용 분' 에 `branches: [main]` · `paths-ignore` 로 줄이는 법을 적었다.

## 6. Qt 미러가 끊길 때 어떻게 하나
- options: (a) 같은 명령을 몇 번 다시 돈다 · (b) 실패하면 `--base` 로 다른 미러를 차례로 쓴다(`deps.env` 의 `QT_FALLBACK_BASES`)
- chosen: (b)
- why: 이 PC 에서 download.qt.io 가 고른 ftp.jaist.ac.jp 가 세 번 연속 읽기 시간 초과로 끊겼다(같은 미러로 다시 돌아 소용없음). aqt 3.3.0 은 `.sha256` 을 `trusted_mirrors`(download.qt.io)에서만 받으므로 미러를 바꿔도 확인 기준은 같다.
- effect: 대체 미러는 qt.mirror.constant.com · ftp.fau.de. 바꾸려면 `deps.env` 한 줄만 고친다.

## 쓰기 범위 밖에서 바뀌어야 할 것(이 작업은 고치지 않았다)
- `deps/ffmpeg.lock` · `cmake/NvrFFmpegLock.cmake`(병렬 작업 f-20261024-041346-92f1): lock 에 Windows 파일만 있어 main 에 들어오면 Linux 구성이 "FFmpeg 고정 파일에 적힌 파일이 없다" 로 멈춘다 → OS 별 lock 이나 `WIN32` 일 때만 확인. 자세히 docs/ci/linux-port-checklist.md 6절.
- `apps/nvr-server/tests/media/media_server_test.cpp:422-424`(`tamperLastChar`): 마지막 base64url 글자 'A'↔'B' 는 채움 비트만 바꿔 약 3% 확률로 시험이 실패한다(이번 검증 1회차에서 실제로 실패). CI 를 가끔 빨갛게 만든다 → 가운데 글자를 바꾸게 고친다.
- linux-port-checklist.md 의 컴파일 실패(`apps/nvr-server/src/db/database.cpp:440`)와 시험 실패(`Process.BadExecutableThrows`)는 소스 담당 작업이 고친다.

## 7. (추가 지시) 공개 파일에서 비공개 파일을 어떻게 가리키나
- options: (a) 비공개 경로(`docs/ci/linux-port-checklist.md` · `deps/ffmpeg.lock`)를 그대로 적는다 · (b) 공개 파일에서는 지우거나 일반 표현으로 바꾼다
- chosen: (b)
- why: 공개 저장소에는 허용 목록(`.dev/publish/publish-paths.txt`)의 경로만 올라간다. `docs/ci/linux-port-checklist.md`(개발 문서)와 `deps/` 는 목록에 없어 공개 쪽에서는 끊긴 참조가 된다. ci.yml 주석 · docs/ci/README.md 의 점검표 링크를 지우고, lock 은 "FFmpeg 해시 고정 lock 파일(있으면)" 으로 적었다. 비공개 점검표 안의 내부 참조(작업 id 등)는 그대로 둔다.
- effect: 점검표는 개발 저장소에서만 보인다. `deps/` 가 공개 목록에 들어가면 공개 문서에 경로를 다시 적어도 된다.
