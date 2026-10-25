# PLAN — t-20261025-175732-af54 (factory f-20261025-175155-3c17 카드 c1: O6 매니페스트 검사 범위 own · lgpl · 판정)

## 목표
PRD R21.8 '무결성 검사 범위' 를 libs/nvrintegrity · apps/nvr-sign 에 넣는다(계약 [A] · [B]). NOTICE 에 절 하나. PRD 는 고치지 않는다(c3 몫).

## 진행
- [x] apps/nvr-sign: manifest format 2(파일마다 "scope":"own"|"lgpl"), `--lgpl <glob>`(여러 번) · 기본 lgpl 규칙 · `--no-default-lgpl`, 머리 주석 · usage 갱신. 서명 방식 · 저장소 안 출시 키 거부는 그대로.
- [x] libs/nvrintegrity: format 1 · 2 읽기(1 은 모두 own), Report.signature_ok · issues(FileIssue) · product_version · channel · key_id · ownIntact() · lgplModified(), Scope · Profile · parseProfile · profileName · Verdict · judge, IntegrityService(Mode) 생성자. 해시 · 서명은 kcrypto C API 만.
- [x] NOTICE: "제품 무결성 검사와 LGPL 라이브러리 교체" 절 추가(Q49 답 뒤 확정이라고 명시). 다른 절은 손대지 않음.
- [x] 시험(libs/nvrintegrity/tests/integrity_service_test.cpp 의 ScopeTest · ProfileTest) — 기존 IntegrityTest 8개도 통과.
- [x] scripts/check.ps1 전체 (결과는 아래 "검증")

## 코드 위치
- `libs/nvrintegrity/include/nvrintegrity/integrity_service.h` — 공개 API(계약 [B]).
- `libs/nvrintegrity/src/integrity_service.cpp` — `verifyInstall`: kc 상태 → 매니페스트 · 서명(kc_ecdsa_p256_verify) → 개발 키 · strict 거부 → format(1|2) · channel · key_id · 제품 버전 · 항목 검증(잘못되면 전체 형식 오류) → `signature_ok=true` → 파일별 missing/modified → 매니페스트에 없는 파일 = Own unexpected. `judge` · `parseProfile` 등도 여기.
- `apps/nvr-sign/src/main.cpp` — `globMatch` · `defaultLgplNames` · `isLgpl` 와 인자 해석.
- `libs/nvrintegrity/tests/CMakeLists.txt` — 시험만 OpenSSL::Crypto · nlohmann_json 링크(format 1 매니페스트를 시험이 직접 서명, DECISIONS 6).
- `NOTICE` 끝 절.

## 시험이 확인하는 것(ScopeTest)
- DefaultRulesClassifyLgplAndOwn: format 2, bin/avutil-60.dll · bin/plugins/platforms/qwindows.dll = lgpl, exe · dll · 리소스 = own, Pass, channel · key_id · product_version 채움.
- OwnTamperRefusesInBothProfiles: 실제 exe · dll · 리소스 1바이트 → Own modified → Standard · Certified Refuse.
- LgplTamperIsModifiedInStandardRefusedInCertified: lgpl 두 파일 1바이트 → Lgpl modified · 두 해시(64자, 다름) → Certified Refuse · Standard Modified.
- PlantedDllIsOwnUnexpected: 새 bin/avcodec-62.dll(LGPL 같은 이름) → Own unexpected → Refuse.
- LgplDeletedIsLgplMissing: Lgpl missing(expected 있음 · actual 없음) → Standard Modified · Certified Refuse.
- Format1ManifestIsAllOwn: format 1 받음 · lgpl 이름 파일 변조도 Own → Refuse. format 3 · 모르는 scope 는 signature_ok=false.
- LgplOptionAndNoDefault: `--lgpl "SHARE/defaults/*.json"` · `--lgpl NVR-SERVER.EXE`(대소문자 무시), `--no-default-lgpl`, `--no-default-lgpl --lgpl "avutil*"`, 값 없는 `--lgpl` → 사용법 오류.
- StrictServiceRejectsDevChannel: IntegrityService(Mode::Strict) 가 dev 매니페스트 → signature_ok=false · issues 비어 있음 · Refuse.
- ProfileTest.ParseAndName: 오류 값("", "Standard", "CERTIFIED", 앞뒤 공백, "strict", "modified", 개행) 거부.

## 검증(이 세션에서 실행)
- 구성: `cmake -S . -B build/check -G "Visual Studio 17 2022" -A x64 -DNVR_DEPS=<nvr-deps>` → 0
- `cmake --build build/check --config Release --target nvrintegrity_test nvr-sign` → 0(경고 · 오류 없음)
- `ctest --test-dir build/check -C Release -R "IntegrityTest|ScopeTest|ProfileTest" --output-on-failure` → 17/17 통과
  (처음 한 번 scopeOf 가 임시 json 의 참조를 돌다 실패 → 지역 변수로 고친 뒤 통과)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 결과는 아래 줄에 적는다.
  - 종료 코드 0 — "100% tests passed, 0 tests failed out of 986"(Disabled 4개 · Skipped 1개 EditionServer.InstalledServerAcceptsOnlyConfig 는 원래 그런 시험). 다른 작업자와 vcpkg 잠금을 나눠 써 약 40분 걸림.

## c3 에 넘길 계약 변경(PRD 에 적을 것)
- 기본 lgpl 규칙에 Linux FFmpeg 의 `lib<이름>*.so*` 를 더했다(DECISIONS 2).
- `--lgpl` glob 은 '/' 가 있으면 상대 경로, 없으면 파일 이름에 맞춘다(DECISIONS 1).
- 잘못된 항목 · 모르는 format/scope 는 signature_ok=false(DECISIONS 4), 폴더를 끝까지 못 훑으면 FileIssue{".", Own, "unexpected"}(DECISIONS 5).
- Report.product_version · channel · key_id 는 signature_ok 일 때만 채운다.

## 남은 일
- 없음(이 카드 범위). 서버 시동 · 운영 중 판정 사용 · 감사 `integrity.third_party_modified` · "비평가 구성" 표시는 c3.
- Linux 빌드는 이 PC 에서 돌리지 않았다(표준 라이브러리 · OpenSSL 만 썼고 플랫폼 분기 없음).
