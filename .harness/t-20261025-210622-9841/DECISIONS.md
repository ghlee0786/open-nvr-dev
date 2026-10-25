# 결정 기록 — O14 로그 마스킹(nvrcore 로거)

## 1. spdlog 일반 문자열 경로를 어디서 거를까 — 포매터 vs 싱크 감싸기
- options: ① 포매터(`spdlog::formatter` 구현을 `set_formatter` 로) ② 감싸는 싱크(dist_sink 모양으로 하위 싱크에 넘김)
- chosen: ① `MaskingFormatter`(안에서 `pattern_formatter("%v")` 를 부른다)
- why: 기존 구조가 `set_pattern("%v")` 로 포매터만 정하고 싱크는 init 이 직접 만든다. 시험(`log_test` · `ingest_test`)이 `get()->sinks().clear()` 로 파일을 닫으므로 싱크 목록 모양을 그대로 두는 쪽이 안전하다. pattern: follow-recommended · reuse
- effect: 누가 `get()->set_pattern(...)` 을 부르면 마스킹 포매터가 바뀐다(지금 저장소에는 그런 곳이 없다). 바꾸려면 log.cpp 의 `MaskingFormatter` 를 싱크 감싸기로 옮기면 된다.

## 2. json() 줄을 포매터에서 다시 거를까
- options: ① 다시 건다 ② json() 이 이미 `mask()` 를 거쳤으니 건너뛴다(thread_local 표시)
- chosen: ②
- why: 직렬화된 JSON 에는 줄바꿈이 `\r\n` 이스케이프로 들어가 'Authorization:' 규칙이 줄 끝(JSON 끝)까지 지워 JSON 이 깨진다. 또 같은 줄을 두 번 훑는 비용도 없앤다. 로거가 동기식이라 포매터가 json() 과 같은 스레드에서 돈다.
- effect: 비동기 로거로 바꾸면 이 표시가 통하지 않는다 — 그때는 log_msg 쪽 표시로 옮겨야 한다.

## 3. 'key' 계열 이름 규칙
- options: ① 다른 낱말처럼 접미 · 접두 모두 ② 낱말 경계 접미만 + 숫자 · 불리언 값은 둔다
- chosen: ② — key · kek · dek 는 이름이 그 낱말이거나 경계('_' '-' '.' 소문자→대문자) 접미일 때만, 값이 숫자 · 불리언이면 둔다. 나머지 낱말(password · token …)은 그 낱말로 끝나거나 '<낱말>_' · '<낱말>-' 로 시작하면 값 전체를 "***".
- why: 목표가 key_id · keys_count 같은 식별자 · 숫자 필드를 지나치게 지우지 말라고 했다. kek_id · dek_version 같은 식별자도 진단에 필요하다. hotkey · monkey 같은 낱말 속 'key' 도 건드리지 않는다. pattern: follow-recommended
- effect: log.h 의 `mask` 주석과 log_mask.cpp 의 `classify` 만 고치면 바뀐다. 값이 null 이면 어느 규칙이든 null 로 둔다(가릴 값이 없다).

## 4. 마스킹 후 표기
- options: userinfo 를 `***@` 로 남기기 · 통째로 지우기 / SOAP 블록 통째 지우기 · 본문만 "***"
- chosen: userinfo 는 통째로 지운다(`rtsp://host/...`), SOAP Password · Nonce 와 Authorization 은 본문만 "***" 로 바꾼다.
- why: 목표 문구가 "userinfo 를 지운다" · "본문을 지운다" 이다. 태그 · 헤더 이름은 남겨야 무엇이 있었는지 장애 분석에 쓸 수 있다. 다시 걸어도 같은 결과(멱등)가 된다.
- effect: log_mask.cpp 의 `maskUrl` · `maskSoap` · `maskAuthorization` 에서 바꾼다.

## 5. 되돌려진 첫 시도를 어떻게 이어 갈까
- options: ① 첫 시도(d494f95) 코드를 그대로 다시 적용하고 실패 원인을 찾는다 ② 처음부터 다시 짠다
- chosen: ①
- why: 첫 시도의 LogMask · Log 시험 12건은 지금 main 위에서도 모두 통과했다. 통합 뒤 실패 1건의 이름이 남지 않아 다시 돌려 보니, 이 PC 에서 실패한 것은 로그 마스킹과 무관한 흔들리는 시험이었다(아래 6). pattern: reuse · verify
- effect: 코드 내용은 첫 시도와 같다. 다르게 하려면 log_mask.cpp 만 바꾸면 된다.

## 6. 맡은 경로 밖의 흔들리는 시험 — EditionServer.DevServerUsesArgumentsAndMakesSelfSignedCertificate
- options: ① 고친다 ② 고치지 않고 무엇을 바꿔야 하는지 적는다
- chosen: ② (tests/edition/ 은 이 카드의 쓰기 경로 밖이다)
- why: 시험이 --port-base 대역 충돌로 다시 시도할 때(최대 5회) 같은 `data` 폴더를 쓴다. 첫 시도에서 tls/active.pem 이 이미 생겼으므로 두 번째 서버는 `server.dev_self_signed` 를 찍지 않고, 시험은 새 출력 파일(server<N>.out)에서 그 줄을 찾다 실패한다. 2회차 검사에서 출력 파일에 `server.start` 한 줄만 있었던 것이 그 모양이다. 따로 `ctest -R EditionServer.DevServer` 로 돌리면 통과한다(0.61초).
- effect: 고칠 곳 — `tests/edition/edition_server_test.cpp` 의 재시도 루프에서 `data` 를 `tmp.path() / ("data" + std::to_string(attempt))` 처럼 시도마다 새 폴더로 둔다(또는 첫 시도의 출력 파일들을 모두 합쳐 찾는다). 첫 시도가 통합 뒤 되돌려진 '실패 1건'도 같은 원인일 가능성이 높다.
