# PLAN — factory f-20261025-175149-08dd 카드 c6: O14 진단 패키지 · 비밀 심은 로그 스캔 시험

## 목표
작업 목록 O14 의 나머지(PRD R22.3 '진단 패키지')를 구현한다. `POST /api/v1/system/diagnostics {reason(필수), password?}` —
권한 system.config · 사유 없으면 400 · 감사 `system.diagnostics`(사유 · 파일 수 · 패키지 해시) · zip 내려받기 · password 를
주면 kcrypto C API 로 암호화한 형식. 계약 2 의 `app/diagnostics.cpp` 본문을 채우고 패키지 논리는 `app/diag_package.h/.cpp`.
완료 기준: `tests/integration/diagnostics_test.cpp`(제외 패턴 0 · 비밀 0 · 403 · 400 · 감사 1건) ·
`tests/integration/log_secret_scan_test.cpp`(비밀 심은 시나리오 뒤 로그 폴더 전체 + server.out 스캔 0건) · `scripts/check.ps1` 0.

## 진행
- [x] 코드 · 계약 조사(server.cpp 는 이미 `registerDiagnosticsRoutes` 를 부른다 — c1)
- [x] `app/diag_package.h` — 패키지 항목 · 암호화 형식을 머리 주석에 정의, 제외 패턴 표 API, build · configJson · camerasJson · selftestJson · writeZip/readZip · encrypt/decrypt · sha256Hex · executableDir
- [x] `app/diag_package.cpp` — 제외 표(`kRules`) · glob · stored zip 쓰기/읽기 · 로그 7일 + maskText · 형상 표/SBOM · manifest.json · kcrypto 암호화
- [x] `app/diag_package_win.cpp` · `app/diag_package_linux.cpp` — 실행 파일 폴더(플랫폼 코드는 *_win/*_linux 에만)
- [x] `app/diagnostics.cpp` · `.h` — 라우트 본문(검증 → 상태 모으기 → build → 암호화 → 감사 → 응답)
- [x] `tests/app/diag_package_test.cpp` — 단위 시험 6개
- [x] `tests/integration/diagnostics_test.cpp` — 2개
- [x] `tests/integration/log_secret_scan_test.cpp` — 1개
- [x] `scripts/check.ps1` 전체(아래 '검증' 에 결과 — 2회차 종료 코드 0)
- 남은 일: 없음(이 카드 범위). Linux 빌드는 이 PC 에서 돌려 보지 못했다 — 플랫폼 코드는 diag_package_linux.cpp 하나(/proc/self/exe)이고 나머지는 표준 C++20.

## 새로 온 사람을 위한 위치
- 라우트: `apps/nvr-server/src/app/diagnostics.cpp`(등록은 c1 의 `app/server.cpp:240`).
- 패키지 논리 · 형식 정의: `apps/nvr-server/src/app/diag_package.h`(머리 주석) · `.cpp`.
- 제외 표: `diag_package.cpp` 의 `kRules` — 시험은 `diag::excludeRules()` · `diag::excludedBy()` 로 같은 표를 본다.
- 통합 시험은 `nvrsrv_app` 을 링크하므로(apps/nvr-server/CMakeLists.txt:104) `diag::readZip` · `diag::decrypt` 를 직접 쓴다.
- 감사 조회(GET /api/v1/audit)는 관리자(admin)에게 막혀 있다(직무 분리) — 시험은 role-auditor 계정으로 본다. 응답 행의
  `detail` 은 `{"detail","reason","result"}` 를 담은 JSON 문자열이다.

## 발견
- vcpkg 에 압축 라이브러리가 없다 → stored zip(DECISIONS 1). `nvr::crc32` 가 이미 있다.
- `/system/health` 계산은 람다 안이라 재사용 불가 → diagnostics.cpp 에 같은 필드(DECISIONS 5, 공용 함수로 뺄 곳을 적었다).
- 통합 시험 프로세스는 kcrypto 를 따로 초기화해야 한다(`kc_init()` — 다른 시험들과 같다).
- c5 의 로그 마스킹으로 비밀 심은 시나리오의 로그 스캔이 이미 0건이다(log_secret_scan_test 통과).

## 범위 밖으로 남긴 것
- PRD R22.3 포함 목록의 '메트릭 스냅숏' 은 목표의 포함 목록에 없고 서버에 메트릭 저장소도 없어 넣지 않았다.
- 형상 표 · SBOM 은 지금 설치 이미지에 들어가지 않는다 — 실행 파일 옆에 놓이면 자동으로 들어간다(DECISIONS 6).
- health 계산 공용화는 api/ 영역 일(DECISIONS 5).

## 검증(이 세션에서 돌린 명령과 결과)
- 빌드: `$TEMP/build_only.ps1`(check.ps1 의 구성 + 빌드 부분) → exit=0. 첫 빌드는 새 파일 전에 구성돼 링크 실패 → 재구성 후 0.
- `build/check/bin/Release/nvr_server_app_test.exe --gtest_filter=DiagPackage*` → 6/6 통과
  (처음엔 `snapshots/a.jpg` 가 표에 안 걸려 실패 → `**/snapshots/**` 추가).
- `build/check/bin/Release/nvr_server_integration_test.exe --gtest_filter=Diagnostics*:LogSecretScan*` → 3/3 통과
  (Diagnostics 2개 약 1초씩, LogSecretScan 약 5초). 처음 실패 원인: 시험 쪽 kc_init 누락 · 관리자의 감사 조회 403 ·
  감사 행 detail 모양 — 모두 시험 쪽을 고쳤다.
- `scripts/check.ps1` 전체 1회차: exit=8 — 1019건 중 1건 실패 `RtspClientUdp.StreamsOverUdp`("UDP 를 연 mediamtx 를
  띄우지 못했다" ×3, 시험 카메라 기동 환경 문제 · 이 카드와 무관한 rtsp 영역). 단독 재실행
  `ctest -R RtspClientUdp --repeat until-fail:3` → 통과. 새 시험 9건(DiagPackage 6 · Diagnostics 2 · LogSecretScan 1)은 통과.
- `scripts/check.ps1` 전체 2회차: **exit=0, 100% tests passed, 0 tests failed out of 1019**.
