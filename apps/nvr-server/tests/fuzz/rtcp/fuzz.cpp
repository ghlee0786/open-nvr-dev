// RTCP 복합 패킷(findSenderReport) → SR 을 RtpClock 에 넣는다(PRD R23 · R2.4) — 카메라가 보내는 RTCP.
#include <cstddef>
#include <cstdint>
#include <span>

#include "rtsp/rtcp.h"

using namespace nvr::server::rtsp;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  auto sr = findSenderReport(std::span<const uint8_t>(data, size));
  if (!sr) return 0;
  // 서버 시각을 고정해 같은 입력은 같은 경로를 지나게 한다(2026-10-24 00:00 UTC 근처).
  constexpr int64_t kNowUs = 1'792'800'000'000'000;
  RtpClock clock(90000);
  (void)clock.map(sr->rtp_ts, kNowUs, 1'000'000);
  if (clock.onSenderReport(sr->ntp, sr->rtp_ts, kNowUs)) {
    (void)clock.cameraUs(sr->rtp_ts + 3000);
    (void)clock.skewMs();
  }
  (void)ntpToUnixUs(sr->ntp);
  ReceptionStats stats(90000);
  stats.onRtp(1, sr->rtp_ts, kNowUs);
  stats.onSenderReport(sr->ntp, kNowUs);
  (void)stats.buildReceiverReport(1, sr->ssrc, kNowUs + 1000);
  return 0;
}
