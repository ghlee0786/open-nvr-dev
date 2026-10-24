# DECISIONS — c12 docs/cert 골격 · 변경 분류(O18 · O5)

## 1. security-paths.txt 에서 "vcpkg.json 의 openssl 줄" 같은 줄 단위 조건을 어떻게 적나
- options: ① 파일 단위 glob 만(vcpkg.json 전체를 후보로) ② `<glob> :: <줄 정규식>` — 바뀐 줄이 정규식에 맞을 때만 후보 ③ 별도 설정 파일(JSON)
- chosen: ② + `[구역]` 머리(초안 · 출력의 근거 칸에 나오는 이름)
- why: PRD R21.6 · 작업 목록 O5 가 "vcpkg.json 의 openssl 줄" 을 명시한다. ①은 spdlog 버전만 바꿔도 S1 후보가 되어 사람이 매번 걸러야 한다. 한 줄 문법이라 목록이 텍스트 파일 그대로 읽힌다.
- effect: `vcpkg.json :: openssl` 은 cpp-httplib 의 `"openssl"` 기능 줄에도 맞는다(TLS 관련이라 의도한 동작). 바꾸려면 `scripts/classify-changes.ps1` 의 `Read-SecurityPaths` · `Get-Reasons` 와 `tests/cert_classify/expected/*` 를 함께 고친다.

## 2. 보안기능 경로 목록의 범위(작업 목록 예시 밖 경로를 넣을지)
- options: ① 작업 목록 예시만(kcrypto · nvrtls · nvrstore keys* · auth · api · vcpkg openssl) ② R21.6 S1 정의(인증 · 세션 · 권한 · 감사 · 암호 · TLS · 무결성 · 업데이트 · 관리 IP · 비밀번호 정책)에 닿는 경로를 더 넣음
- chosen: ② — 예시 + `libs/nvrstore/src/kwk_*`(KWK 공급자) · `nvrstore/include/nvrstore/keys*` · `block*`(녹화 레코드 암호 · 변조 탐지) · `media/ticket*`(OPEN 티켓) · `cluster/**`(노드 간 mTLS · 권한 회수 확인) · `tools/nvr-sign/**` · `libs/nvrcore/**/integrity*`(O6 이 만들 이름) · 출시 형상 강제(`CMakePresets.json` · `cmake/NvrOptions.cmake` · `cmake/NvrReleaseGuard.cmake`) · 목록 자신
- why: PRD 예시 끝이 "…" 이고 S1 정의가 더 넓다. 후보는 사람이 최종 분류하므로 넓게 잡는 쪽이 놓치는 쪽보다 안전하다.
- effect: `media_server.cpp` · `db/` 의 보안 설정 테이블(O7) 등은 넣지 않았다 — 변경이 잦아 후보가 너무 많아진다. 넣으려면 `docs/cert/security-paths.txt` 에 줄을 더하고, `tests/cert_classify/samples/release.diff` 가 그 경로를 건드리면 기대값도 고친다.

## 3. 출시 태그 이름 규칙
- options: ① `v<X.Y.Z>`(빌드 번호는 태그 메시지) ② `v<X.Y.Z>-b<NNNN>` ③ 규칙을 정하지 않음
- chosen: ① — `docs/cert/README.md` 2절
- why: 형상 관리 규칙(O18 README)에 태그 규칙이 필요하다. 제품 버전 하나에 출시 빌드 하나이므로 버전만으로 유일하고, 빌드 번호는 형상 표(R21.3)에 있다.
- effect: `classify-changes.ps1` 은 태그 이름을 해석하지 않고 git 참조로만 쓰므로 규칙을 바꿔도 스크립트는 그대로다. README 2절 · changes/README.md 예시만 고친다.

## 4. 개발환경 보안 자체 점검목록 대응을 어디에 두나
- options: ① 새 파일 `docs/cert/dev-environment-checklist.md` ② `docs/cert/README.md` 의 절
- chosen: ② (README 5절)
- why: 이 작업의 쓰기 소유 경로에 새 파일이 없다(README · security-paths · evaluation-config · requirements-map · consulting/** · changes/** 만). 원문(84개 중 1단계 48개)도 아직 없어 영역별 표 하나면 충분하다.
- effect: 원문을 받아 항목별 표가 커지면 별도 파일로 옮기고 README 문서 표 · `tests/cert_classify/run_docs_test.ps1` 의 필수 목록에 더한다.

## 5. 54개 항목 원문이 없을 때 requirements-map.md 의 형태
- options: ① 항목을 추정해 채움 ② 확인한 조항(2차 출처) ↔ R · 제품 보안기능 영역 ↔ R · 빈 54행 표
- chosen: ②
- why: PRD 가 54개 목록을 [확인 필요] 로 둔다. 추정한 항목 이름을 제출물 바탕에 넣으면 틀린 대응이 굳는다.
- effect: 원문(부록 A 질의 4 답)을 받으면 3절의 54행을 채운다. 3.1.1 · 4.2.1 은 PRD 에 내용이 없어 [확인 필요] 로 두었다.

## 6. O18 완료 기준 "PRD 링크가 맞음" 의 시험
- options: ① `node harness/cli.js doc check` 만 ② ctest 로 docs/cert 링크를 직접 검사
- chosen: ② 를 더함(ctest `cert.docs`) — ①도 돌려 통과를 확인했다
- why: `doc check` 는 docs/prds · coordinations · designs 만 훑고 docs/cert 는 보지 않는다(harness/lib/docs.js `scan`). 그래서 docs/cert 의 상대 링크 · 필수 파일 · README 의 `../prds/2026-10-23-nvr-요구사항-및-아키텍처.md` 링크를 `tests/cert_classify/run_docs_test.ps1` 이 본다.
- effect: 다른 카드가 docs/cert 아래에 깨진 링크를 넣으면(예: O16 의 `docs/cert/fuzz/`) 이 시험이 실패한다 — 의도한 동작. 필수 파일을 바꾸면 `$required` 를 고친다.
