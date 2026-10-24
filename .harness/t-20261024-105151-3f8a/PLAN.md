# PLAN — c13 공급망: SBOM · 취약점 대조 · 형상 표(작업 목록 O9 · O10 · O3)

## 이번 시도(t-20261024-105151-3f8a) — 2회차
- 1회차(t-20261024-100311-a5e4, 커밋 bac26f2)는 혼자서는 428/428 통과였지만 통합 브랜치 병합 뒤 2건 실패로 되돌려졌다(9aacf19).
  - 실패: `supply_chain.sbom_missing_field` · `supply_chain.vuln_gate_fail` (통합 작업 트리 `build/check/Testing/Temporary/LastTestsFailed.log` · `LastTest.log` 로 확인).
  - 원인: 시험이 자식 powershell 출력을 파이프로 받는데, 그 출력은 콘솔 코드 페이지(949)로 인코딩된다. CP949 에 없는 '—'(U+2014)가 '?' 로 바뀌어 `-match "… — …"` 가 빗나갔다. 1회차 실행 환경은 코드 페이지가 달라 우연히 통과했다.
- 이번에 한 일: bac26f2 의 소유 경로 파일을 `git archive bac26f2 … | tar -x` 로 되살리고, `tests/supply_chain/supply_chain_test.ps1` 의 출력 대조 정규식 4곳에서 '—' 자리를 '.' 로 바꿨다(스크립트 · 다른 시험 내용은 그대로).
- 확인: 출력을 파일로 돌린(콘솔 없음, CP949) 상태에서 사례 9개 모두 rc=0, 로그에 실제로 '?' 로 바뀐 것을 확인 — 아래 "최종 결과(2회차)".

### 최종 결과(2회차)
- Git Bash 에서 `powershell -File tests/supply_chain/supply_chain_test.ps1 -Case <사례> -Work $TEMP/sc/<사례> > 로그` (사례 9개) → 모두 rc=0. `vuln_gate_fail` 로그(CP949)에서 `openssl@3.0.0 ? CVE-…` 로 바뀐 것을 확인 = 통합 브랜치 실패 재현 조건.
- 이 작업 트리(c12 까지 병합된 기준 = 1회차가 실패한 통합 브랜치와 같은 기준) 새 빌드로 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → exit=0, `100% tests passed, 0 tests failed out of 430`(supply_chain 10건 포함, 비활성 4건 제외).
- `-Release` 게이트의 상태(install() 규칙 없음 → 형상 표 단계 실패)는 1회차와 같다(DECISIONS 1).

## 목표
- O9 `scripts/sbom.ps1`: 빌드 트리의 `vcpkg.spdx.json` 모음 + `deps/sbom/*.spdx.json`(Qt · FFmpeg · MSVC 런타임 · WiX) + 우리 구성요소(R21.2) → SPDX 2.3 하나, `deps/sbom/cpe-map.json` 으로 공급자 · 라이선스 · CPE 보충, 필수 필드 검사.
- O10 `scripts/vuln-scan.ps1`: osv-scanner(v2 `scan source -L` / v1 `--sbom`) · OpenVEX(`deps/vex.json`) · 판정 안 된 High/Critical 이면 실패. osv-scanner 가 없으면 알리고 건너뜀(`-Gate` 에서는 실패).
- O3 `scripts/configuration.ps1`: 설치 이미지 → `configuration.json` · `configuration.md`(R21.3 열), 이미지의 모든 파일 = 형상 표, 개발 도구 부재 검사.
- `scripts/check.ps1 -Release`(기본 동작 그대로): ctest 뒤 `cmake --install` → configuration → sbom → vuln-scan `-Gate`.
- 시험 `tests/supply_chain/`(네트워크 없음).

## 진행
- [x] 명세 읽기(작업 목록 O3 · O9 · O10, PRD R21.2 · R21.3 · R21.5 · R22.4 — `git show 46f7450:<경로>`)
- [x] `deps/sbom/` 조각 4개(ffmpeg · qt · msvc-runtime · wix) + `cpe-map.json`, `deps/vex.json`
- [x] `scripts/sbom.ps1` · `vuln-scan.ps1` · `configuration.ps1`(UTF-8 BOM — Windows PowerShell 5.1 이 한글 문자열을 바르게 읽게)
- [x] `scripts/check.ps1 -Release`
- [x] 시험 `tests/supply_chain/`(CMakeLists · supply_chain_test.ps1 · fixtures/)
- [x] 실제 빌드 트리로 sbom(18항목 · 누락 0) · configuration(bin/Release 에서 금지 파일 36건 검출) 확인
- [x] 실제 osv-scanner v2.7.0 으로 호출 확인(아래 발견 참고)
- [ ] (다른 카드) install() 규칙 — DECISIONS 1

## 구조 · 새로 온 사람이 알아야 할 것
- `scripts/sbom.ps1 -BuildDir <빌드> -ComponentDir <이미지 또는 bin/Release> [-OutDir] [-FragmentDir] [-CpeMap] [-QtSbomDir]`
  - vcpkg: `<빌드>/vcpkg_installed/*/share/*/vcpkg.spdx.json` 의 `SPDXRef-port` 항목 → 버전에서 `#포트판` 제거, 공급자 · CPE · (NOASSERTION 이면) 라이선스는 cpe-map, 체크섬은 `SPDXRef-resource-*`(소스 아카이브 SHA512). exclude(`vcpkg-*` · gtest) 제외.
  - 조각: 패키지를 그대로 옮기고 SPDXID 만 `SPDXRef-<조각>-<원래>` 로.
  - 우리 구성요소: nvr-server.exe · kcrypto.dll(필수) · nvr-export · nvr-client · nvr-player(있으면) — 버전 = `generated/nvr_buildinfo.h` 의 제품 버전, SHA-256 = 파일.
  - Qt 설치본 sbom/ 문서는 `externalDocumentRefs`(DECISIONS 2). 쓴 LicenseRef-* 는 hasExtractedLicensingInfos 에 채운다.
  - 출력 `<OutDir>/nvr-<버전>-b<NNNN>.spdx.json`. 필수 필드(name · versionInfo · supplier · license · checksums · purl/cpe) 누락 → 종료 코드 1(파일은 남김).
- `scripts/vuln-scan.ps1 -Sbom <파일> [-Gate] [-Vex] [-OsvScanner] [-OsvResult <json>]` — `-OsvResult` 는 저장된 osv 결과로 판정(시험용). 등급: groups.max_severity(≥9 Critical, ≥7 High) → DB 등급 문자열 → 모름(=막음). 판정: not_affected · fixed 만 통과(DECISIONS 3 · 4). VEX 요건(author · timestamp · not_affected 의 이유) 어기면 실패.
- `scripts/configuration.ps1 -InstallDir <이미지> -BuildDir <빌드> [-OutDir]` — 금지 패턴(.pdb · .ilk · .exp · .lib · kcrypto_testhooks* · kcrypto_bench* · kcrypto_cavp* · kcrypto_integrity_gen* · *_test.exe · fuzz_* · gtest* · mediamtx* · ffmpeg/ffprobe/ffplay.exe), 필수(nvr-server.exe · kcrypto.dll · kcrypto.dll.hmac). 구성요소 버전 = FileVersionInfo, 서명 = Get-AuthenticodeSignature, 매니페스트 포함 = `manifest.json` 안에 `"<경로>"` 문자열(매니페스트 꼴은 R21.8 카드가 정한다).
- `check.ps1 -Release`: 산출물 `<BuildDir>/install`(이미지) · `<BuildDir>/release`(configuration.* · SBOM). 단계마다 별도 powershell 프로세스.
- 시험: `tests/supply_chain/CMakeLists.txt` 가 사례마다 `supply_chain.<사례>` 를 등록(라벨 supply_chain). `sbom_build_tree` 만 실제 빌드 트리 + nvr-deps Qt sbom 을 쓰고, 나머지는 `fixtures/`(빌드 정보 헤더 · vcpkg SPDX(OpenSSL 3.0.0 · sqlite3 · vcpkg-cmake) · osv 결과 · VEX · 깨진 조각).

## 발견
- 저장소 어디에도 `install()` 규칙이 없다 → `cmake --install` 이 아무것도 설치하지 않아 `check.ps1 -Release` 는 지금 형상 표 단계에서 실패한다(의도대로 — DECISIONS 1 에 넣어야 할 규칙을 적었다).
- osv-scanner 는 `pkg:vcpkg` · `pkg:generic` · `pkg:conan`(openssl) 을 대조하지 못한다 → C/C++ 의존 CVE 는 NVD CPE 대조가 있어야 잡힌다(DECISIONS 5, PRD 변경 필요 제안).
- 이 PC 에는 osv-scanner 가 없다 → `-Gate` 는 install 규칙이 생겨도 osv-scanner 를 PATH/OSV_SCANNER 에 둬야 통과한다.
- 실제 vcpkg 트리에 `vcpkg-cmake-get-vars` 가 있어 exclude 를 와일드카드로 바꿨다.
- 가드가 `tests/supply_chain/fixtures/build` 폴더 이름 바꾸기를 막아(대상 경로 해석) 이름을 그대로 뒀다 — .gitignore 의 `/build/` 는 루트에만 걸려 문제없다.

## 검증(명령 · 결과)
- 사례 9개 직접: `powershell -File tests/supply_chain/supply_chain_test.ps1 -Case <사례> -Work $env:TEMP\sc\<사례>` → 모두 rc=0
- 실제 빌드 트리: `-Case sbom_build_tree -BuildDir build/check -ComponentDir build/check/bin/Release -QtSbomDir <nvr-deps>/Qt/6.8.3/msvc2022_64/sbom` → rc=0, 18항목(asio · brotli · cpp-httplib · fmt · nlohmann-json · openssl 3.5.4 · pugixml · spdlog · sqlite3 · ffmpeg · MSVC 3 · qt · WiX · nvr-server · kcrypto · nvr-export)
- `scripts/configuration.ps1 -InstallDir build/check/bin/Release -BuildDir build/check` → rc=1, 금지 36건(시험 exe · fuzz_* · kcrypto_testhooks · gtest …), 커밋 · MSVC 19.42.34436.0 · baseline 기록 확인
- osv-scanner v2.7.0(TEMP): `vuln-scan.ps1 -Sbom <시험 SBOM> -OsvScanner <exe> -Gate` → rc=0, 발견 0(위 발견)
- 기준 `scripts/check.ps1`(내 시험 폴더 구성 전) → exit 0(422 시험)
- `scripts/check.ps1 -Release` · 최종 `scripts/check.ps1` → 아래 "최종 결과"

## 최종 결과
- `scripts/check.ps1 -Release` → ctest 100%(428/428, 공급망 10건 포함) 뒤 `[실패] 설치 이미지가 없다: build\check\install (install() 규칙이 없거나 …)` · exit=1 — 의도대로(DECISIONS 1).
- `scripts/check.ps1`(기본) → exit=0, 100% tests passed 0 failed out of 428(공급망 10건 포함, 부하 중 사례당 3~38초).
- 그 뒤 공급망 시험 TIMEOUT 120 → 300 으로만 바꿨다(CMake 속성, 시험 내용 그대로).

## 남은 일
- install() 규칙(다른 카드, DECISIONS 1) — 들어오면 `check.ps1 -Release` 의 형상 표 · SBOM 단계가 이미지로 돈다.
- NVD CPE 대조 · CI 일간 재대조(DECISIONS 5).
- 출시 빌드 머신의 MSVC 런타임 · 실제 WiX 버전으로 조각 갱신(DECISIONS 7).
