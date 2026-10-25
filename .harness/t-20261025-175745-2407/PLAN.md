# PLAN — O14 로그 마스킹(nvrcore 로거)

## 목표
작업 목록 카드 O14 의 로그 부분을 PRD R22.3 '로그' 규칙대로 `libs/nvrcore` 로거에 구현한다(서버 · 클라이언트 · nvr-export 공용).
factory f-20261025-175149-08dd 의 카드 c5. 맡는 경로: `libs/nvrcore/include/nvrcore/log.h` · `src/log.cpp` · `src/log_mask.cpp` · `tests/log_test.cpp` · `tests/log_mask_test.cpp`.
진단 패키지(`POST /system/diagnostics`)는 c6 카드라 여기서 하지 않는다.

## 코드 위치
- `libs/nvrcore/include/nvrcore/log.h` — 공개 API: `init` · `json` · `get` + 새 `mask(json&)` · `maskText(string_view)` · `maskText(string_view, string&)`. 이름 규칙 · 값 규칙을 헤더 주석에 적었다.
- `libs/nvrcore/src/log_mask.cpp` — 규칙 구현. `classify`(필드 이름) · `Rewriter`(바꿀 곳을 만나야 복사를 시작하는 지연 복사) · `maskUrl` · `maskSoap` · `maskAuthorization` · 16진수 런.
- `libs/nvrcore/src/log.cpp` — `MaskingFormatter`(일반 문자열 로그에 maskText 후 `%v`) 를 `init` · 기본 콘솔 로거에 건다. `json()` 은 `mask()` 뒤 직렬화하고, thread_local `t_premasked` 로 포매터의 두 번째 정규화를 건너뛴다.
- 소스는 `nvr_glob_sources` 가 모으고 시험은 `nvr_glob_tests` 가 모으므로 CMakeLists 는 고치지 않았다.

## 진행
- [x] log.h API · 규칙 주석
- [x] log_mask.cpp 구현(할당: 바꿀 것이 없으면 0, 문자열 값은 thread_local 버퍼와 swap)
- [x] log.cpp 포매터 · json() 연결
- [x] 시험: `log_mask_test.cpp`(이름 · 대소문자 · 접미/접두 · key 계열 경계 · 중첩 · 배열 · URL(포트 · IPv6 · 퍼센트 인코딩 · 인코딩 안 된 '@') · UsernameToken · Authorization · 64/63자 16진수 · 깨끗한 줄 불변) · `log_test.cpp` 에 파일 통합 시험(심은 비밀 0건 · JSON 유효)
- [x] 빌드 · nvrcore_test 통과
- [x] scripts/check.ps1 종료 코드 0

## 결정
DECISIONS.md 참조(포매터 방식 · json 줄 재정규화 생략 · key 계열 규칙 · 표기).

## 검증 기록(2026-10-25, Windows · VS 2026 · Release)
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1 -BuildDir $env:TEMP\chk`
  → 종료 코드 0, `100% tests passed, 0 tests failed out of 988`(Disabled 1 · Skipped 1 은 원래부터).
  기본 `build/check` 대신 $TEMP 를 쓴 것은 작업 경로 밖 쓰기 제한 때문이다(결과는 같다).
- `$env:TEMP\chk\bin\Release\nvrcore_test.exe --gtest_filter=Log*` → 12개 통과(LogMask 10 · Log 2, 기존 `Log.WritesOneJsonLinePerCall` 포함).
- Linux 빌드는 이 PC 에서 돌리지 않았다. 표준 C++20 · spdlog 공개 API 만 썼고 플랫폼 분기는 없다.

## 남은 일 · 알림
- 처음에 생성기를 잘못 골라(VS 2022) 작업 트리 안에 실패한 구성 폴더 `build/check` 가 남았다. 쓰기 제한으로 지우지 못했다 — `build/` 는 빌드 산출물 폴더라 커밋되지 않지만, 정리하려면 `Remove-Item -Recurse build/check`.
- 진단 패키지(`POST /system/diagnostics`)와 '비밀을 심은 통합 시험 뒤 전체 로그 스캔'은 c6 · 통합 카드의 몫이다.
- rtsp/ · onvif/ 로그 지점은 고치지 않았다 — `get()` 포매터가 걸러 준다.
