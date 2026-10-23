# c09 — RTSP 수집 보정: SETUP 파이프라이닝(N1) · fast_start 안전(N2) · 서버 기준 녹화 시각(S6)

명세: PRD `docs/prds/2026-10-23-nvr-요구사항-및-아키텍처.md` · 작업 목록 `docs/prds/2026-10-24-nvr-보안-보정-작업-목록.md`
(둘 다 main 커밋 46f7450 — `git -C D:/workspace_cpp/nvr show 46f7450:<경로>`). 관련 절: R2.4 · R3.2 · R3.3 · R3.4-1/-2 · R5.2(1 시각) · R8.10.
결정은 `DECISIONS.md` (1~10).

## 진행
- [x] S6 `RtpClock` R2.4 식(앵커 = 첫 AU 의 nowUs, 10초 창 최솟값 · slew 1 ms/초 · 데드밴드 20 ms, 2초 점프 · 역행 · 새 세션만 DISCONTINUITY,
      단조 + clock_unsynced), `has_sr_` 분기 삭제 — `apps/nvr-server/src/rtsp/rtcp.h/.cpp`
- [x] S6 SR 필터: `findSenderReport` 가 NTP 0 을 건너뜀, `RtpClock::onSenderReport(ntp, rtp, now)` 가 24시간 넘게 틀린 SR 을 버림(false)
- [x] S6 `camera.clock_skew_ms`(SR 표본 1분 중앙값, `RtpClock::skewMs`) → `Stats::clock_skew_ms` · `on_clock_skew` → ingest `camera.clock_skew` 이벤트
- [x] S6 오디오 ts = 비디오 앵커 + SR A/V 오프셋(`RtpClock::cameraUs` · `tsAtCameraUs`), SR 없으면 오디오 자기 앵커. RR 5초(기존 kRrIntervalMs 그대로)
- [x] S6 `Frame::rx_us` 직접 채움(setRxUs 템플릿 삭제) · `Frame::clock_unsynced` 는 RtpClock 의 이어 붙임 상태
- [x] S6 새 모듈 `apps/nvr-server/src/clock/`(nvrsrv_clock): `sntpOffsetUs` · `ClockMonitor`(10분 SNTP, |오차|>1초 · 30분 무응답 → unsynced, `on_unsynced`, `synced()`, `status()`)
- [x] S6/R5.2 `OnvifManager::measureTimeOffset`(왕복/2) · `refreshTimeOffsets`(1시간, startupCheck 가 띄우는 스레드)
- [x] N1 `setup_pipelining_ = !session_id_.empty()` 삭제. `RtspOptions::want_audio`(기본 false) + SDP 오디오(AAC · G.711)일 때만 비디오 SETUP 응답 뒤 SETUP(audio, Session) + PLAY 연달아,
      오디오 실패는 SETUP 단계 ok=false 경고, 연달아 보낸 PLAY 실패 → 새 연결에서 차례 경로 + 캐시 `setup_pipelining=false`
- [x] N2 ingest: `fast_start = stream != 0 && cache.inband_ps`, stale_cache → 캐시 sdp 삭제 · 백오프 없이 재연결, `invalidateSdp`(ingest · onvif), DB 의 sdp 삭제를 reconcile 때 메모리에도
- [x] N2 RtspClient: 첫 RTP NAL 헤더 검사 · 첫 키프레임 마감 max(2초, 2×캐시 gop_ms) → `stale_cache`, 캐시에 `inband_ps` · `codec` · `gop_ms` · `controls.audio`,
      SPS 변경 → STREAM_INFO 재송신 + 캐시 갱신(`on_cache`)
- [x] 시험(아래)
- [x] `scripts/check.ps1` 전체 — 결과는 아래 "검증"

## 코드 위치(새로 온 사람용)
- `apps/nvr-server/src/rtsp/rtcp.h/.cpp` — `RtpClock`(녹화 시각), `ReceptionStats`(RR), `findSenderReport`
- `apps/nvr-server/src/rtsp/rtsp_client.h/.cpp` — 핸드셰이크(`onDescribe` · `onSetup` · `sendAudioSetup` · `sendPlay`), 런타임 검사(`onRtp` · `armKeyframeDeadline`),
  오디오(`prepareAudio` · `onAudioRtp` · `emitAudio`), 캐시(`saveCache` → `on_cache`)
- `apps/nvr-server/src/ingest/camera_session_manager.*` — `openLocked`(fast_start · last_ts_us · on_cache · on_clock_skew), `onClosed`(stale_cache), `invalidateSdp`, `configureLocked`
- `apps/nvr-server/src/onvif/onvif_manager.*` — 재조사 뒤 sdp 삭제, `invalidateSdp`, `measureTimeOffset` · `refreshTimeOffsets`
- `apps/nvr-server/src/clock/` — `ClockMonitor`(배선 · health 는 c25)
- 시험: `tests/rtsp/rtcp_test.cpp`(RtpClock 9 + Drift 2), `tests/rtsp/rtsp_client_fake_test.cpp`(N1 4 · N2 2 — 가짜 서버에 `delay_ms` · `after`(인터리브 RTP) · " early" 표시 추가),
  `tests/rtsp/rtsp_client_test.cpp`(rx_us · 첫 프레임 DISCONTINUITY · 캐시 키), `tests/ingest/ingest_test.cpp`(N2 통합 · invalidateSdp), `tests/clock/`(ClockMonitor 4)

## 완료 기준 ↔ 시험
| 기준 | 시험 |
|---|---|
| 오디오 SETUP 에 Session · 비디오 응답 전 오디오 SETUP 없음 | `RtspClientFake.AudioSetupWaitsForVideoSessionThenPipelinesPlay` |
| 오디오 404 에도 재생 | `RtspClientFake.AudioSetupFailureStillPlaysVideo` |
| PLAY 실패 → 차례 경로 | `RtspClientFake.PipelinedPlayFailureFallsBackToSequential` |
| 오디오 없는 채널 SETUP 1회 | `RtspClientFake.ChannelWithoutAudioSetsUpOnce` |
| 캐시 H.264/카메라 H.265 → 2초 안 일반 경로 · 녹화 채널 DESCRIBE · inband_ps=false 는 fast_start 안 함 | `Ingest.FastStartOnlyForLiveAndStaleCacheFallsBackWithoutBackoff`, `RtspClientFake.FastStartWithStaleCodecFailsAsStaleCache` · `FastStartWithoutKeyframeHitsDeadline` |
| SR NTP=0 무시 · SR 1년 틀림 무영향 · SR 0.5초 점프 DISCONTINUITY 없음 | `RtpClock.SenderReportWithZeroNtpIsIgnored` · `SenderReportsDoNotChangeTimestamps` |
| RTP 3초 점프 재앵커 | `RtpClock.RtpJumpOfThreeSecondsReanchorsOnArrival` |
| 100 ppm 1시간 오차 < 50 ms | `Ppm/RtpClockDrift.FollowsCameraCrystalWithin50msForOneHour/{fast,slow}` |
| 서버 시계 2초 역행 단조 | `RtpClock.ServerClockStepBackStaysMonotonic` · `NewSessionStartsAfterPreviousSessionLastTimestamp` |
| CLOCK_UNSYNCED(서버 시계) | `ClockMonitor.*` |

## 검증(이 세션에서 돌린 것)
- `cmake --build build/check --config Release --target nvr_rtsp_test nvrsrv_clock_test` → 경고 · 오류 없음
- `nvr_rtsp_test --gtest_filter=Rtcp*:RtpClock*` → 13 통과, `--gtest_filter=*RtpClockDrift*` → 2 통과
- `nvrsrv_clock_test` → 4 통과
- `nvr_rtsp_test --gtest_filter=RtspClientFake*:*StaleNonce*` → 13 통과
- `nvrsrv_ingest_test --gtest_filter=*FastStart*:*InvalidateSdp*` → 2 통과(시험 카메라 H.265, 62초)
- `nvrsrv_onvif_test` → 31 통과
- `powershell -NoProfile -ExecutionPolicy Bypass -File scripts/check.ps1` → 종료 코드 0, ctest "100% tests passed, 0 tests failed out of 395"(384.8초)

## 남은 일 · 다른 카드에 넘김
- c25: ClockMonitor 배선(`time.ntp_servers`, `on_unsynced` → `system.clock_unsynced`, health `clock`), 녹화 쪽 `Frame::clock_unsynced |= !synced()`.
  `CameraSessionManager::invalidateSdp` 를 서버에서 부를 곳(Set*Configuration 뒤) — DECISIONS 7.
- N6: 카메라 `audio_policy` 로 `RtspOptions::want_audio` 를 켠다(ingest `openLocked`).
- 카메라 ±1일 통합 시험은 c26.
- PRD 변경 필요(카드 보고용): R2.4 '수신 경과'를 단조 시계로 재는 해석(DECISIONS 1), 모듈 표의 ClockMonitor 위치(`clock/`, DECISIONS 9), 이벤트 표에 `camera.clock_skew`(DECISIONS 10).
