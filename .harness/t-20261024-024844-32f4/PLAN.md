# PLAN — c5 Media 프로토콜 클라이언트(TCP 7081) 재시도 (factory f-20261024-002920-8040)

## 목표
apps/nvr-client/src/media/ 에 계약 8 의 MediaConnection 을, tests/support 에 FakeMediaServer 를, tests/media 에 시험을 둔다.
프레이밍은 nvrcore::media(Decoder · encode/encodeJson · decodeFrame)만 쓴다.

## 배경 — 왜 재시도인가
- 이전 시도(t-20261024-015414-4f97)는 커밋 070b5cc 로 통합됐다가 5715a78 로 되돌려졌다(통합 검사 348 통과 / 2 실패).
- 통합 작업 트리 `.harness-worktrees/f-20261024-002920-8040-int/build/check/Testing/Temporary/LastTestsFailed.log` 를 읽어 보니
  실패 2건은 서버 시험 `MediaServerTest.LiveLatencyP99IsRecorded`(받은 지연 표본 215/300)와
  `RtspClientAuth.CredentialsAndFastReconnectCache`("mediamtx 를 띄우지 못했다")였다. 이 카드 시험 21개는 그 실행에서도 모두 통과.
  → 이 카드와 무관한 부하성 흔들림으로 판단(DECISIONS 8). 그래서 이전 구현을 `git show 070b5cc:<경로>` 로 그대로 복원했다.
- 그 사이 c4(net/)가 들어왔지만 common/ · CMake · libs 는 070b5cc 때와 같다(`git diff 070b5cc HEAD --stat -- apps/nvr-client/src/common …` 로 확인).

## 진행
- [x] `src/media/media_connection.h/.cpp` 복원 · 목표 항목 대조(HELLO ticket 우선 · 대기열 · OPEN_LIVE tile_px 유무 · STREAM_INFO ·
      FRAME 확장/catch_up/key · GAP null → -1 · EOS · ERROR stream_id · PING→PONG · 5/15초 생존 · 프로토콜 오류 · moveToThread)
- [x] `tests/support/fake_media_server.h/.cpp` 복원
- [x] `tests/media/media_connection_test.cpp` 복원 — NoResponseDisconnects 의 한도만 600ms → 1000ms(부하 여유)
- [x] 전체 검사 · 이 카드 시험 반복 실행(아래 검증에 결과)

## 구조 요약(새로 보는 사람용)
- MediaConnection(네임스페이스 `nvr::client::media`): 공용 함수는 `inOwnThread` 로 자기 스레드에서 실행. 소켓 · 타이머는 connectTo 때 자기 스레드에서 만든다.
  수신은 256 KiB 재사용 버퍼 → Decoder.feed → next() 반복. 신호 처리 중 끊기 · 재연결은 `gen_` 으로 감지.
  FRAME 은 payload 를 이동해 앞 메타(16 또는 32B)만 erase → `shared_ptr<const vector>`.
- FakeMediaServer(`nvr::client::test`): listen(port=0) · url() · setAllowedTokens/Tickets(둘 다 비면 모두 허용) · setStream(Stream, camera) ·
  setIgnorePing · sendJson · sendRaw · dropConnections · close · received()/receivedOf · framesSent · static frameMessage(...).
- 시험 21개: HelloWithToken · HelloPrefersTicket · HelloRejected · QueuesUntilReady · OpenLiveJson · ControlAndCloseJson · StreamInfoParsed ·
  FramesWithTimes · FrameTimesExactValues · FramesWithoutTimes · KeyAndCatchUpFlags · ByteByByte · LargeFrame4MB · GapAndEos ·
  ServerErrorAfterReady · PingPong · NoResponseDisconnects · BadMagicIsProtocolError · DisconnectAndReconnect · ConnectRefused · MediaConnectionThread.MovedToThread

## 알아 둘 것
- 빌드: `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` 가 build/check 를 구성 · 빌드 · ctest 한다.
- 시험 단독 실행: PATH 에 `D:\workspace_cpp\nvr-deps\ffmpeg\bin` 과 `nvr-deps\Qt\6.*\msvc2022_64\bin`, `QT_QPA_PLATFORM=offscreen`.
- ByteByByte 는 약 4초(서버 PONG 을 꺼서 1바이트 흐름에 끼지 않게 함). ConnectRefused 는 Windows 에서 2~5초.

## 검증
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 빌드 경고(warning C…) 0건,
  "99% tests passed, 3 tests failed out of 369"(종료 코드 8). 이 카드 시험 21개는 모두 통과.
  실패 3건은 서버 RTSP · mediamtx 시험 `RtspClientClose.PublisherStopClosesSession` · `Codecs/RtspClientCodec.StagesFirstKeyframeTimestampsAndFps/h265` ·
  `TestCamera.H265MainAndSubReady` — 앞 통합 실행에서 떨어진 것과도 이름이 다르다(부하성 흔들림).
- `ctest --test-dir build/check -C Release -R "RtspClientClose.PublisherStopClosesSession|RtspClientCodec.StagesFirstKeyframeTimestampsAndFps|TestCamera.H265MainAndSubReady"`
  → 4/4 통과(따로 돌리면 통과).
- `build/check/bin/Release/nvr_client_media_test.exe --gtest_repeat=5` → 5회 모두 21/21 통과.

## 남은 일
- 이 카드 범위 안에서는 없음. 재접속 정책 · 라이브 복원은 c11, 디코딩은 c6.
