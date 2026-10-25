# PLAN — O14 로그 마스킹(nvrcore 로거), 두 번째 시도

## 목표
작업 목록 카드 O14 의 로그 부분을 PRD R22.3 '로그' 규칙대로 `libs/nvrcore` 로거에 구현한다(서버 · 클라이언트 · nvr-export 공용).
factory f-20261025-175149-08dd 의 카드 c5. 맡는 경로: `libs/nvrcore/include/nvrcore/log.h` · `src/log.cpp` · `src/log_mask.cpp` · `tests/log_test.cpp` · `tests/log_mask_test.cpp`.

## 배경
- 첫 시도(작업 t-20261025-175745-2407, 커밋 d494f95)는 3fe2a62 로 main 에 합쳐졌다가 861bbbb 로 되돌려졌다.
  사유: "통합 브랜치에 합친 뒤 검사 실패 1건"(하네스 출력이 잘려 어느 시험인지 남지 않았다).
- 이번 시도는 d494f95 의 libs 변경을 그대로 다시 적용하고(`git diff 40ce164 d494f95 -- libs | git apply`),
  그 사이 main 에 들어온 c1(A1, 34b8488) 위에서 전체 검사를 다시 돌려 실패 원인을 찾는다.

## 코드 위치
- `libs/nvrcore/include/nvrcore/log.h` — 공개 API: `init` · `json` · `get` + `mask(json&)` · `maskText(string_view)` · `maskText(string_view, string&)`. 이름 규칙 · 값 규칙을 헤더 주석에 적었다.
- `libs/nvrcore/src/log_mask.cpp` — 규칙 구현. `classify`(필드 이름) · `Rewriter`(바꿀 곳을 만나야 복사를 시작) · `maskUrl` · `maskSoap` · `maskAuthorization` · 16진수 런.
- `libs/nvrcore/src/log.cpp` — `MaskingFormatter`(일반 문자열 로그에 maskText 후 `%v`)를 `init` · 기본 콘솔 로거에 건다. `json()` 은 `mask()` 뒤 직렬화하고 thread_local `t_premasked` 로 포매터의 두 번째 정규화를 건너뛴다.
- 소스 · 시험은 glob 으로 모이므로 CMakeLists 는 고치지 않는다.

## 진행
- [x] 첫 시도 코드 다시 적용
- [x] 로그 파일을 읽는 다른 시험 확인(ingest_test · integration 의 logLines — event · stage 필드만 보므로 마스킹과 겹치지 않음)
- [x] scripts/check.ps1 종료 코드 0 확인(3회차)
- [x] 흔들리는 시험(맡은 경로 밖) 원인 분석 · 고칠 곳을 DECISIONS.md 6 에 기록

## 검증 기록(2026-10-25, Windows · VS 2026 · Release, 빌드 폴더 $TEMP/chk)
- 1회차 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1 -BuildDir $TEMP/chk` → 종료 코드 8.
  원인: ctest 시작 단계의 gtest 시험 목록 수집에서 `nvr_client_e2e_test.exe` 가 5초 제한을 넘겼다(`Process terminated due to timeout`, 출력 없음).
  시험을 하나도 돌리기 전의 목록 수집이고, 로그 경로와 무관한 부하 문제(같은 PC 에서 여러 factory 가 동시에 빌드 중)다.
- 2회차(같은 명령) → 종료 코드 8, `99% tests passed, 1 tests failed out of 1010`.
  실패: `EditionServer.DevServerUsesArgumentsAndMakesSelfSignedCertificate` — 출력 파일에 `server.start` 한 줄만 있고 `server.dev_self_signed` 가 없었다.
  원인은 시험의 재시도 루프가 같은 data 폴더를 다시 쓰는 것(DECISIONS.md 6). 곧바로 `ctest -C Release -R EditionServer.DevServer` → 2/2 통과.
  LogMask 10건 · Log 2건은 이 회차에도 모두 통과.
- 3회차(같은 명령) → **종료 코드 0, `100% tests passed, 0 tests failed out of 1010`**.

## 남은 일 · 알림
- 진단 패키지(`POST /system/diagnostics`)와 '비밀을 심은 통합 시험 뒤 전체 로그 스캔'은 c6 · 통합 카드의 몫이다.
- rtsp/ · onvif/ 로그 지점은 고치지 않았다 — `get()` 포매터가 걸러 준다.
- Linux 빌드는 이 PC 에서 돌리지 않았다. 표준 C++20 · spdlog 공개 API 만 썼고 플랫폼 분기는 없다.
