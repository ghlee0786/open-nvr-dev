# PLAN — c12 docs/cert 골격 · 변경 분류(작업 목록 O18 · O5)

## 목표

- O18: `docs/cert/` 골격 — `README.md`(형상 관리 규칙) · `security-paths.txt` · `evaluation-config.md`(R21.4 구성도 · 인터페이스 목록) ·
  `requirements-map.md`(54개 항목 ↔ R) · `consulting/`(부록 A 질의서 · 답 칸) · `changes/` · 개발환경 보안 자체 점검목록 대응.
  PRD 링크는 `../prds/2026-10-23-nvr-요구사항-및-아키텍처.md`.
- O5: `docs/cert/security-paths.txt` + `scripts/classify-changes.ps1`(두 태그/커밋 사이 diff → S1 후보 목록 · `docs/cert/changes/<버전>.md` 초안).
- 시험: `tests/cert_classify/`(ctest, 고정 샘플 diff → 기대 분류 결과 비교, `powershell -NoProfile`).

명세: PRD = main 커밋 46f7450 의 `docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md`(R21 · R22 · 부록 A · 완료 기준 1단계 후속 10),
작업 목록 = 같은 커밋 `docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md`(O5 · O18). `git -C D:\workspace_cpp\nvr show 46f7450:<경로>` 로 읽었다.

## 진행

- [x] 명세 읽기(R21.1~R21.8 · R22.1 · 부록 A · Q6 · 1단계 후속 완료 기준 10)
- [x] `docs/cert/security-paths.txt`
- [x] `scripts/classify-changes.ps1`
- [x] `tests/cert_classify/`(CMakeLists · run_test.ps1 · 샘플 diff · 기대 결과)
- [x] `docs/cert/README.md`(형상 관리 규칙 + 5절 개발환경 보안 자체 점검목록 대응 — 새 파일은 소유 경로 밖이라 README 절로) ·
      `evaluation-config.md` · `requirements-map.md` · `consulting/README.md` · `consulting/questionnaire.md` · `changes/README.md`
- [x] 시험 실행(아래 "실행 기록")

## 파일

- `docs/cert/security-paths.txt` — 보안기능 경로 목록(구역 · glob · `:: 줄 정규식`)
- `scripts/classify-changes.ps1` — 분류 · 초안(UTF-8 BOM 필수: PS 5.1 이 BOM 없는 스크립트를 CP949 로 읽는다)
- `tests/cert_classify/CMakeLists.txt` — ctest `cert.classify` · `cert.docs`(PowerShell 없으면 넣지 않음)
- `tests/cert_classify/run_classify_test.ps1` — 샘플 diff 2개 → 기대 분류(`expected/*.txt`) · 기대 초안(`expected/release.md`, 날짜 줄은 자리 표시로 바꿔 비교) ·
  덮어쓰기 보호 · `-Force` · 버전 경로 검사
- `tests/cert_classify/run_docs_test.ps1` — docs/cert 필수 파일 · 상대 링크 · README 의 PRD 링크
- `tests/cert_classify/samples/release.diff` — 수정 · 추가 · 삭제 · 이름 바꿈(보안 경로 밖으로) · 바이너리 · 한글 경로 · 본문의 `--- ` · `-++ b/` 줄 · vcpkg openssl 줄

## 새로 온 사람을 위한 안내

- 분류 스크립트는 diff 를 한 가지 파서로 읽는다. git 모드(`-From/-To`)는 `git -c core.quotePath=false diff -U0 --find-renames` 출력을,
  시험 모드(`-DiffFile`)는 파일 내용을 같은 파서에 넣는다 → ctest 는 파서 · 경로 대조 · 초안 생성을 모두 덮는다.
- `security-paths.txt` 문법: `[구역]` 머리 · `<glob>` · `<glob> :: <줄 정규식>`(바뀐 줄이 정규식에 맞을 때만 후보) · `#` 주석.
  glob 은 저장소 루트 기준, `**` = `/` 포함 임의, `*` = `/` 제외 임의, `?` = `/` 제외 한 글자, 대소문자 무시.
- 출력(표준 출력): 파일마다 `S1 후보<TAB>경로<TAB>구역(패턴); …` 또는 `기타<TAB>경로`, 경로 순. 초안은 `docs/cert/changes/<버전>.md`,
  이미 있으면 `-Force` 없이는 덮지 않는다(사람이 분류를 적은 기록 보호).

## 검증(명령 · 결과)

결과는 아래 "실행 기록" 에 적는다.

## 실행 기록

- `powershell -NoProfile -ExecutionPolicy Bypass -File tests/cert_classify/run_classify_test.ps1 -Root . -Work $TEMP\c12\work` → `cert_classify: 통과`, 종료 0.
- 음성 확인: 기대값 한 줄(recindex.cpp 를 S1 후보로)을 바꾼 사본으로 돌림 → `실패 — release 분류: 9번째 줄`, 종료 1.
- `run_docs_test.ps1 -Root .` → `cert_docs: 통과`. 음성 확인: docs/prds 가 없는 사본 루트 → 깨진 PRD 링크 6건, 종료 1.
- git 모드: `classify-changes.ps1 -From HEAD~12 -To HEAD -Version git-test -OutFile $TEMP\...` → 바뀐 파일 71(= `git diff --name-only` 71), S1 후보 20(keys · kwk_* · nvrtls 등).
- `node harness/cli.js doc check` → `관리 문서 4 · 첨부 1 · 문제 없음`(docs/cert 는 이 검사 대상 밖 — DECISIONS 6).
- `scripts/check.ps1`(전체, 다른 빌드와 동시에) → 종료 8: 397 중 2 실패 —
  `MediaServerTest.LiveLatencyP99IsRecorded`(p99 182887 ≥ 100000 µs) · `RtspClientAuth.CredentialsAndFastReconnectCache`(`streaming(ev)` false).
  둘 다 이 작업이 건드리지 않은 media · rtsp 시험이고, 같은 빌드에서 바로 다시 돌리면 통과(`ctest -R "LiveLatencyP99IsRecorded|CredentialsAndFastReconnectCache|^cert\."` → 4/4 통과).
  부하 때 흔들리는 기존 시험으로 본다. `cert.classify` · `cert.docs` 는 전체 실행에서도 통과.

## 남은 일

- O6(무결성) · O7(설정 MAC) 이 파일을 만들면 `security-paths.txt` 에 그 경로를 더한다(지금은 작업 목록에 적힌 이름 `tools/nvr-sign/**` ·
  `libs/nvrcore/**/integrity*` 만 미리 넣었다).
- 54개 항목 원문 · 개발환경 보안 자체 점검목록 원문은 확보되지 않았다(PRD [확인 필요]) — 받으면 `requirements-map.md` ·
  `dev-environment-checklist.md` 의 빈 칸을 채운다.
