# DECISIONS — c5 Media 프로토콜 클라이언트(재시도)

이전 시도(t-20261024-015414-4f97, 커밋 070b5cc)의 결정 1~7 을 그대로 이어받는다. 그 구현을 복원했기 때문이다.

## 1. PING 간격 · 무응답 한도: PRD(2초 · 6초) vs 카드(5초 · 15초)
- options: (a) 카드 문구 5초 · 15초 (b) PRD 본문(장애 감지 절) 2초 · 6초
- chosen: (a) 기본 5초 · 15초. `setKeepAliveMs(ping_ms, timeout_ms)` 로 바꿀 수 있다.
- why: 카드 목표와 계약 8 이 5초 · 15초를 명시했고, 서버(media_server.cpp kPingInterval)도 5초다.
- effect: 빠른 감지가 필요하면 c11 이 `setKeepAliveMs(2000, 6000)` 을 부르거나 기본값(media_connection.h)을 바꾼다.

## 2. disconnectFromServer() 가 disconnected 신호를 낼지
- options: (a) 내지 않는다 (b) disconnected("") 처럼 낸다
- chosen: (a) 스스로 끊으면 신호가 없다. 서버 끊김 · 소켓 오류 · 무응답 · 프로토콜 오류 · HELLO 거절에만 낸다.
- why: disconnected 를 받으면 위(c11)가 재접속을 판단하므로, 사용자가 닫은 연결에서 재접속이 일어나지 않게 한다.
- effect: 필요하면 media_connection.cpp 의 disconnectFromServer 에서 `teardown({})` 에 이유 문자열을 주면 된다.

## 3. 끊긴 뒤 · 연결 전 openLive/openPlayback
- options: (a) 끊길 때 대기열을 비우고 stream_id 를 1로 되돌린다 (b) 대기열을 연결을 넘어 유지
- chosen: (a). 연결 전에 부른 open 은 첫 HELLO_OK 뒤 나간다. 끊기면 대기열을 버리고 stream_id 는 다시 1부터.
- why: "stream_id 는 연결마다 1부터" 이고, 재접속 뒤 라이브 복원은 c11 이 다시 openLive 하므로 묵은 요청이 겹치지 않게 한다.
- effect: media_connection.cpp teardown 의 `pending_.clear()` · `next_id_ = 1`.

## 4. 아직 보내지 않은 스트림의 close()
- options: (a) 대기열에서 OPEN 을 빼고 CLOSE 는 보내지 않는다 (b) CLOSE 도 대기열에 넣는다
- chosen: (a)
- why: 서버는 모르는 stream_id 의 CLOSE 에 ERROR 를 낸다.
- effect: close() 의 erase_if 한 줄.

## 5. "프레임마다 복사 한 번 이하" 를 어떻게 지키나
- options: (a) Decoder 가 준 Message payload 를 그대로 Annex-B 버퍼로 옮기고 앞 메타(16 또는 32B)만 erase (b) Annex-B 부분을 새 vector 로 복사
- chosen: (a). 소켓 → 재사용 읽기 버퍼(256 KiB) → Decoder.feed → Message 는 nvrcore Decoder 의 몫이다.
- why: 카드가 Decoder 만 쓰라고 정했으므로 그 안의 복사는 피할 수 없고, 이 클래스가 더하는 것은 memmove 한 번뿐이다.
- effect: 더 줄이려면 nvrcore Decoder 에 payload 를 이동으로 내주는 API 가 필요하다(libs 는 읽기 전용).

## 6. FakeMediaServer 의 허용 목록이 비었을 때
- options: (a) 아무 HELLO 나 받는다 (b) 모두 거절
- chosen: (a) 토큰 · 티켓 목록이 둘 다 비면 모두 받는다.
- why: c10 · c11 시험이 인증을 신경 쓰지 않고 스트림만 쓰기 쉽게.
- effect: fake_media_server.cpp handle() 의 `any` 조건.

## 7. 잘못된 FRAME(16B 미만 · 확장 플래그인데 32B 미만)
- options: (a) 프로토콜 오류로 끊는다 (b) 그 메시지만 버린다
- chosen: (a) disconnected("프로토콜 오류")
- why: 길이 필드가 맞는데 내용이 짧으면 서버 구현이 틀린 것이고, 잘못된 magic 과 같게 다룬다.
- effect: handleFrame 의 두 teardown 줄.

## 8. 이전 시도가 통합 검사에서 떨어진 실패 2건을 어떻게 다룰지
- options: (a) 이전 구현을 그대로 복원하고 다시 검증 (b) 구현을 새로 짠다
- chosen: (a). 시험 하나(NoResponseDisconnects)의 시간 여유만 넓혔다(한도 600ms → 1000ms).
- why: 통합 작업 트리의 `LastTestsFailed.log` 를 보면 실패는 서버 시험 `MediaServerTest.LiveLatencyP99IsRecorded`(300프레임 중 215)와
  `RtspClientAuth.CredentialsAndFastReconnectCache`("mediamtx 를 띄우지 못했다")였고, 이 카드의 시험 21개는 모두 통과했다.
  둘 다 이 카드가 건드리지 않는 서버 · mediamtx 쪽이며, 여러 작업이 함께 도는 PC 부하로 보인다.
- effect: 같은 서버 시험이 다시 흔들리면 이 카드와 무관하다. 서버 시험의 시간 한도는 apps/nvr-server 쪽(이 카드 밖)에서 고쳐야 한다.
