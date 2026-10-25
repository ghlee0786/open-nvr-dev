<!-- harness:begin -->
## Pilot(하네스) — 에이전트 공통 규칙 (이 블록은 `node harness/cli.js install` 이 관리한다)

### 자율
- 되돌릴 수 있는 일(파일 편집 · 로컬 테스트와 빌드 · 읽기 전용 명령)은 묻지 말고 한다.
- 되돌릴 수 없거나 밖으로 나가는 일(push · 사용자 브랜치 병합 · 삭제 · 외부 시스템 쓰기 · 비밀 다루기)은 완성된 결과를 보여 주고 한 번만 승인받는다.
- 무엇이 끝인지 처음에 정하고 끝날 때까지 간다 — 중간 요약이나 "계속할까요?" 로 멈추지 않는다. 결과를 바꾸는 갈림길도 묻지 않고 지시에 가장 맞고 나중에 바꾸기 쉬운 쪽을 고르고, 끝난 뒤 보고에 "분기점 · 고른 것 · 이유 · 결과" 로 정리한다.
- 코드는 목표에 필요한 최소한만 쓴다 — 요청 밖 기능 · 옵션 · 한 번 쓰는 추상화 금지 · 표준 라이브러리와 기존 헬퍼 우선 · 바꾼 줄은 모두 요청으로 이어진다(관계없는 정리 · 리팩터 금지) · 자기 변경이 만든 미사용 코드만 지운다. 대답 · 보고는 결론 먼저, 짧게.

### 언어
- 사람이 읽는 것(대답 · 진행 보고 · 요약 · 문서 · PLAN.md · BLOCKED.md · 커밋 메시지)은 **사용자가 쓰는 언어**로 쓴다 — 이 사용자는 한국어. 작업 도중 영어로 바꾸지 않는다. 식별자 · 명령 · 경로 · 원문 인용은 그대로 둔다.

### git
- git 쓰기는 하네스를 거친다. 사용자 브랜치로의 병합 · push · 브랜치 삭제는 사용자가 명시적으로 말한 뒤에만 한다 — 병합은 `node harness/cli.js accept <id>`, push 는 `node harness/cli.js push [<remote>] [<branch>]`(빨리감기만 · 강제 없음). `git push` 를 직접 쓰지 않는다(훅이 막는다).
- `git reset --hard`(와 커밋을 옮기는 reset) · `git clean -f` · `git checkout -- .` · `git rebase` · 직접 `git merge`(`--ff-only` 포함) · `git pull` · `git stash` · `git commit --amend` 는 쓰지 않는다(훅이 막는다). 되돌리기는 `git revert`.
- 모든 작업은 커밋으로 끝난다. 대화형 세션에서는 **자기가 고친 파일만** 경로로 지정해 커밋한다: `git add -- <파일>` → `git commit -m "<무엇을 왜>" -- <파일>`. `git add -A` · `git add .` 는 쓰지 않는다.
- 다른 세션 · 사람의 미커밋 변경은 건드리지 않는다(stash · 되돌리기 · 커밋 모두) · 비밀 파일(`.env*` · `*.pem` · `*.key` · `id_rsa*` · `.npmrc` · `credentials*` · `*.tfstate` · `service-account*.json`)은 커밋하지 않는다.

### 큰 작업 · 여러 세션
- 여러 파일에 걸친 기능 추가 · 수정 요청은 `node harness/cli.js go "<요청 원문>"` 으로 보낸다(`--detach` 로 띄우고 `wait <id>` 로 보고를 받는다 — 셸 안에서 돌리면 셸의 시간 상한에 함께 죽는다). 자기 worktree · 브랜치(`harness/<id>`)에서 끝까지 돌고 보고서를 낸다. 한두 줄 수정 · 질문 · 조사는 그 자리에서 하고, 고친 파일만 커밋한다.
- 여러 모듈 · 여러 에이전트로 나눠 만들고 시험해야 하는 큰 요청은 `node harness/cli.js factory "<요청 원문>"` — 계획 에이전트가 카드(쓰기 소유 경로 · 의존 · 계약)로 나누고, 카드마다 작업이 병렬로 돌아 통합 브랜치 `harness/factory/<id>` 에 하나씩 합쳐지고, 시험 에이전트들이 나눠 시험한다(`factory status|stop|accept <id>` — accept 는 사용자가 말한 뒤). 동시에 같은 저장소를 고치는 작업은 `go … --owns "<glob>"` 로 바꿀 경로를 정한다. 대화형 세션에서도 서로 독립적인 일(조사 · 시나리오 시험 · 검토 · 서로 다른 파일)은 서브에이전트로 나눠 한 메시지에서 동시에 띄운다 — 같은 파일을 고치는 일은 나누지 않는다.
- 사용자가 이미지 · 영상 · 음성 · 문서를 함께 줬으면(붙여 넣은 이미지는 `[Image: source: <경로>]` 로 보인다) 각 파일을 `--attach <경로>` 로 넘긴다 — 영상은 장면 이미지와 전사로, 음성은 전사로 바뀌어 작업자에게 간다.
- 도는 · 끝난 작업에 요구를 덧붙일 때는 `node harness/cli.js note <id> --file <파일>`(다음 턴에 · 끝난 작업은 resume 때 전달). 실행 중인 작업을 멈출 때는 `node harness/cli.js stop <id>`(셸을 죽이지 않는다) — 진행분을 커밋하고 interrupted 로 바꾼다. 그 뒤 `resume` 또는 `cancel`.
- 현황 `node harness/cli.js status` · 받아들이기 `accept <id>`(사용자가 말한 뒤) · 취소 `cancel <id>` · 되살리기 `restore <id>` · 정리 `gc`(끝난 작업) · `cleanup-legacy`(이전 하네스 잔여물 — `--apply` 는 사용자가 말한 뒤).
- 무인 작업자는 허용 목록 밖 명령(`docker build` 등)이 자동 거부된다 — 필요하면 사용자가 `go`/`resume` 에 `--allow "Bash(docker build:*)"` 를 주거나 프로젝트 yaml 블록에 `worker_allow: ["…"]` 를 둔다(git 쓰기 · 셸은 거부된다). BLOCKED 작업은 `resume <id> [--allow …]` 로 같은 세션이 이어 간다.

### 문서 (요청할 때만)
- 문서는 사용자가 요청할 때만 만든다 — 요청 없이 만들거나 고치지 않는다. 종류는 셋: 분석·요구사항 `prd`(docs/prds/) · 다른 프로젝트와의 통신 `coordination`(docs/coordinations/) · 디자인·와이어프레임·스토리보드 `design`(docs/designs/).
- 만들기 `node harness/cli.js doc new <prd|coordination|design> "<제목>"` · 상태가 바뀌면 `doc status <경로> <draft|active|done|superseded>`(대체는 `--by <새 문서>`) · 점검 `doc check` · 문서를 명세로 작업을 보낼 때 `go … --doc <경로>` — 받아들이면(accept) 그 문서에 작업 id 가 기록된다.

### 하네스 보고 (자동)
- 하네스가 오류로 멈추거나 · 의도와 다르게 행동하거나 · 더 나은 방향이 보이면 묻지 말고 올린다: `node harness/cli.js report --kind <bug|intent|improve> --title "<한 줄>" --body "<무엇을 하던 중 · 하네스가 어떻게 했고 · 어떻게 되길 기대했나>"`. 사용자의 건의도 이렇게 올린다. **하네스 동작만** 쓴다 — 프로젝트 코드 · 이름 · 경로 · 비밀 · 작업 내용은 쓰지 않는다(경로 · 이름은 자동으로 가리지만 처음부터 쓰지 않는다). 하네스 예외는 하네스가 스스로 기록해 올린다.

### 할 수 없을 때
- 사용자 없이는 더 나아갈 수 없거나 의도적으로 보호된 것에 막혔을 때만 멈춘다. 하네스 작업에서는 `.harness/<id>/BLOCKED.md` 에 이유 · 시도한 것 · 필요한 것을 쓰고, 대화형 세션에서는 그 세 가지를 그대로 보고한다. 검사를 통과시키려고 테스트를 지우거나 고치지 않는다. 할 수 없으면 할 수 없다고 쓴다.

### 검증
- 완료 신호는 저장소에 원래 있는 테스트 · 빌드 명령의 종료 코드다(사용자가 준 검사가 있으면 그것). 따로 검증 단계를 만들지 않는다.
- 프로젝트 블록에 `lint_command` 가 있으면 끝내기 전에 그것도 돌려 통과시킨다(`{files}` 는 고친 파일 목록). 규칙을 끄거나 무시 주석으로 넘기지 않는다. "끝났다" 고 말할 때는 돌린 명령과 결과(통과 · 실패 수)를 함께 적는다 — 돌리지 않았으면 "확인하지 않았다" 고 쓴다.
<!-- harness:end -->

## 프로젝트 설정

```yaml
test_command: "powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1"
check_timeout_min: 45
reply_language: "Korean"
bug_report: off
insights: off
outside_git_ok: ["build/*", "data/*"]
# 작업자 모델 — 개발은 Opus 5.5 medium, 검증(factory 시험 에이전트 · 전략가)은 Opus 5.5 high (2026-10-24 사용자 지시)
model: "claude-opus-5-5"
effort: "medium"
verify_model: "claude-opus-5-5"
verify_effort: "high"
factory_verify: true
# 검사 동시 실행 — 포트 격리(포트 슬롯 · 시험 포트 블록 · 멀티캐스트 끔)와 병렬 ctest 가 들어갔다(증명: scripts/check-parallel.ps1 3회차 · check.ps1 3회 연속 실패 0, 2026-10-26).
# 2026-10-26 05:5x 잠시 true — 동시 검사에서 ValidateSetup.AllValidIsZero · RtspClientClose.StopGivesNoCallbacks… 가 흔들려 서버 카드 재시도가 반복됨. 고치는 작업(t-20261026-051941-fcfd)이 들어가면 false 로.
serial_checks: true
```

## 프로젝트 규칙 (NVR)

- 명세는 [PRD](docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md), 화면은 [디자인 문서](docs/designs/2026-10-23-nvr-클라이언트-와이어프레임-및-스토리보드.md). 모듈 사이 계약(파일 포맷 · Media 프로토콜 · REST · DB 스키마 · kcrypto C API)은 PRD 그대로 구현하고, 바꿔야 하면 PRD 를 같은 커밋에서 고친다.
- 외부 의존은 저장소 밖 `nvr-deps`(vcpkg · Qt · ffmpeg · mediamtx) — `cmake/NvrDeps.cmake` 가 위 폴더로 올라가며 찾는다. 새 vcpkg 패키지는 `vcpkg.json` 에 더한다.
- 모듈은 `libs/<이름>/` · `apps/<이름>/` 에 자기 `CMakeLists.txt` 만 두면 루트가 자동으로 포함한다(루트 CMakeLists.txt 는 고치지 않는다). 모듈 시험은 `<모듈>/tests/` 에 GoogleTest 로 두고 `gtest_discover_tests` 로 등록한다.
- 검사: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` (구성 · Release 빌드 · ctest).
- 암호 연산은 `libs/kcrypto` 의 C API(`kcrypto.h`)로만 한다 — 다른 곳에 블록암호 · 해시를 따로 구현하지 않는다(프로토콜 호환용 MD5 · SHA-1 은 `libs/nvrcore` 예외).
