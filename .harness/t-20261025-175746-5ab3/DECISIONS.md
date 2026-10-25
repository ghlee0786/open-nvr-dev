# 결정 기록 — t-20261025-175746-5ab3 (O7 설정값 MAC, factory f-20261025-175155-3c17 카드 c2)

## 1. 정상 쓰기를 기록에 반영하는 시점 — 감시 주기(1초)만 쓸지, Database 구독으로 곧바로 반영할지
- options: ① 계약 문구 그대로 1초 감시 스레드만 ② 감시 스레드 + `Database::subscribe` 콜백(보호 테이블의 upsert/remove/applyReplicated/loadSnapshot 직후 쓰는 스레드에서 곧바로 갱신)
- chosen: ②
- why: 통합 시험의 `ServerProcess::kill` 은 강제 종료(TerminateJobObject · SIGKILL)라 `stop()` 의 마지막 반영이 돌지 않는다. 1초 주기만이면 쓰기 직후 강제 종료 · 재시작에서 거짓 탐지가 날 수 있다. 보호 테이블 쓰기는 모두 upsert/remove 를 거치므로(코드 확인: 보호 테이블에 대한 `exec` 쓰기 없음) 구독 콜백이 REST 응답보다 먼저 기록을 맞춘다. 콜백도 data_version 이 그대로일 때만 갱신하므로 계약의 판별 규칙은 같다. (pattern: verify · follow-recommended)
- effect: 보호 테이블 쓰기마다 그 테이블 하나의 MAC 을 다시 계산한다. 끄려면 `ConfigMacGuard::start` 의 `db_.subscribe` 한 줄을 지우면 된다.

## 2. 설정 파일 MAC 의 대상 이름
- options: ① 실제 파일 이름("file:nvr-server.dev.json" 등) ② 고정 이름 "file:nvr-server.json"
- chosen: ②
- why: 계약의 mismatched 표기가 "file:nvr-server.json" 이고, 기록 형식({"file":hex|null})에 파일 이름이 없다 — 파일을 옮기거나 --config 로 다른 이름을 줘도 MAC 이 그대로다. (pattern: follow-recommended)
- effect: `config_mac.cpp` 의 `kFileTarget` 한 곳.

## 3. 운영 중 탐지 뒤의 동작
- options: ① 매 주기마다 on_tamper ② 처음 한 번만 on_tamper, 그 뒤 기록 갱신 · 탐지 모두 멈춤(재시작 때 startupCheck 가 다시 거부)
- chosen: ②
- why: 계약은 "on_tamper 를 부르고 기록을 덮어쓰지 않는다(다시 봉인은 --reseal-config 뿐)". 매 초 감사 행을 쌓으면 감사 용량만 먹는다. 탐지 뒤의 자기 쓰기도 반영하지 않아야 고친 값을 흡수하지 않는다.
- effect: `tampered_` 플래그. `resealAll()` 이 풀어 준다.

## 4. 없는 보호 테이블(camera_subnets · mgmt_terminals 테이블)의 MAC
- options: ① 있을 때만 기록에 넣기 ② 없으면 빈 테이블로 보고 늘 7개 모두 기록
- chosen: ②
- why: 나중 마이그레이션이 빈 테이블을 더해도 거짓 불일치가 나지 않고, 기록 키 집합이 늘 같아 대조가 단순하다.
- effect: `tableMac` 의 sqlite_master 확인.

## 5. --reseal-config 가 감사를 남기는 곳 · KeyStore 를 여는 길
- options: ① server.cpp 와 같은 길(KeyStore::openOrCreate · 옛 AuditLog(Database&) — nvr.db audit 표) ② 새 AuditLog::open(audit.db)
- chosen: ①
- why: 서버가 지금 읽는 감사 표에 남아야 REST /api/v1/audit 로 보인다. A1 등 다른 카드가 server.cpp 의 열기 방식을 바꾸면 `reseal_command.cpp` 의 같은 두 줄을 함께 바꿔야 한다(PLAN 의 남은 일).
- effect: `reseal_command.cpp` 의 openOrCreate · AuditLog 생성 두 줄.

## 6. 감사 키 도우미의 위치
- options: ① server.cpp 의 익명 loadAuditKey 를 꺼내 공유 ② integrity 영역에 같은 규칙의 도우미를 새로 둠
- chosen: ②(계약 [C] 가 정한 대로)
- why: server.cpp 를 그 때문에 고치지 않는다는 계약. 같은 AAD · 경로 규칙이라 두 곳이 같은 파일을 읽고 쓴다.
- effect: `integrity/audit_key.{h,cpp}`. 나중에 server.cpp 가 이것을 쓰게 바꾸면 중복이 없어진다.
