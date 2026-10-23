# PLAN — c5 Media 프로토콜 클라이언트(TCP 7081) (factory f-20261024-002920-8040)

## 목표
apps/nvr-client/src/media/ 에 계약 8 의 MediaConnection 을 구현하고, tests/support 에 가짜 Media 서버(FakeMediaServer),
tests/media 에 시험을 둔다. 프레이밍은 nvrcore::media(Decoder · encode/encodeJson · decodeFrame)만 쓴다.

계약 8 원문(계획 세션 기록 `C:\Users\lsiri\.claude\projects\D--workspace-cpp-nvr--harness-worktrees-f-20261024-002920-8040-plan\*.jsonl`):
- `struct MediaAuth { QString ticket, token; }`(ticket 우선)
- `class MediaConnection : QObject` — `connectTo(host, port, MediaAuth)` · `disconnectFromServer()` · `isReady()` ·
  `uint32_t openLive(camera, stream = "auto", QSize tile_px = {})` · `uint32_t openPlayback(QStringList cameras, int64_t start_us, double speed)` ·
  `control(stream_id, op, json value)` · `close(stream_id)` · signals `ready(QString session)` · `streamInfo(StreamInfo)` · `frame(EncodedFrame)` ·
  `gap(uint32_t, qint64 from_us, qint64 next_us /* -1 = null */)` · `eos(uint32_t)` · `serverError(QString code, QString message, uint32_t stream_id)` ·
  `disconnected(QString reason)`. TCP_NODELAY. moveToThread 해도 동작.

## 진행
- [x] `src/media/media_connection.h/.cpp` (네임스페이스 `nvr::client::media`)
  - 공용 함수는 `inOwnThread` 로 자기 스레드에서 실행(다른 스레드에서 불러도 됨). stream_id 는 atomic 으로 바로 돌려준다.
  - 소켓 · 타이머는 connectTo 때 자기 스레드에서 만든다. 연결되면 LowDelayOption · HELLO({"ticket"|"token", "client":"nvr-client/0.1"}).
  - HELLO_OK 전 open/control/close 는 대기열(Pending{stream_id, bytes}) → HELLO_OK 때 순서대로 쓰고 ready(session).
  - 수신: 256 KiB 재사용 버퍼로 읽어 Decoder.feed → next() 반복. 신호 처리 중 끊기 · 재연결을 gen_ 으로 감지해 멈춘다.
  - FRAME: decodeFrame → 헤더 flags bit0 이면 rx/tx 를 떼고, payload 를 이동해 앞 메타만 erase → shared_ptr<const vector>.
    key = frame_flags&1, catch_up = frame_flags&16, recv_us = monoUs().
  - STREAM_INFO(codecFromName · base64Decode · profile) · GAP(next_us null → -1) · EOS · ERROR(JSON stream_id 우선) · PING → PONG.
  - ERROR 가 HELLO_OK 전이면 serverError 뒤 teardown(message) → disconnected.
  - 생존: HELLO_OK 뒤 ping_ms 마다 PING. idle 타이머(timeout_ms, 단발)를 연결 시작 · 수신마다 다시 건다 → "응답 없음".
  - Decoder failed → "프로토콜 오류". 소켓 오류 → 한국어 이유(socketReason). 재접속은 하지 않는다.
- [x] `tests/support/fake_media_server.h/.cpp` (`nvr::client::test::FakeMediaServer`)
  - listen(port=0, 127.0.0.1) · url() · setAllowedTokens/Tickets(둘 다 비면 모두 허용) · setStream(Stream, camera="" 기본) · setIgnorePing ·
    sendJson(인증된 연결에) · sendRaw(모든 연결에) · dropConnections · close · received()/receivedOf(type) · framesSent ·
    static frameMessage(sid, meta, annexb, optional (rx,tx)).
  - OPEN_LIVE → STREAM_INFO 후 첫 프레임 즉시 + fps 타이머(소켓의 자식). key 는 nal::isKeyframe, 처음 catch_up 개에 플래그, tx_us 는 쓰기 직전 패치.
- [x] `tests/media/media_connection_test.cpp` — 21개:
  HelloWithToken · HelloPrefersTicket · HelloRejected · QueuesUntilReady · OpenLiveJson · ControlAndCloseJson · StreamInfoParsed ·
  FramesWithTimes · FrameTimesExactValues · FramesWithoutTimes · KeyAndCatchUpFlags · ByteByByte · LargeFrame4MB · GapAndEos ·
  ServerErrorAfterReady · PingPong · NoResponseDisconnects · BadMagicIsProtocolError · DisconnectAndReconnect · ConnectRefused ·
  MediaConnectionThread.MovedToThread

## 알아 둘 것
- 결정은 DECISIONS.md(1~7): 기본 5초/15초, 스스로 끊으면 신호 없음, 끊기면 대기열 비우고 id 1부터, 미전송 스트림 close 는 대기열에서 제거 등.
- 새 시험 폴더(tests/media)는 CMake 재구성이 있어야 대상이 생긴다(`cmake -S . -B build/check`).
- 빌드: CMake 는 VS 내장(`C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe`).
- 시험 실행: PATH 에 `D:\workspace_cpp\nvr-deps\ffmpeg\bin` 과 `nvr-deps\Qt\6.*\msvc2022_64\bin`, QT_QPA_PLATFORM=offscreen.
- ByteByByte 는 약 4초 걸린다. 5초 PING 의 PONG 이 1바이트 흐름 사이에 끼면 메시지가 깨지므로 그 시험은 서버 PONG 을 끈다.
- ConnectRefused 는 Windows 에서 닫힌 포트 연결 실패까지 2~5초 걸린다.

## 검증(이 세션에서 돌린 것)
- `cmake --build build/check --config Release --target nvr_client_media_test nvr-client` → 오류 · 경고(warning C…) 없음.
- `build/check/bin/Release/nvr_client_media_test.exe --gtest_repeat=5` → 5회 모두 21/21 통과(회당 약 13초).
  (처음 돌렸을 때 ServerErrorAfterReady 는 시험 순서 문제, ByteByByte 는 위 PONG 끼어들기로 실패 → 시험만 고침.)
- 전체 `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 빌드 경고(warning C…) 0건,
  "99% tests passed, 2 tests failed out of 350". 이 카드 시험 21개는 모두 통과.
  실패 2개는 서버 시험 `Codecs/IngestRecord.RecordsIdrAlignedEncryptedSegmentsAndLogsStages/h264`("mediamtx 를 띄우지 못했다")와
  `Codecs/RtspClientCodec.StagesFirstKeyframeTimestampsAndFps/h264`(스트리밍 대기 시간 초과)로, 이 카드가 건드리지 않은 서버 · mediamtx 환경 문제다.
  `ctest -R "IngestRecord.RecordsIdr|RtspClientCodec.StagesFirst"` 로 따로 다시 돌리면 4/4 통과.
- 다음 턴에 다시 확인: `cmake --build … --target nvr_client_media_test` 오류 · 경고 없음, `nvr_client_media_test.exe` → 21/21 통과(12.7초).
  남아 있던 백그라운드 작업은 끝난 전체 검사를 지켜보던 Monitor 뿐이었고, 검사 자체는 위 결과로 이미 끝났다.

## 남은 일
- 이 카드 범위 안에서는 없음. 재접속 정책 · 라이브 복원은 c11, 디코딩은 c6.
