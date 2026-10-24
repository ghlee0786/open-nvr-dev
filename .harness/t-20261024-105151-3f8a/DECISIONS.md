# 결정 기록 — c13 공급망(O9 · O10 · O3)

## 1. 설치 이미지를 만들 install() 규칙이 저장소에 없다 — 어떻게 하나
- options: ① `check.ps1 -Release` 가 `cmake --install` 결과를 그대로 쓰고, 비어 있으면 형상 표 단계에서 실패 ② install 규칙이 없을 때 bin/<구성> 을 복사해 이미지를 흉내 낸다 ③ 소유 밖 CMakeLists 에 install() 을 넣는다
- chosen: ① — 이미지가 없거나 비었거나 `nvr-server.exe` · `kcrypto.dll` · `kcrypto.dll.hmac` 이 없으면 `configuration.ps1` 이 "install() 규칙이 없거나…" 로 실패한다.
- why: ③ 은 소유 밖(루트 · apps/* · libs/* 의 CMakeLists.txt · cmake/). ② 는 시험 빌드의 bin 에 시험 exe · `kcrypto_testhooks.dll` · gtest · .pdb 가 섞여 있어 걸러 내면 "개발 도구 부재 검사" 가 뜻을 잃는다(실제로 bin/Release 를 넣으면 36건을 잡는다).
- effect: 지금은 `check.ps1 -Release` 가 형상 표 단계에서 실패한다(기본 `check.ps1` 은 그대로). **다른 곳이 바뀌어야 함**: 출시 구성요소의 install 규칙 — `apps/nvr-server/src/app/CMakeLists.txt`(`install(TARGETS nvr-server RUNTIME DESTINATION .)`), `libs/kcrypto/CMakeLists.txt`(`install(TARGETS kcrypto RUNTIME DESTINATION .)` + `install(FILES $<TARGET_FILE:kcrypto>.hmac DESTINATION .)`, `kcrypto_testhooks` · `kcrypto_bench` · `kcrypto_cavp` · `kcrypto_integrity_gen` 은 넣지 않음), `apps/nvr-export/CMakeLists.txt`(`install(TARGETS nvr-export …)`), 런타임 DLL(vcpkg 의 OpenSSL · spdlog · fmt · sqlite3 등 — `install(RUNTIME_DEPENDENCY_SET …)` 또는 `$<TARGET_RUNTIME_DLLS:…>`, FFmpeg DLL 은 nvr-export 용), MSVC 런타임(`InstallRequiredSystemLibraries`). 넣으면 이 스크립트들은 고칠 것 없이 동작한다.

## 2. Qt 설치본의 sbom/*.spdx.json 을 어떻게 "그대로 병합" 하나
- options: ① 설치본 문서의 패키지(모듈당 100여 개)를 모두 옮긴다 ② 수동 조각 `deps/sbom/qt.spdx.json`(qt 6.8.3 · CPE · Qt6Core.dll 해시)을 구성요소로 쓰고, 설치본 문서는 `externalDocumentRefs`(문서 네임스페이스 + SHA1)로 고치지 않고 묶는다
- chosen: ②
- why: 설치본 문서의 qtbase 항목은 versionInfo 가 커밋 해시(`c07c2d5a+HEAD`) · 라이선스 NOASSERTION · 체크섬 없음이라 필수 필드 검사(R22.4)를 통과하지 못하고 CVE 대조에도 못 쓴다. 외부 문서 참조는 SPDX 가 다른 문서를 바꾸지 않고 포함하는 표준 방식이다.
- effect: `sbom.ps1 -QtSbomDir <Qt>/msvc2022_64/sbom` 이면 참조가 붙는다(check.ps1 -Release 는 nvr-deps 의 Qt 를 넘긴다). 모든 패키지를 옮기려면 sbom.ps1 의 ② 부분에 Qt 문서를 조각처럼 읽고 필수 필드 검사 대상을 나누면 된다.

## 3. 판정(VEX)이 끝난 것으로 보는 status
- options: ① not_affected · fixed 만 ② affected(+ action_statement)도 판정으로 본다
- chosen: ① — affected · under_investigation 인 High · Critical 은 게이트를 막는다. not_affected 는 justification 또는 impact_statement(이유), 문서 author(판정자), timestamp(날짜)가 없으면 VEX 자체를 거부한다.
- why: "판정 안 된 High · Critical 이면 실패" 를 가장 보수적으로 읽었다. 도달 가능한 High 를 안고 출시하는 것은 사람이 VEX 를 고쳐 명시적으로 결정할 일이다.
- effect: 바꾸려면 `scripts/vuln-scan.ps1` 의 `$blocking` 식의 status 목록에 "affected" 를 더한다.

## 4. 등급을 모르는 발견(max_severity · DB 등급 둘 다 없음)
- options: ① High 로 보고 막는다 ② 막지 않는다
- chosen: ①
- why: 모르는 것을 통과시키면 게이트가 새는 곳이 된다. VEX 로 판정하면 풀린다.
- effect: `vuln-scan.ps1` 의 `@("CRITICAL", "HIGH", "UNKNOWN")` 에서 UNKNOWN 을 빼면 바뀐다.

## 5. NVD CPE 보충 대조(R22.4 "NVD CPE 보충")
- options: ① 이번에 NVD API 대조를 넣는다 ② CPE 는 SBOM 에 싣기만 하고 대조는 osv-scanner 만
- chosen: ②
- why: 카드 할 일은 osv-scanner `--sbom` · OpenVEX · 게이트이고, NVD 대조는 네트워크 · API 키(속도 제한)가 필요해 시험(네트워크 없음)으로 확인할 수 없다.
- 확인한 것(중요): osv-scanner v2.7.0 을 TEMP 에 받아 시험 SBOM(OpenSSL 3.0.0)에 돌려 보니 `pkg:vcpkg/...` 는 "Invalid PURL", `pkg:generic/...` 은 "local/unscannable" 로 걸러져 **발견 0건**이었다. `pkg:conan/openssl@3.0.0` 으로 바꿔도 0건(OSV 의 ConanCenter 에 OpenSSL 기록이 없다). 즉 osv-scanner 만으로는 C/C++ 의존(OpenSSL · Qt · FFmpeg · SQLite …)의 CVE 를 잡지 못하고, 지금 잡히는 것은 NuGet PURL 인 WiX 항목 정도다. 게이트 로직(등급 · VEX · 차단)은 osv 결과 JSON 꼴이면 그대로 쓰인다.
- effect: **PRD 변경 필요(또는 후속 카드)**: R22.4 · "CVE 대조" — 이유: OSV 가 C/C++ 패키지를 PURL 로 다루지 않아 osv-scanner 단독 대조는 사실상 비어 있다. 제안: "NVD CPE 보충" 을 필수 단계로 올려, `vuln-scan.ps1` 이 SBOM 의 cpe23Type 으로 NVD API 2.0(`/rest/json/cves/2.0?virtualMatchString=<cpe>`, API 키는 CI 비밀)을 조회해 osv 결과와 같은 꼴(packages · groups · max_severity)로 합친 뒤 같은 게이트에 넣는다. CI 일간 재대조(O10)와 함께 하면 된다.

## 6. 출시 제품에 넣지 않는 vcpkg 포트
- options: ① vcpkg 산출물을 모두 넣는다 ② `cpe-map.json` 의 exclude(와일드카드)로 빌드 도우미 · 시험 프레임워크를 뺀다
- chosen: ② — `vcpkg-*`(vcpkg-cmake · vcpkg-cmake-config · vcpkg-cmake-get-vars) · `gtest`.
- why: 빌드 도우미는 제품에 없고 필드도 비어 있다(실제 빌드 트리 시험이 vcpkg-cmake-get-vars 로 잡았다). gtest 는 R21.2 "밖"(시험 도구).
- effect: exclude 목록만 고치면 된다. 새 vcpkg 포트가 cpe-map.json 에 없으면 경고만 하고(PURL 은 vcpkg 가 준다) CPE 없이 넣는다.

## 7. MSVC 런타임 · WiX 조각의 값
- options: ① 고정값(버전 · 해시)을 조각에 적는다 ② sbom.ps1 이 빌드 머신에서 찾아 계산한다
- chosen: ① — MSVC 는 이 PC 의 VS 2022 재배포 런타임 14.42.34433(vcruntime140 · vcruntime140_1 · msvcp140), WiX 는 아직 설치 패키지 카드가 없어 잠정값 WixToolset.Util.wixext 6.0.2(nuget.org 의 .nupkg SHA-256).
- why: PRD 가 "수동 조각" 이라 했고, 조각이 고정돼야 시험이 네트워크 · 머신과 무관하다.
- effect: 출시 빌드 머신의 런타임 · 실제 WiX 버전이 정해지면 `deps/sbom/msvc-runtime.spdx.json` · `wix.spdx.json` 을 같은 커밋에서 고친다(조각의 comment 에 적었다).

## 8. 형상 표에서 구성요소를 정하지 못한 파일
- options: ① 실패 ② "미분류" 로 표에 남기고 경고
- chosen: ② — 이름 규칙: nvr-server* → 서버, kcrypto* → 암호 모듈, nvr-client* · nvr-player* · nvr-export*, manifest.* · *.msi · *.nvrpkg → 설치 · 업데이트 패키지, 그 밖 *.dll · plugins/ · translations/ → 제3자 런타임.
- why: install 규칙 · 설정 기본값 파일은 다른 카드가 넣는다 — 그때마다 게이트가 깨지면 병렬 작업이 막힌다. 표에서 파일을 빼지는 않으므로 "패키지 파일 목록 = 형상 표" 는 지켜진다.
- effect: `configuration.ps1` 의 `Get-Component` 에 규칙을 더하거나 경고를 오류로 바꾸면 된다.

## 9. (2회차) 자식 출력의 코드 페이지 때문에 깨진 시험 대조를 어떻게 고치나
- options: ① 시험 정규식에서 CP949 에 없는 문자('—') 자리를 '.' 로 둔다 ② 시험이 `[Console]::OutputEncoding` 을 UTF-8 로 바꾼다 ③ 스크립트 메시지에서 '—' 를 뺀다
- chosen: ①
- why: ② 는 콘솔이 붙어 있으면 그 콘솔 전체(ctest · 부모)의 코드 페이지를 바꾸고, 콘솔이 없을 때(하네스)는 동작이 달라 결과가 환경에 따라 갈린다. ③ 은 사람이 읽는 메시지를 시험 때문에 바꾼다. ① 은 무엇을 알리는지(항목 · 등급 · CVE)는 그대로 확인한다.
- effect: 새 출력 대조를 쓸 때 '—' · '…' 같은 CP949 밖 문자는 정규식에 넣지 않는다. 출력 전체를 UTF-8 로 받으려면 Invoke-Script 를 파일 출력(-File 대신 결과 JSON) 방식으로 바꾸면 된다.
