# 결정 기록 — t-20261025-204556-ec1c (O6 서버 · O6/O7 REST · 운영 중 처리, factory f-20261025-175155-3c17 카드 c3)

## 1. POST /integrity/verify 의 재인증 비밀번호 확인 방법
- options: ① `AuthService::verifyPassword(pw, UserRepo::passwordHash(uid))` 를 직접(실패 계수 없음) ② `AuthService::unlock(token, password)` — 잠금 해제와 같은 확인(실패를 로그인과 같은 계수에 셈 · 잠기면 423 · 해시 동시 상한 429)
- chosen: ②
- why: 기존 재인증 도우미는 없고, PRD 오류 규칙은 "재인증 실패 계수는 로그인과 같다(R8.5)" 다. ①은 무차별 대입을 셀 수 없다. auth_service.cpp 를 고치지 않고 이 계수를 쓰는 공개 API 는 unlock 뿐이다. 라우트 가드가 잠긴 세션의 POST 를 이미 423 으로 막으므로, 성공 때 unlock 의 부수 효과는 세션 활동 시각을 새로 세는 것뿐이다. (pattern: reuse · follow-recommended)
- effect: `routes_integrity.cpp` 의 `d.auth->unlock(...)` 한 줄. 나중에 AuthService 에 `reauthenticate(user_id, pw)` 같은 전용 API 가 생기면 그 줄만 바꾼다.

## 2. 상태의 `ok` 와 `configuration` 의 뜻
- options: ① `ok` = 제품 매니페스트와 똑같음(`Report.ok`) ② `ok` = 관리 쓰기를 막을 까닭이 없음(제품 판정 ≠ Refuse · 설정 MAC 일치 · 운영 중 실패 없음), 매니페스트와의 일치는 `product.ok` 로 따로
- chosen: ②
- why: 계약 [E] 는 "운영 중 실패 → 쓰기 제한" 이고 일반 구성의 LGPL 교체는 실패가 아니다(R21.8 — 경고 뒤 계속). 시험 요구("운영 중 변조 후 verify → ok=false · 503")와도 맞는다. `configuration` 은 매니페스트 없음 → unverified, `Report.ok` → evaluated, 그 밖 → modified. (pattern: follow-recommended)
- effect: `integrity_monitor.cpp` 의 `statusLocked` · `status`. PRD REST 표에 적었다.

## 3. 운영 중 실패 뒤 쓰기 제한을 풀 수 있게 할지
- options: ① 다음 검사가 통과하면 풀기 ② 프로세스가 끝날 때까지 유지(다음 시동은 시동 검사가 거부)
- chosen: ②
- why: PRD R21.7 "운영 중 실패 → … 관리 쓰기 기능 제한 … 다음 시동에서 기동 중단". 되돌린 파일로 제한을 풀 수 있으면 변조 흔적을 지운 쪽이 제한을 벗긴다. 설정 MAC 감시(c2)도 탐지 뒤 기록을 갱신하지 않는 같은 원칙이다.
- effect: `IntegrityMonitor::failed_` · `writes_allowed_`. 풀려면 `verifyNow` 에서 통과 때 되돌리면 된다.

## 4. 운영 중 설정 MAC 대조에서 서버 자신의 쓰기와 겹칠 때
- options: ① `ConfigMacGuard::verifyAll` 한 번의 결과를 그대로 쓴다 ② 다르면 100 ms 간격으로 1초 동안 다시 보고 계속 다를 때만 실패
- chosen: ②
- why: Database 는 커밋 뒤 잠금 밖에서 구독 콜백을 부르므로(database.cpp `transaction` → `notify`) 커밋과 기록 갱신 사이에 verifyAll 이 끼면 정상 쓰기도 불일치로 보인다. 하루 1회 검사가 그 틈에 걸리면 거짓으로 관리 쓰기가 막힌다. 진짜 변조는 1초 뒤에도 그대로라 늦어질 뿐 놓치지 않는다(`record:missing` 은 다시 보지 않는다). config_mac.cpp(c2)를 고치지 않고 풀 수 있는 가장 작은 방법.
- effect: `IntegrityMonitor::checkConfig`. ConfigMacGuard 에 "자기 쓰기 반영 뒤 대조" API 가 생기면 그것으로 바꾼다.

## 5. `--set-profile` 이 다른 설정 불일치를 만났을 때
- options: ① 그냥 전체를 다시 봉인(--reseal-config 와 같이) ② 먼저 `startupCheck` 로 대조해 다르면 바꾸지 않고 1(감사 config.profile failed · reason config_mismatch)
- chosen: ②
- why: 프로파일 변경이 서버 밖에서 고친 다른 설정까지 조용히 봉인하면 설정 MAC 의 뜻이 없어진다. 의도한 변경이면 `--reseal-config` 로 먼저 푼다(감사에 불일치 목록이 남는다). startupCheck 라 새 데이터 폴더(기록 없음 · users 0)는 그대로 봉인되고 진행된다.
- effect: `profile_command.cpp`. ①로 바꾸려면 startupCheck 분기를 지우면 된다.

## 6. 로컬 관리자 확인 코드를 둘 곳
- options: ① profile_command.cpp 에 같은 코드를 하나 더 ② reseal_command 의 익명 `checkLocalAdmin` 을 헤더로 꺼내 함께 쓴다
- chosen: ②
- why: 중복 금지(pattern: reuse). 같은 규칙(계약 [D])을 두 명령이 써야 한다.
- effect: `reseal_command.h` 에 `LocalAdmin` · `checkLocalAdmin()` 선언.

## 7. 감사 `integrity.third_party_modified` 의 result
- options: ① ok(서버는 계속 돈다) ② failed(검사에서 불일치가 나왔다)
- chosen: ②
- why: 감사 카탈로그의 result 는 ok · denied · failed 이고, 이 행은 "검사 결과가 매니페스트와 다르다" 는 기록이다. 감사자가 `result=failed` 로 거를 때 함께 보이는 쪽이 낫다.
- effect: `IntegrityMonitor::startupCheck` 의 audit 호출 한 곳.

## 8. 통합 시험의 설치 폴더에 넣을 파일 · 변조 대상
- options: ① 빌드 폴더의 DLL 전부(FFmpeg 120 MB · gtest 포함) ② nvr-server 가 쓰는 DLL 만(FFmpeg · gtest · kcrypto_testhooks 제외) + 가짜 lgpl DLL + 리소스 파일, 자체 파일 변조는 리소스 1바이트
- chosen: ②
- why: nvr-server.exe 는 FFmpeg 을 불러오지 않는다(dumpbin /dependents 로 확인 — FFmpeg 은 nvr-export 몫). 진짜 avutil 을 두면 가짜 lgpl DLL 이름과 겹친다. exe 의 임의 바이트를 바꾸면 무결성 검사 전에 깨질 수 있어 결과가 흔들리므로 own 범위의 리소스 파일을 바꾼다(own 판정은 exe 와 같은 길 — exe 변조는 c1 의 라이브러리 시험 · 모니터 단위 시험이 본다).
- effect: `integrity_startup_test.cpp` 의 `installable` · `kResource`.
