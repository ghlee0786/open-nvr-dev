# 시큐어 코딩 규칙 · 정적 분석 대응

> 근거: 국가용 보안요구사항 34장 10.1.1(시큐어 코딩 규칙 적용 · 보안약점 제거 결과 제출) — 대조표 [requirements-map.md](requirements-map.md) 의 **D14**, 명세 [인증 기준 대조 반영 PRD](../prds/2026-10-26-인증-기준-대조-반영-국가용-보안요구사항-34장-tta.md) **V9**.
> 기준 문서: 행정안전부 「소프트웨어 개발보안 가이드」(2021.11) · ISO/IEC TS 17961:2013(C 보안 코딩 규칙) · SEI CERT C++ Coding Standard(2016) · SEI CERT C(2016).

이 저장소(서버 `apps/nvr-server` · 공용 라이브러리 `libs/*` · 반출 도구 · 클라이언트, C++20 · C11)가 **지키는 규칙** 과 각 규칙을 **무엇으로 확인하는지** 를 적는다. 시험기관은 검증필 진단 도구로 따로 점검한다 — 이 문서와 정적 분석 결과는 그 점검 전에 우리가 스스로 보안약점을 없앤 근거(취약점 개선 내역서의 "보안약점 제거 결과")다.

## 1. 확인 방법

| 표기 | 뜻 |
|---|---|
| **CT** | `clang-tidy` 18 — `scripts/sast.sh`(Linux). 검사 묶음 `cert-*` · `bugprone-*` · `clang-analyzer-*`(뺀 것: `bugprone-easily-swappable-parameters` — 함수 모양 경고로 보안약점 항목이 아니다) |
| **MS** | MSVC `/analyze` + 규칙 집합 [`cmake/sast.ruleset`](../../cmake/sast.ruleset)(Microsoft 권장 네이티브 규칙 + 아래 표의 C6xxx · C26xxx) — `scripts/sast.ps1`(Windows, `CMakePresets.json` 의 `sast` 프리셋) |
| **CC** | 컴파일러 경고 · 빌드 설정(출시 프리셋 강제 값 — `cmake/NvrReleaseGuard.cmake`) |
| **T** | 저장소 시험(`scripts/check.*` 의 ctest — 퍼징 대상 `tests/fuzz` · 로그 비밀 검사 · 무결성 시험 등) |
| **R** | 코드 검토(리뷰 체크리스트 — 이 문서의 규칙) |

정적 분석은 야간 CI(`.github/workflows/nightly.yml`)에서 돈다. 기준선(`docs/cert/sast/baseline.json` — clang-tidy, `baseline-msvc.json` — MSVC)에 없는 **새 경고** 가 하나라도 있으면 실패한다. 커밋마다 도는 `scripts/check.*` 에는 넣지 않는다(시간).

## 2. 행정안전부 「소프트웨어 개발보안 가이드」 — C/C++ 해당 항목

가이드의 구현 단계 보안약점 중 C/C++ 서버 · 데스크톱 제품에 해당하는 항목. 웹 전용 항목(XSS · CSRF · 쿠키 · LDAP · XML 등)은 해당 없음으로 뺐다 — 이 제품에는 웹 화면이 없고 REST 는 JSON 만 받는다.

| 분류 | 보안약점 | 이 저장소의 규칙 | 확인 |
|---|---|---|---|
| 입력데이터 검증 | SQL 삽입 | SQLite 문은 자리표시자(`?`)와 바인딩으로만 만든다(`db::Database::exec/query` 의 인자 목록). 문자열 이어 붙이기로 값을 넣지 않는다 | R · T(REST 퍼징) |
| | 경로 조작 및 자원 삽입 | 사용자 입력으로 파일 경로를 만들지 않는다. 내보내기 · 진단 패키지 경로는 서버가 만든 이름(UUID)과 설정의 루트 폴더로만 짓는다 | R · T |
| | 운영체제 명령어 삽입 | `system()` · `popen()` 을 쓰지 않는다. 외부 프로그램(ffmpeg · mediamtx)은 인자 배열로 띄우고 셸을 거치지 않는다 | CT `cert-env33-c` · R |
| | 정수형 오버플로우 | 크기 · 길이 계산은 부호 없는 넓은 형(`size_t` · `uint64_t`)으로 하고, 네트워크에서 받은 길이는 상한을 먼저 본다(R22.7 입력 상한) | CT `bugprone-narrowing-conversions` · `bugprone-implicit-widening-of-multiplication-result` · `bugprone-misplaced-widening-cast` · MS C26451 · C6297 · T(퍼징) |
| | 보안기능 결정에 쓰이는 부적절한 입력값 | 권한 판단은 서버 세션의 사용자 · 역할로만 한다(요청 본문의 사용자 · 역할 값을 믿지 않는다) | R · T(권한 시험) |
| | 메모리 버퍼 오버플로우 | 원시 배열 · `memcpy` 대신 `std::vector` · `std::span` · `std::string` 을 쓰고, 길이를 함께 넘긴다. 파서(RTSP · RTP · ONVIF · `.nvb`)는 읽기 전에 남은 길이를 본다 | CT `clang-analyzer-security.*` · `clang-analyzer-cplusplus.*` · `bugprone-not-null-terminated-result` · `bugprone-sizeof-expression` · MS C6029 · C6053 · C6054 · C6200 · C6201 · C6385 · C6386 · T(퍼징) |
| | 포맷 스트링 삽입 | 형식 문자열은 늘 상수다. 로그는 구조화 JSON(`nvr::log::json`)으로 남긴다 | CC `-Wformat-security` · MS C6067 · C6273 |
| 보안기능 | 적절한 인증 없는 중요기능 허용 · 부적절한 인가 | REST 경로마다 권한을 라우트 표에 둔다(PRD R12). 로컬 CLI 의 관리 명령은 로컬 관리자 콘솔 확인 뒤에만(`checkLocalAdmin`) | R · T |
| | 중요한 자원에 대한 잘못된 권한 설정 | 데이터 · 키 폴더 ACL 은 설치 명령이 걸고 자가 진단이 확인한다(R22.1 · R22.2) | T(`host_probe` · `service_host` 시험) |
| | 취약한 암호화 알고리즘 · 충분하지 않은 키 길이 | 암호 연산은 `libs/kcrypto` C API 로만 한다(프로토콜 호환용 MD5 · SHA-1 은 `libs/nvrcore` 예외 — 보안 결정에 쓰지 않는다). 승인 알고리즘 · 키 길이는 kcrypto 가 정한다 | R(저장소 규칙) · T(kcrypto 자체시험) |
| | 암호화되지 않은 중요정보 · 하드코드된 중요정보 | 비밀번호 · 키를 소스 · 설정 · 명령줄 · 로그에 두지 않는다(설치 관리자는 ACL 제한 파일로 넘기고 바로 덮어쓴다) | T(`log_secret_scan` 시험) · R |
| | 적절하지 않은 난수값 사용 | 보안 용도 난수는 `kc_random` 만. `rand()` · `std::mt19937` 을 보안 용도로 쓰지 않는다 | CT `cert-msc30-c` · `cert-msc32-c` · `cert-msc50-cpp` · `cert-msc51-cpp` |
| | 취약한 비밀번호 허용 · 반복된 인증시도 제한 기능 부재 | 비밀번호 규칙 · 잠금은 `auth/` 한 곳의 규칙 코드(R8) | T(인증 시험) |
| | 부적절한 전자서명 · 인증서 유효성 검증 | TLS 는 `libs/nvrtls`(체인 · 유효기간 · 이름 확인), 무결성 매니페스트 서명 확인은 `libs/nvrintegrity` | T |
| | 솔트 없이 일방향 해시 함수 사용 | 비밀번호는 PBKDF2(솔트 · 반복 600,000) — kcrypto | T |
| | 무결성 검사 없는 코드 다운로드 | 업데이트 · 설치 파일은 서명 · 매니페스트 확인 뒤에만 실행(R21.6 · R22.8) | T |
| 시간 및 상태 | 경쟁 조건(TOCTOU) | 파일은 연 뒤 핸들로 확인하고, 같은 경로를 다시 열어 판단하지 않는다. 공유 상태는 잠금 안에서 읽고 쓴다 | CT `clang-analyzer-unix.*` · `cert-con36-c` · `cert-con54-cpp` · R |
| | 종료되지 않는 반복문 또는 재귀 | 재시도 · 재연결 루프에는 정지 신호와 상한(백오프)을 둔다 | CT `bugprone-infinite-loop` · R |
| 에러처리 | 오류 메시지 정보 노출 | REST 오류 본문은 코드 · 짧은 사유만(내부 경로 · 스택 · SQL 없음). 인증 실패 응답은 원인과 무관하게 같다(V2) | T · R |
| | 오류상황 대응 부재 | 반환값 · 오류 코드를 버리지 않는다(`[[nodiscard]]` 권장) | CT `cert-err33-c` · `bugprone-unused-return-value` · MS C6031 |
| | 부적절한 예외 처리 | 스레드 · 콜백 경계에서 예외를 잡아 로그로 남긴다. 빈 `catch` 금지. 소멸자 · `noexcept` 함수에서 예외를 던지지 않는다 | CT `bugprone-exception-escape` · `bugprone-empty-catch` · `cert-err09-cpp` · `cert-err58-cpp` · `cert-err60-cpp` · `cert-err61-cpp` |
| 코드오류 | Null Pointer 역참조 | 포인터 반환은 확인한 뒤 쓴다(가능하면 참조 · `std::optional`) | CT `clang-analyzer-core.NullDereference` · MS C6011 · C6387 · C28182 |
| | 부적절한 자원 해제 · 해제된 자원 사용 | 자원은 RAII(스마트 포인터 · 소유 클래스)로만 소유한다. `new`/`delete` 를 직접 쓰지 않는다 | CT `clang-analyzer-cplusplus.NewDelete*` · `clang-analyzer-unix.Malloc` · `bugprone-use-after-move` · MS C6280 · C6283 · C6308 · C6335 |
| | 초기화되지 않은 변수 사용 | 선언과 함께 초기화한다(구조체는 기본 멤버 초기값) | CT `clang-analyzer-core.uninitialized.*` · MS C6001 |
| | 신뢰할 수 없는 데이터의 역직렬화 | JSON 은 예외 없는 파싱(`json::parse(…, nullptr, false)`) 뒤 형 · 범위를 확인한다. 이진 형식(`.nvb` · Media 프로토콜)은 길이 · 판 · MAC 확인 뒤 해석한다 | T(퍼징 — `docs/cert/fuzz`) · R |
| 캡슐화 | 제거되지 않고 남은 디버그 코드 | 시험 훅 · 개발 모드는 출시 프리셋에서 꺼지고 바꾸면 구성이 멈춘다(`NVR_TEST_HOOKS=OFF` · `NVR_INSECURE_DEV=OFF`) | CC(`NvrReleaseGuard`) · T |
| API 오용 | DNS lookup 에 의존한 보안 결정 | 접근 허용 · 관리 단말 판정은 IP 주소로만 한다(이름 해석 결과를 믿지 않는다) | R |
| | 취약한 API 사용 | `strcpy` · `sprintf` · `gets` · `atoi` 같은 경계 없는 · 오류를 알리지 않는 함수를 쓰지 않는다 | CT `bugprone-unsafe-functions`(= `cert-msc24-c` · `cert-msc33-c`) · `cert-err34-c` · `clang-analyzer-security.insecureAPI.*` · MS(권장 규칙) |

## 3. SEI CERT C++ · CERT C · ISO/IEC TS 17961 — 도구로 확인하는 규칙

`clang-tidy` 18 의 `cert-*` 검사 전부(아래)와, 그에 해당하는 ISO/IEC TS 17961 규칙을 `clang-analyzer-*` · MSVC 로 확인한다.

| 규칙 | 내용 | 확인 |
|---|---|---|
| CERT CON36-C · CON54-CPP | 조건 변수 대기는 반복문 안에서 | CT `cert-con36-c` · `cert-con54-cpp` |
| CERT DCL03-C · DCL16-C · DCL37-C · DCL50-CPP · DCL51-CPP · DCL54-CPP · DCL58-CPP · DCL59-CPP | 정적 단언 · 접미사 · 예약 식별자 · 가변 인자 함수 · 짝 맞는 new/delete 오버로드 · std 이름공간 수정 금지 · 헤더의 이름 없는 이름공간 | CT `cert-dcl*` |
| CERT ENV33-C | `system()` 금지 | CT `cert-env33-c` |
| CERT ERR33-C · ERR34-C · ERR52-CPP · ERR58-CPP · ERR60-CPP · ERR61-CPP | 오류 반환 확인 · 문자열→수 변환 오류 감지 · `setjmp`/`longjmp` 금지 · 정적 객체 생성 예외 · 예외 객체 복사 · 참조로 잡기 | CT `cert-err*` |
| CERT EXP42-C · FLP30-C · FLP37-C | 패딩 비교 금지 · 부동소수 반복 변수 금지 · 부동소수 객체 비교 | CT `cert-exp42-c` · `cert-flp*` |
| CERT FIO38-C · STR34-C | `FILE` 복사 금지 · 문자 부호 확장 | CT `cert-fio38-c` · `cert-str34-c` |
| CERT MEM57-CPP | 정렬이 큰 형에 기본 `new` 금지 | CT `cert-mem57-cpp` |
| CERT MSC24-C · MSC30-C · MSC32-C · MSC33-C · MSC50-CPP · MSC51-CPP · MSC54-CPP | 폐기 함수 · 난수 · 시드 · `asctime` · 시그널 처리기 | CT `cert-msc*` |
| CERT OOP11-CPP · OOP54-CPP · OOP57-CPP · OOP58-CPP | 복사 생성자 · 자기 대입 · `memset` 류 금지 · 복사가 원본을 바꾸지 않음 | CT `cert-oop*` |
| CERT POS44-C · POS47-C · SIG30-C | 시그널로 스레드 끝내기 금지 · 비동기 취소 금지 · 시그널 처리기 안 비동기 안전 함수만 | CT `cert-pos*` · `cert-sig30-c` |
| TS 17961 [nullref] · [uninitref] · [accfree] · [dblfree] · [invptr] | 널 · 초기화 안 된 값 · 해제 뒤 사용 · 두 번 해제 · 범위 밖 포인터 | CT `clang-analyzer-core.*` · `clang-analyzer-unix.Malloc` · `clang-analyzer-cplusplus.*` · MS C6001 · C6011 · C6385 · C6386 |
| TS 17961 [usrfmt] · [invfmtstr] | 사용자 입력 형식 문자열 · 틀린 형식 지정자 | CC `-Wformat` · MS C6067 · C6273 |
| TS 17961 [taintstrcpy] · [libuse] · [insufmem] | 길이 확인 없는 복사 · 라이브러리 오용 · 부족한 할당 | CT `bugprone-unsafe-functions` · `bugprone-not-null-terminated-result` · `clang-analyzer-unix.cstring.*` · MS C6029 · C6200 |
| TS 17961 [sigcall] · [asyncsig] | 시그널 처리기 안 호출 | CT `cert-sig30-c` · `bugprone-signal-handler` |
| TS 17961 [syscall] | 명령 처리기 호출 | CT `cert-env33-c` |
| TS 17961 [inverrno] · [libmod] | `errno` 검사 · 라이브러리 반환 버퍼 수정 | CT `cert-err33-c` · `clang-analyzer-unix.*` |

도구가 보지 못하는 규칙(설계 · 권한 · 암호 사용)은 2절의 **R** · **T** 로 확인한다.

## 4. 실행 · 기준선 · 처리 상태

```
bash scripts/sast.sh [--build-dir <빌드 폴더>] [--paths <정규식>] [--update-baseline]        # Linux(clang-tidy)
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/sast.ps1 [-UpdateBaseline]       # Windows(MSVC /analyze)
```

- 결과: `build/sast/clang-tidy.sarif` · `build/sast/msvc.sarif`(SARIF 2.1.0, 결과마다 `baselineState` new · unchanged)와 `*-summary.json`(새 경고 목록). 종료 코드 0 새 경고 없음 · 1 새 경고 있음 · 2 도구 · 구성 오류.
- 범위: 기본 `apps/nvr-server/src` · `libs`(시험 · 퍼징 폴더 제외). 클라이언트(Qt)는 Qt 가 있는 Windows 빌드에서 범위를 넓혀 돌린다.
- **지문**: (저장소 기준 경로, 검사 이름, 메시지, 경고 줄의 코드). 줄 번호를 넣지 않으므로 위쪽 코드가 바뀌어도 같은 경고는 같은 지문이고, 같은 지문의 개수가 기준선보다 늘면 늘어난 만큼이 새 경고다.
- **새 경고는 고친다.** 오탐이면 코드에 이유를 적어 억제(`// NOLINT(<검사>): <이유>` · `#pragma warning(suppress: <번호>)`)하거나, 검토자 승인 뒤 기준선을 갱신(`--update-baseline` · `-UpdateBaseline`)해 같은 커밋에 넣는다.
- **기준선의 처리 상태**: 기준선 각 항목의 `status`(`미검토` · `조치 완료` · `오탐` · `위험 수용`)와 `note` 를 채워 취약점 개선 내역서의 "보안약점 제거 결과" 표로 낸다. 기준선을 갱신해도 남은 항목의 상태 · 메모는 옮겨진다. 고쳐서 사라진 항목은 기준선에서 빠지므로, 내역서에는 갱신 전후 차이(커밋 diff)를 "조치 완료" 로 적는다.
- 도구 판: 기준선은 clang-tidy 18.1(Ubuntu 24.04 패키지)로 만들었다. 판이 바뀌면 경고가 달라질 수 있으므로 판을 올릴 때 기준선을 함께 갱신한다. MSVC 기준선(`baseline-msvc.json`)은 Windows 에서 처음 `-UpdateBaseline` 으로 만들어 커밋한 뒤부터 야간 CI 가 대조한다.
