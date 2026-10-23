#include <gtest/gtest.h>

#include <vector>

#include "rtsp/rtcp.h"

using namespace nvr::server::rtsp;
using Bytes = std::vector<uint8_t>;

namespace {

// 2026-01-01T00:00:00.5Z 의 NTP
constexpr uint64_t kNtp = (3976214400ull << 32) | 0x80000000ull;
constexpr int64_t kUnixUs = 1767225600LL * 1'000'000 + 500'000;

uint32_t be32(const Bytes& b, size_t off) {
  return static_cast<uint32_t>(b[off]) << 24 | b[off + 1] << 16 | b[off + 2] << 8 | b[off + 3];
}

}  // namespace

TEST(Rtcp, SenderReportInCompoundPacket) {
  Bytes pkt = {0x81, 201, 0, 1, 0, 0, 0, 1,  // 다른 패킷(RR, 길이만 맞춘 것) 뒤에 SR 이 와도 찾는다
               0x80, 200, 0, 6, 0xAA, 0xBB, 0xCC, 0xDD, 0xED, 0x00, 0x37, 0x80, 0x80, 0, 0, 0, 0x00, 0x01, 0x5F, 0x90,
               0, 0, 0, 10, 0, 0, 0, 20};
  auto sr = findSenderReport(pkt);
  ASSERT_TRUE(sr);
  EXPECT_EQ(sr->ssrc, 0xAABBCCDDu);
  EXPECT_EQ(sr->ntp, kNtp);
  EXPECT_EQ(sr->rtp_ts, 90000u);
  EXPECT_EQ(ntpToUnixUs(sr->ntp), kUnixUs);
  EXPECT_FALSE(findSenderReport(Bytes{0x81, 201, 0, 1, 0, 0, 0, 1}));
}

TEST(Rtcp, ClockUsesArrivalUntilSenderReport) {
  RtpClock c(90000);
  const int64_t t0 = 1'800'000'000'000'000;
  auto a = c.map(1000, t0);
  EXPECT_EQ(a.ts_us, t0);
  EXPECT_FALSE(a.discontinuity);
  // 수신 시각이 흔들려도 RTP 차이(33.333ms)로 잰다.
  auto b = c.map(4000, t0 + 50'000);
  EXPECT_EQ(b.ts_us, t0 + 33'333);
  EXPECT_FALSE(c.synced());

  // SR: RTP 4000 = kUnixUs → 이제 카메라 시각(UTC)
  c.onSenderReport(kNtp, 4000);
  EXPECT_TRUE(c.synced());
  auto s = c.map(7000, t0 + 80'000);
  EXPECT_EQ(s.ts_us, kUnixUs + 33'333);
  EXPECT_TRUE(s.discontinuity);  // 기준이 바뀌며 크게 뛰었다(여기서는 수신 기준보다 1년 넘게 이전)
  auto s2 = c.map(10000, t0 + 110'000);
  EXPECT_EQ(s2.ts_us, kUnixUs + 66'666);
  EXPECT_FALSE(s2.discontinuity);
}

TEST(Rtcp, SmallSenderReportCorrectionIsNotDiscontinuity) {
  RtpClock c(90000);
  c.onSenderReport(kNtp, 0);
  EXPECT_EQ(c.map(0, 0).ts_us, kUnixUs);
  // 다음 SR 이 기준을 250ms 옮기면 한 번에 뛰지 않고 프레임마다 미디어 시간(33.333ms)의 10% 씩 따라간다.
  c.onSenderReport(kNtp + 0x40000000ull, 0);
  auto m = c.map(3000, 0);
  EXPECT_EQ(m.ts_us, kUnixUs + 33'333 + 3'333);
  EXPECT_FALSE(m.discontinuity);
  int64_t prev = m.ts_us;
  for (uint32_t ts = 6000; ts <= 300000; ts += 3000) {
    auto x = c.map(ts, 0);
    EXPECT_FALSE(x.discontinuity);
    EXPECT_GT(x.ts_us, prev);
    prev = x.ts_us;
  }
  // 100 프레임 뒤에는 SR 기준과 같다.
  EXPECT_EQ(prev, kUnixUs + 250'000 + 3'333'333);
}

TEST(Rtcp, BackwardAndJumpAreDiscontinuities) {
  RtpClock c(90000);
  c.onSenderReport(kNtp, 0);
  EXPECT_FALSE(c.map(0, 0).discontinuity);
  EXPECT_FALSE(c.map(3000, 0).discontinuity);
  // SR 이 기준을 100ms 되돌려도 슬루로 따라가므로 뒤로 가지 않는다.
  c.onSenderReport(kNtp - (uint64_t{1} << 32) / 10, 3000);
  auto s = c.map(6000, 0);
  EXPECT_FALSE(s.discontinuity);
  EXPECT_GT(s.ts_us, kUnixUs + 33'333);
  // 3초 되돌리면 바로 옮긴다 → 역행 불연속
  c.onSenderReport(kNtp - (uint64_t{3} << 32), 9000);
  auto back = c.map(9000, 0);
  EXPECT_TRUE(back.discontinuity);
  EXPECT_EQ(back.ts_us, kUnixUs - 3'000'000);
  EXPECT_FALSE(c.map(12000, 0).discontinuity);

  // 같은 기준에서 RTP 가 10초 뛴다(카메라 재시작 등) → 불연속, 수신 시각으로 다시 잡는다.
  const int64_t arrival = 1'900'000'000'000'000;
  auto jump = c.map(12000 + 900000, arrival);
  EXPECT_TRUE(jump.discontinuity);
  EXPECT_EQ(jump.ts_us, arrival);
  EXPECT_FALSE(c.synced());
  auto next = c.map(12000 + 903000, arrival + 5'000);
  EXPECT_FALSE(next.discontinuity);
  EXPECT_EQ(next.ts_us, arrival + 33'333);
}

TEST(Rtcp, SmallRtpBackwardKeepsSenderReportMapping) {
  RtpClock c(90000);
  c.onSenderReport(kNtp, 0);
  c.map(0, 0);
  c.map(6000, 0);
  // B 프레임처럼 RTP 가 조금 뒤로 간다 → 표시만 하고 SR 기준은 그대로
  auto b = c.map(3000, 0);
  EXPECT_TRUE(b.discontinuity);
  EXPECT_EQ(b.ts_us, kUnixUs + 33'333);
  EXPECT_TRUE(c.synced());
  EXPECT_EQ(c.map(9000, 0).ts_us, kUnixUs + 100'000);
}

TEST(Rtcp, NtpEraRollover) {
  // 2036-02-07T06:28:16Z 뒤에는 NTP 초가 0 부터 다시 센다.
  EXPECT_EQ(ntpToUnixUs(uint64_t{1} << 32), (0x100000000LL + 1 - 2208988800LL) * 1'000'000);
  EXPECT_EQ(ntpToUnixUs(kNtp), kUnixUs);
}

TEST(Rtcp, ReceptionStatsFollowSequenceRestart) {
  ReceptionStats st(90000);
  for (uint16_t s = 100; s < 110; ++s) st.onRtp(s, s * 3000u, s * 33'333);
  EXPECT_EQ(st.lost(), 0u);
  // 한참 떨어진 번호가 두 번 이어지면 새로 센다.
  st.onRtp(40000, 0, 5'000'000);
  st.onRtp(40001, 3000, 5'033'333);
  st.onRtp(40002, 6000, 5'066'666);
  EXPECT_EQ(st.lost(), 0u);
  auto rr = st.buildReceiverReport(1, 2, 6'000'000);
  EXPECT_EQ(be32(rr, 16), 40002u);
}

TEST(Rtcp, RtpTimestampWrapIsContinuous) {
  RtpClock c(90000);
  auto a = c.map(0xFFFFF000u, 1'000'000);
  auto b = c.map(0x00000BB8u, 1'000'000);  // 7096 틱 뒤, 32비트 감김
  EXPECT_FALSE(b.discontinuity);
  EXPECT_EQ(b.ts_us - a.ts_us, (0x100000000ll - 0xFFFFF000ll + 0xBB8) * 1'000'000 / 90000);
}

TEST(Rtcp, ReceiverReport) {
  ReceptionStats st(90000);
  int64_t t = 1'000'000;
  uint16_t seq = 65534;
  for (int i = 0; i < 10; ++i) {
    if (i == 5) seq = static_cast<uint16_t>(seq + 2);  // 두 개 손실
    st.onRtp(seq++, static_cast<uint32_t>(i * 3000), t + i * 33'333);
  }
  EXPECT_EQ(st.lost(), 2u);
  st.onSenderReport(kNtp, t);
  auto rr = st.buildReceiverReport(0x01020304, 0xAABBCCDD, t + 500'000);
  ASSERT_EQ(rr.size(), 32u + 24u);
  EXPECT_EQ(rr[0], 0x81);
  EXPECT_EQ(rr[1], 201);
  EXPECT_EQ(be32(rr, 4), 0x01020304u);
  EXPECT_EQ(be32(rr, 8), 0xAABBCCDDu);
  EXPECT_EQ(rr[12], 2 * 256 / 12);              // fraction lost: 12 개 중 2 개
  EXPECT_EQ(be32(rr, 12) & 0xFFFFFF, 2u);       // 누적 손실
  EXPECT_EQ(be32(rr, 16), 65536u + 9u);         // 감김 1회 + 최고 시퀀스 9
  EXPECT_EQ(be32(rr, 24), static_cast<uint32_t>(kNtp >> 16));  // LSR
  EXPECT_EQ(be32(rr, 28), 32768u);              // DLSR 0.5초 = 32768/65536
  EXPECT_EQ(rr[33], 202);                       // SDES
  // 다음 보고의 fraction 은 새 구간 기준
  auto rr2 = st.buildReceiverReport(1, 2, t + 600'000);
  EXPECT_EQ(rr2[12], 0);
}
