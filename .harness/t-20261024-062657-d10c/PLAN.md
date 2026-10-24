# PLAN — 카드 c05: Media 프레이밍 R13 · 단조 지연 시각 · 재생 sid(M1 · M2 · M4)

명세: `git show 46f7450:docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md` 의 M1 · M2 · M4,
PRD(`git show 46f7450:docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md`) R13.2 · R13.3 · R13.3.1 · R13.4 · R18.4.

## 목표
- M1: nvrcore `media_protocol` 을 R13 오프셋 표대로 — 상수(`kMsgFlagFrameTimes` · `kFrameCatchUp` · `kMaxS2CPayload` 16 MiB ·
  `kMaxC2SPayload` 64 KiB · `kMaxPreAuthPayload` 4 KiB · `kFrameTxOffset` = 16 + 24), `FrameMeta::times`,
  `encodeFrame`(times 면 헤더 flags bit0 + 32B 메타), `decodeFrame(const Header&, span)`, `Decoder::setMaxPayload`.
  서버의 `encodeLiveFrame` · `decodeFrameMessage` 삭제, 서버 · 통합 시험은 nvrcore 것을 쓴다.
- M2: `Frame::rx_us`(단조) · `Frame::clock_unsynced`(값 채우기는 c09 · c26) · `nvr::monotonicUs()`.
  LiveHub `onFrame` 은 `frame->rx_us ? frame->rx_us : monotonicUs()`, `Connection::write` 의 tx = `monotonicUs()`.
- M4: 재생 하위 stream_id = `0x80000000u + parent*16 + i`, `STREAM_INFO` 에 `parent_stream_id`.

## 진행
- [x] nvrcore `media_protocol.h/.cpp` — 상수 이동 · `FrameMeta::times` · encode/decodeFrame · `Decoder::setMaxPayload`
      (옛 `kMaxPayload` · `decodeFrame(span)` 은 `[[deprecated]]` 어댑터, DECISIONS 1)
- [x] nvrcore `types.h`(`Frame::rx_us` · `clock_unsynced`) · `time.h/.cpp`(`monotonicUs`)
- [x] 서버 `media_server.h/.cpp` — 서버 쪽 정의 삭제, 라이브 FRAME 은 `proto::encodeFrame(..., times{rx,0})`,
      `write()` 가 `kFrameTxOffset` 에 `monotonicUs()` 를 쓴다
- [x] 서버 `live_hub.cpp/.h` — rx_us 가 단조 시계(`Frame::rx_us` 우선)
- [x] 서버 `playback_session.h/.cpp` — `subStreamId` 새 식, `CameraReader` 가 `parent_stream_id` 를 STREAM_INFO 에
- [x] 시험: nvrcore `media_protocol_test`(고정 바이트 · 31B/15B 거절 · 예약 비트 보존 · 상한별 실패) · `time_test` · `types_test`,
      서버 `media_server_test`(주입 rx_us 분포 · tx ≥ rx · 단조 시계 범위 · 라이브 1001 + 재생 1 비혼합),
      `live_hub_test`(rx 단조 · Frame::rx_us 통과), `playback_test`(새 하위 id · parent_stream_id),
      통합 `server_env`(nvrcore decodeFrame · `playbackSubId`) · `e2e_test`(2001 → `playbackSubId(2)` …)
- [x] `scripts/check.ps1` 종료 코드 0 확인(검증 기록 4)

## 새로 온 사람을 위한 위치
- 프레이밍: `libs/nvrcore/include/nvrcore/media_protocol.h` · `libs/nvrcore/src/media_protocol.cpp`
- 시계: `libs/nvrcore/include/nvrcore/time.h`(`monotonicUs` = steady_clock μs; `rtsp::monotonicUs` 와 같은 시계)
- Frame: `libs/nvrcore/include/nvrcore/types.h`. `apps/nvr-server/src/rtsp/rtsp_client.cpp` 의 `setRxUs` 가
  `requires { f.rx_us = … }` 로 필드가 생기면 자동으로 채운다(그 파일은 이 카드 소유가 아니라 고치지 않음).
- 서버 송신: `apps/nvr-server/src/media/media_server.cpp` `Connection::write`(tx 기록 · 지연 표본), `openLive` 구독 콜백.
- 재생: `apps/nvr-server/src/playback/playback_session.h` `subStreamId`, `.cpp` `CameraReader::pushInfo`.

## 남은 일 · 다른 카드로 넘긴 것
- 서버 C→S 상한(인증 전 4 KiB · 뒤 64 KiB, `payload_too_large`) · 클라이언트 번호 범위 검사 → T4(DECISIONS 2 · 3).
- `Frame::clock_unsynced` 값 채우기 → c09 · c26.
- `[[deprecated]]` 어댑터 삭제 → c38.

## 검증 기록
1. `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1`(1차, 새 build/check) — 빌드 성공,
   ctest 359 중 357 통과 · 2 실패(종료 코드 8):
   - `Ingest.LiveChannelOpensOnAcquireAndClosesAfterLinger` — "mediamtx 를 띄우지 못했다" 3회(시험 카메라 기동 실패, 환경).
     이 카드가 건드리지 않은 경로. 단독 재실행에서 통과.
   - `MediaServerTest.LiveLatencyP99IsRecorded` — 부하로 300장 수집이 15초를 넘어 289장에서 끊김. 시험 클라이언트가
     OPEN 뒤 아무것도 보내지 않아 서버 무수신 끊김(15초)에 걸린 것(기존 시험의 부하 취약점). → 시험 `Client::keepAlive()`
     (1초마다 PING)를 더하고 긴 수신 루프(기존 P99 시험 · 새 시험 2건)에서 부른다. 판정 기준값은 그대로.
   - 새 시험은 모두 통과: MediaProtocol 5건(고정 바이트 2 · 31B/15B 거절 · 예약 비트 · 상한별) · Time 2 · Types 1 ·
     LiveHub.FrameRxUsIsPassedThrough · MediaServerTest.InjectedRxUsDrivesLiveLatencyDistribution ·
     MediaServerTest.LiveSid1001AndPlaybackSid1DoNotMix. 통합 EndToEnd(h264 · h265) · Permissions 통과.
2. `build\check\bin\Release\nvrsrv_media_test.exe --gtest_repeat=3` — 14건 × 3회 통과.
3. `ctest -R "Ingest.LiveChannelOpensOnAcquireAndClosesAfterLinger|MediaServerTest|LiveHub|PlaybackTest"` — 35/35 통과.
4. `scripts/check.ps1`(2차) — 종료 코드 0, ctest 359/359 통과(비활성 2건 제외).
