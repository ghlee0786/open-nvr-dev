# 결정 기록 — c01 흔들리는 시험을 조건 대기 · OS 포트로

## 1. 스트림 상한 시험(260여 건 송신)을 서버 토큰 버킷에 걸리지 않게 보내는 방법
- options: (a) 고정 sleep 간격을 더 늘린다 / (b) 서버 상한을 시험용으로 바꿀 수 있게 서버에 옵션을 넣는다 / (c) 묶음마다 PING→PONG 으로 서버 처리 완료를 확인하고, 'PONG 받은 뒤 ~ 다음 송신' 시간으로만 채우는 보수적 토큰 셈으로 보낸다
- chosen: (c) — media_tls_test.cpp 의 `MediaTlsTest::PacedSender`
- why: 서버 버킷은 '처리 시각' 기준이라 부하로 서버가 멈췄다 몰아 처리하면 (a) 는 간격과 무관하게 넘친다(실패 원인). (b) 는 서버 소스(카드 범위 밖)를 고쳐야 한다. (c) 는 서버 쪽 처리 간격 ≥ 클라이언트 셈 간격이 늘 성립해 부하와 무관하게 상한을 넘지 않는다. pattern: follow-recommended · reuse(기존 waitUntil 사용)
- effect: 시험이 PONG 왕복만큼 느려질 뿐(묶음 20건). 상한 값이 바뀌면 PacedSender 의 kRate · kBurst 를 맞춘다.

## 2. 속도 제한 시험의 판정
- options: (a) 반드시 ERROR{rate_limited} 를 받아야 통과 / (b) ERROR{rate_limited} 또는 연결 종료를 받으면 통과(받은 ERROR 는 내용까지 검사)
- chosen: (b)
- why: 카드 명세가 'rate_limited 오류 또는 연결 종료를 반드시 받는다'로 정했다. 서버가 drain 1초 뒤 닫을 때 Windows 는 RST 로 읽지 않은 ERROR 를 버릴 수 있다.
- effect: ERROR 가 오면 code · fatal 을 그대로 검사한다. 더 엄격히 하려면 `ASSERT_TRUE(e || closed)` 를 `ASSERT_TRUE(e)` 로 바꾼다.

## 3. onvif-sim 시험의 빈 포트를 누가 고르나
- options: (a) 시뮬레이터가 포트 0 을 받아 실제 포트를 상태 API 로 알린다 / (b) 시험이 0 으로 bind 해 빈 포트를 받아 임시 구성 파일에 채운 뒤 up 한다
- chosen: (b) + 띄우기 실패(포트를 그새 남이 가져감) 때 새 포트로 최대 3번 다시 띄운다
- why: mediamtx(RTSP · RTP/RTCP 짝 · API)는 0 을 받아 실제 포트를 알려 주지 못하고, 제어 포트는 실행 폴더 이름(run-<제어 포트>) · down 명령의 기준이라 (a) 는 시뮬레이터 구조를 크게 바꾼다. pattern: follow-recommended · speed
- effect: cameras_test.json 의 포트는 모두 0(시험이 채운다). 실행마다 생기는 sim-media/run-<포트> 폴더는 시험이 끝나며 지운다.
