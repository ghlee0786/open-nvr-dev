# PLAN — c4 `nvr-server --validate-setup`(설치 관리자 즉시 검사, PRD R22.13 · 작업 목록 O25 중 이 명령만)

## 목표
설치 관리자(installer/server/open-nvr-server.iss)가 임시 폴더에 풀어 부르는 `nvr-server --validate-setup <값 JSON> --out <결과 JSON>` 을
구현한다. 검사 규칙은 실행 파일 한 곳(app/setup_checks.*)에 두고, 결과 등급 · 사유는 BuiltinServerChecks 와 같은 뜻으로 맞춘다.
`--setup` · `--print-setup` · 응답 파일 · 조인 토큰(만료 · 지문)은 이 카드 밖이다.

## 진행
- [x] 계약 확인: installer/common/code.iss `ExeValidate`(결과 `{"items":[{key,result,reason}]}` · 0 통과 · 1 항목 실패 · 결과 파일 없으면 기본 검사로 대신) · `ValuesJson`(모든 값이 문자열, `Scope` 포함) · `BuiltinServerChecks` · messages.iss `V_*` · `F_*`
- [x] `app/setup_checks.h` · `setup_checks.cpp`(공용) · `setup_checks_win.cpp` · `setup_checks_linux.cpp`(NTFS · 드라이브 비교 · 시스템 드라이브 · UTF-8 명령줄)
- [x] `app/validate_setup.cpp` — 인자 · 값 JSON 읽기 · 결과 JSON 쓰기 · 종료 코드
- [x] 시험 `tests/app/validate_setup_test.cpp`(프로세스 안 13건) · `validate_setup_exe_test.cpp`(실행 파일을 자식 프로세스로)
- [x] installer: `open-nvr-server.iss`(화면 상태 검사 `ChkPwConfirm` · 빈 비밀번호 칸 · NTP [시험]), `tests/run-tests.ps1`(실제 실행 파일 검사 단계 + 자체 시험은 자리 표시 실행 파일), `README.md`(명령 · 결과 형식)
- [x] `scripts/check.ps1` 전체 — 결과는 아래 "검증"

## 코드 위치(새로 온 사람용)
- `apps/nvr-server/src/app/main.cpp` — argv[1]=="--validate-setup" 이면 설정 · kc_init 전에 `runValidateSetup` (c1 이 만든 순서, 고치지 않음)
- `apps/nvr-server/src/app/validate_setup.cpp` — 입출력만. 인자는 정확히 `<in> --out <out>`, 아니면 2(결과 파일 없음). 값은 문자열(숫자 · 불은 문자열로, null 무시, 배열 · 객체면 2)
- `apps/nvr-server/src/app/setup_checks.cpp` — `Checker::run()` 이 BuiltinServerChecks 와 같은 순서 · 조건으로 키를 본다. 다시 쓰지 않고 부르는 것:
  - 비밀번호 규칙 `auth::passwordPolicy`(R8.5) — 어긴 규칙 코드를 V_PwLen · V_PwClass · V_PwId · V_PwRepeat · V_PwSeq 문구로
  - 관리 단말 IP `auth::normalizeSingleHost`(R8.7)
  - 인증서 `tls::CertStore::importPem/importPkcs12 + stage()`(R17.4 — 키 쌍 · 유효기간 · 서명 · 키 강도) + 30일 · SAN
  - 개발 판 포트 대역 · 데이터 폴더 `nvr::Edition(Installed).rejectPort/rejectDataDir`(R22.14)
  - KWK 공급자 `platformKwkProvider()`
- 포트 사용 중: asio acceptor 로 0.0.0.0 · 127.0.0.1 에 재사용 옵션 없이 bind(업그레이드 때 건너뜀)
- 경로: 절대 경로 · 가장 가까운 있는 상위 폴더에 시험 파일 쓰기 · NTFS(Windows) · `fs::space` 여유(GB 할당만) — 폴더를 만들지 않는다
- 결과: 문제마다 항목 하나 + 문제가 없던 검사 키마다 `ok` 항목. 사유는 `"<항목 이름>: <문구>"`(korean F_* · V_*)

## 결정
`DECISIONS.md` 1~11(확인 칸 · 업그레이드 포트 · bind 주소 · SAN · 30일 등급 · nvrtls 사용법 · 비밀 파일 지우지 않음 · 한국어 · run-tests 자리 표시 · NTP 버튼 · 기본 검사 조건).

## 발견
- `testing::Test` 에 `Run()` 이 있어 고정 장치 안에서 `Run` 이라는 형식 이름을 쓰면 컴파일 오류 → 시험의 결과 구조체는 `Outcome`.
- `for (auto& i : json::parse(s).at("items"))` 는 임시 객체가 먼저 사라진다(빈 결과처럼 보임) — 변수에 담아 돈다.
- Visual Studio 생성기는 새 파일을 glob 하려면 cmake 를 다시 구성해야 했다(CONFIGURE_DEPENDS 이지만 첫 빌드는 이전 목록).
- main 의 argv 는 Windows 에서 ANSI 코드 페이지다 — 한글 사용자 이름의 임시 폴더 경로가 깨지므로 `utf8ValidateArgs` 가 `CommandLineToArgvW` 로 다시 얻는다(shell32 는 `#pragma comment(lib)`).
- 이 PC 에 Inno Setup(F:\DevTools\InnoSetup6)이 없다 — run-tests.ps1 전체는 못 돌린다.

## 검증(이 세션에서 돌린 명령과 결과)
- `cmake --build build/check --config Release --target nvr_server_app_test` → 경고 · 오류 없음(남의 파일 route_context.h 의 C4996 경고 하나는 원래 있던 것)
- `build/check/bin/Release/nvr_server_app_test.exe --gtest_filter=ValidateSetup*` → 14 tests PASSED(ValidateSetupExe 1 + ValidateSetup 13)
- 수동: 한글 폴더(`%TEMP%\검사-한글\값.json`)로 실행 파일을 불러 종료 코드 0 · 결과 JSON 정상
- `powershell -File .harness/t-20261025-224406-17c3/rt-sim.ps1` → run-tests.ps1 의 새 [2] 단계 3건 · 자리 표시 실행 파일(종료 코드 2 · 결과 없음) 모두 ok
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, "100% tests passed, 0 tests failed out of 1024"(974.67 sec)

## 남은 일(이 카드 밖)
- NTP 도달 · 오프셋, 이중화 도달 · 조인 토큰 만료 · 지문 · 노드 이름 중복 — O25 의 `--probe-peer` · 조인 토큰 카드
- `--print-setup` 이 생기면 업그레이드의 "이전 볼륨이 빠지면 오류" · "이전 포트와 같으면 사용 중 제외" 를 실행 파일에서도 볼 수 있다
- 인증서 체인의 서명 연결 검증 — nvrtls 에 공개 함수가 생기면
- Linux 빌드는 이 PC 에서 돌리지 못했다(setup_checks_linux.cpp 는 POSIX stat 만 쓴다)
- run-tests.ps1 전체(ISCC 필요)는 Inno Setup 이 있는 PC 에서 돌려야 한다
