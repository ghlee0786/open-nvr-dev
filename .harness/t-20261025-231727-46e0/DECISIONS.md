# 결정 기록 — c6 O14 진단 패키지 · 비밀 심은 로그 스캔 시험

## 1. 압축 방식
- options: ① vcpkg 의 압축 라이브러리 사용 ② 무압축(stored) zip 을 직접 쓴다
- chosen: ② — vcpkg.json 에 zlib · minizip 등이 없다(asio · httplib · gtest · json · openssl · pugixml · spdlog · sqlite3). 새 의존성 금지라 목표가 정한 대로 stored zip. CRC 는 이미 있는 `nvr::crc32`(nvrcore/encoding.h)를 쓴다.
- why: 목표 지시 그대로(pattern: follow-recommended · reuse).
- effect: 패키지 크기 = 원본 합. 압축 라이브러리가 들어오면 `diag::writeZip` 만 바꾸면 된다(readZip · 시험은 stored 만 읽으므로 함께 고친다). ZIP64 는 쓰지 않아 4 GiB 가 상한(로그 회전 10 MiB × 5 라 넉넉하다).

## 2. 비밀번호 패키지 형식
- options: ① zip 안의 항목마다 암호화(ZipCrypto · AES zip — kcrypto 에 AES 가 없다) ② zip 전체를 kcrypto AEAD 로 감싼 자체 형식
- chosen: ② `"NVRDIAG1" | suite(1) | PBKDF2 반복 수(4, BE) | salt(16) | nonce(12) | 암호문 | tag(16)`, 키 = `kc_pbkdf2_sha256`, suite = ARIA-256-GCM, AAD = 헤더 41바이트. 형식은 `app/diag_package.h` 머리 주석에 있다.
- why: 암호 연산은 kcrypto C API 로만(공통 규칙). 표준 zip 암호화는 kcrypto 로 만들 수 없다. 풀 때는 `diag::decrypt` 가 필요하다(지원 도구 · 시험이 쓴다).
- effect: 일반 압축 프로그램으로는 열 수 없다. 받는 쪽 도구가 필요해지면 같은 형식으로 풀면 된다.

## 3. 패키지 비밀번호의 PBKDF2 반복 수
- options: ① 고정 600000 ② 서버 설정 `password_iterations`(기본 600000)를 따른다
- chosen: ② — 반복 수는 헤더에 들어가므로 풀 때 영향이 없다.
- why: 서버의 비밀번호 해시 강도 정책과 같게 두고, 시험 서버(1000)에서 빠르다(pattern: speed).
- effect: `diagnostics.cpp` 의 한 줄. 고정값으로 바꾸려면 그 줄만 고친다.

## 4. 감사의 "패키지 해시" 대상
- options: ① 암호화 전 zip 의 SHA-256 ② 실제로 내려준 바이트(비밀번호가 있으면 암호문)의 SHA-256
- chosen: ② — 응답 헤더 `X-Package-SHA256` 와 감사 detail.sha256 이 같고, 받은 파일 해시로 감사 행을 찾을 수 있다.
- why: 반출된 파일과 감사를 맞대는 용도(pattern: follow-recommended).
- effect: detail 에 `encrypted` 도 남긴다. ① 이 필요하면 detail 에 필드 하나를 더한다.

## 5. /system/health 상태를 어떻게 얻나
- options: ① api/routes_system.cpp 의 계산을 공용 함수로 빼서 함께 쓴다 ② diagnostics.cpp 에 같은 필드 계산을 둔다
- chosen: ② — routes_system.cpp 는 이 카드의 맡는 경로 밖이고, 그 라우트 본문이 람다 안이라 부를 수 없다.
- why: 맡는 경로 밖 수정 금지.
- effect: 필드가 둘에 있다(`diagnostics.cpp` 의 `healthJson` 주석에 적음). **바꿀 곳(다른 카드/영역)**: `apps/nvr-server/src/api/core_routes.h` 에 `nlohmann::json systemHealth(const RouteContext&)` 를 두고 routes_system.cpp 의 람다가 그것을 부르게 하면, diagnostics.cpp 의 `healthJson` · `kcStateName` 을 지우고 그 함수를 쓰면 된다.

## 6. 형상 표 · SBOM 을 어디서 찾나
- options: ① 실행 파일 폴더 ② 설정에 경로를 더한다 ③ 데이터 폴더
- chosen: ① 실행 파일 폴더의 `configuration.json` · `configuration.md` · `nvr-*.spdx.json`(패키지 안 `release/`). 실행 파일 경로는 `diag_package_win.cpp`(GetModuleFileNameW) · `diag_package_linux.cpp`(/proc/self/exe).
- why: 출시 게이트(check.ps1 -Release)가 만드는 이름 그대로이고, 설정 계약을 바꾸지 않는다. 지금 설치 이미지에는 아직 이 파일이 들어가지 않으므로 "있으면" 넣는다.
- effect: 설치 관리자(installer/)가 그 파일을 실행 파일 옆에 두면 자동으로 들어간다. 다른 위치면 `Inputs::release_dirs` 에 더한다.

## 7. 제외 표의 범위
- options: ① 목표에 적힌 이름만 ② 같은 종류의 변형(-wal · -shm, 폴더째 · 확장자)까지
- chosen: ② — `**/keys/**` · `**/keys.db*` · `**/kek-*.bin` · `**/kwk.dpapi` · `**/*escrow*` · `**/*.nkb` · `**/kek.bin` · `**/audit.key` · `**/{nvr,recindex,events,audit}.db*` · `**/*.nvb` · `**/snapshots/**` · `**/*snapshot*` · `**/exports/**` · `**/*.mp4` · `**/*.nvmx` · `**/*user*` · `**/*password*` · `**/tls/**`(CertStore 슬롯 .pem 에 인증서와 감싼 개인키가 함께 있다) · `**/*.key` · `**/*session*`.
- why: pattern: broad. 패키지는 우리가 만든 JSON · 로그 · 형상 표만 담으므로 표는 실수를 막는 마지막 문이다. 표에 걸린 항목은 넣지 않고 `diagnostics.entry_skipped` 경고를 남긴다.
- effect: 표는 `diag_package.cpp` 의 `kRules` 하나이고 시험(`diag_package_test.cpp` · `diagnostics_test.cpp`)이 `diag::excludeRules()/excludedBy()` 로 같은 표를 쓴다.

## 8. 로그 파일 고르기
- options: ① 로그 폴더의 모든 파일 ② 로그 확장자(*.jsonl · *.log · *.txt)이고 최근 7일 안에 고친 파일
- chosen: ② — 판정은 파일 수정 시각(`fs::file_time_type::clock`), 내용은 `nvr::log::maskText` 로 한 번 더 거른다.
- why: 로그 폴더를 데이터 폴더로 잡은 설정에서도 DB 원본이 들어가지 않게. 회전된 파일(nvr-server.1.jsonl …)도 같은 규칙.
- effect: 크래시 덤프(dumps/)는 넣지 않는다(PRD 포함 목록에 없다).
