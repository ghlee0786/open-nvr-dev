#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <random>
#include <string>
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

uint64_t ntpOf(int64_t unix_us) {
  return static_cast<uint64_t>(unix_us / 1'000'000 + 2208988800LL) << 32 |
         ((static_cast<uint64_t>(unix_us % 1'000'000) << 32) / 1'000'000);
}

// 30fps 카메라: 진짜 시각 t 에 RTP = t × 90 kHz × (1 + ppm/10⁶), 서버는 t + 지연(0~20 ms, 고정 씨앗)에 받는다.
// 벽시계는 wall_step 으로 고칠 수 있고(서버 NTP 보정) 단조 시계는 그대로 간다.
struct Cam {
  explicit Cam(double ppm = 0) : ppm(ppm) {}
  RtpClock clock{90000};
  double ppm;
  int64_t wall_step = 0, t = 0, delay = 0;
  uint32_t rtp_offset = 1234567;
  std::mt19937 rng{7};
  int64_t last_t = 0, last_wall = 0, last_ts = 0;

  uint32_t rtp() const { return rtp_offset + static_cast<uint32_t>(static_cast<int64_t>(t * 0.09 * (1 + ppm * 1e-6))); }
  int64_t wall() const { return kUnixUs + wall_step + t + delay; }
  int64_t mono() const { return 5'000'000'000LL + t + delay; }
  RtpClock::Mapped frame() {
    delay = std::uniform_int_distribution<int64_t>(0, 20'000)(rng);
    auto m = clock.map(rtp(), wall(), mono());
    last_t = t;
    last_wall = wall();
    last_ts = m.ts_us;
    t += 33'333;
    return m;
  }
};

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

TEST(RtpClock, AnchorsOnServerTimeAndFollowsRtpNotArrivalJitter) {
  RtpClock c(90000);
  const int64_t t0 = 1'800'000'000'000'000, m0 = 1'000'000;
  auto a = c.map(1000, t0, m0);
  EXPECT_EQ(a.ts_us, t0);
  EXPECT_TRUE(a.discontinuity);  // 새 세션
  // 수신 시각이 흔들려도 RTP 차이(33.333ms)로 잰다.
  auto b = c.map(4000, t0 + 50'000, m0 + 50'000);
  EXPECT_EQ(b.ts_us, t0 + 33'333);
  EXPECT_FALSE(b.discontinuity);
  EXPECT_FALSE(b.clock_unsynced);
}

TEST(RtpClock, SenderReportWithZeroNtpIsIgnored) {
  const Bytes pkt = {0x80, 200, 0, 6, 0xAA, 0xBB, 0xCC, 0xDD, 0, 0, 0, 0, 0, 0, 0, 0,
                     0x00, 0x01, 0x5F, 0x90, 0, 0, 0, 10, 0, 0, 0, 20};
  EXPECT_FALSE(findSenderReport(pkt));
  RtpClock c(90000);
  c.map(0, kUnixUs, 0);
  EXPECT_FALSE(c.onSenderReport(0, 0, kUnixUs));
  EXPECT_FALSE(c.cameraUs(0));
  EXPECT_FALSE(c.skewMs());
}

// 녹화 시각은 SR 과 상관없다(R2.4) — 1년 틀린 SR(버림) · 0.5초 뛰는 SR(받음)이 와도 SR 을 받지 않은 시계와 ts 가 같고
// 불연속도 없다. SR 은 카메라 시계 진단(clock_skew_ms)에만 쓴다.
TEST(RtpClock, SenderReportsDoNotChangeTimestamps) {
  Cam plain, with_sr;
  for (int i = 0; i < 300; ++i) {
    auto& c = with_sr;
    if (i == 50) EXPECT_FALSE(c.clock.onSenderReport(ntpOf(c.wall() - 365LL * 86400 * 1'000'000), c.rtp(), c.wall()));
    if (i == 60) EXPECT_FALSE(c.clock.onSenderReport(ntpOf(c.wall() + 25LL * 3600 * 1'000'000), c.rtp(), c.wall()));
    if (i == 100) EXPECT_TRUE(c.clock.onSenderReport(ntpOf(c.wall()), c.rtp(), c.wall()));
    if (i == 200) EXPECT_TRUE(c.clock.onSenderReport(ntpOf(c.wall() + 500'000), c.rtp(), c.wall()));
    auto a = plain.frame(), b = with_sr.frame();
    EXPECT_EQ(a.ts_us, b.ts_us) << i;
    EXPECT_EQ(b.discontinuity, i == 0) << i;
  }
  auto skew = with_sr.clock.skewMs();  // 표본 둘(약 0 · 약 +500 ms)의 중앙값
  ASSERT_TRUE(skew);
  EXPECT_NEAR(static_cast<double>(*skew), 500.0, 50.0);
}

TEST(RtpClock, RtpJumpOfThreeSecondsReanchorsOnArrival) {
  Cam cam;
  for (int i = 0; i < 100; ++i) cam.frame();
  cam.rtp_offset += 3 * 90000;  // 카메라가 RTP 를 3초 뛰었다
  auto j = cam.frame();
  EXPECT_TRUE(j.discontinuity);
  EXPECT_EQ(j.ts_us, cam.last_wall);  // 받은 시각으로 다시 앵커 — 3초 앞으로 뛰지 않는다
  auto n = cam.frame();
  EXPECT_FALSE(n.discontinuity);
  EXPECT_NEAR(static_cast<double>(n.ts_us - j.ts_us), 33'333.0, 20.0);
}

TEST(RtpClock, RtpBackwardIsDiscontinuityAndStaysMonotonic) {
  Cam cam;
  for (int i = 0; i < 30; ++i) cam.frame();
  const int64_t last = cam.last_ts;
  cam.rtp_offset -= 10 * 90000;  // 카메라 재시작으로 RTP 가 뒤로
  auto b = cam.frame();
  EXPECT_TRUE(b.discontinuity);
  EXPECT_GT(b.ts_us, last);
}

// 카메라 수정 발진기가 ±100 ppm 틀려도 1시간 동안 ts 가 서버 시각(앵커 + 진짜 경과)에서 50 ms 안에 있다.
class RtpClockDrift : public ::testing::TestWithParam<double> {};

TEST_P(RtpClockDrift, FollowsCameraCrystalWithin50msForOneHour) {
  Cam cam(GetParam());
  int64_t anchor = 0, prev = 0, worst = 0;
  size_t bad = 0, disc = 0;
  for (int i = 0; i < 30 * 3600; ++i) {
    auto m = cam.frame();
    if (i == 0) anchor = m.ts_us - cam.last_t;
    else {
      bad += m.ts_us <= prev;
      disc += m.discontinuity;
    }
    prev = m.ts_us;
    worst = std::max<int64_t>(worst, std::llabs(m.ts_us - (anchor + cam.last_t)));
  }
  EXPECT_EQ(bad, 0u);
  EXPECT_EQ(disc, 0u);
  EXPECT_LT(worst, 50'000) << "보정하지 않으면 360 ms";
}

INSTANTIATE_TEST_SUITE_P(Ppm, RtpClockDrift, ::testing::Values(100.0, -100.0),
                         [](const auto& info) { return info.param > 0 ? std::string("fast") : std::string("slow"); });

TEST(RtpClock, ServerClockStepBackStaysMonotonic) {
  Cam cam;
  int64_t prev = 0;
  size_t bad = 0, disc = 0;
  for (int i = 0; i < 600; ++i) {
    if (i == 300) cam.wall_step = -2'000'000;  // 서버 시계를 2초 되돌렸다(단조 시계는 그대로)
    auto m = cam.frame();
    if (i > 0) {
      bad += m.ts_us <= prev;
      disc += m.discontinuity;
    }
    prev = m.ts_us;
  }
  EXPECT_EQ(bad, 0u);
  EXPECT_EQ(disc, 0u);  // 세션 안에서는 불연속이 아니다
  // 그 뒤 RTP 가 뛰어 다시 앵커를 잡으면 새 앵커(서버 시각)가 앞 시각보다 이르다 → 이어 붙이고 CLOCK_UNSYNCED
  cam.rtp_offset += 5 * 90000;
  auto j = cam.frame();
  EXPECT_TRUE(j.discontinuity);
  EXPECT_GT(j.ts_us, prev);
  EXPECT_TRUE(j.clock_unsynced);
  prev = j.ts_us;
  // slew(미디어 1초당 1 ms)로 서버 시각을 따라잡으면 CLOCK_UNSYNCED 가 풀린다(약 2초 → 약 2,000초).
  bool unsynced = true;
  for (int i = 0; i < 30 * 2400 && unsynced; ++i) {
    auto m = cam.frame();
    bad += m.ts_us <= prev;
    disc += m.discontinuity;
    prev = m.ts_us;
    unsynced = m.clock_unsynced;
  }
  EXPECT_EQ(bad, 0u);
  EXPECT_EQ(disc, 0u);
  EXPECT_FALSE(unsynced);
  EXPECT_NEAR(static_cast<double>(prev), static_cast<double>(cam.last_wall), 50'000.0);
}

TEST(RtpClock, NewSessionStartsAfterPreviousSessionLastTimestamp) {
  RtpClock c(90000, kUnixUs + 1'000'000);  // 앞 세션이 1초 뒤 시각까지 냈다(그사이 서버 시계가 뒤로 갔다)
  auto a = c.map(0, kUnixUs, 0);
  EXPECT_TRUE(a.discontinuity);
  EXPECT_GT(a.ts_us, kUnixUs + 1'000'000);
  EXPECT_TRUE(a.clock_unsynced);
  RtpClock d(90000, kUnixUs - 1'000'000);
  auto b = d.map(0, kUnixUs, 0);
  EXPECT_EQ(b.ts_us, kUnixUs);
  EXPECT_FALSE(b.clock_unsynced);
}

// 오디오 ts = 비디오 앵커 + 두 트랙의 SR 로 얻은 오프셋(R2.4)
TEST(RtpClock, AudioFollowsVideoAnchorThroughSenderReports) {
  const int64_t now0 = kUnixUs + 300'000;  // 카메라 시계가 서버보다 0.3초 늦다
  RtpClock video(90000), audio(8000);
  video.map(0, now0, 0);
  EXPECT_FALSE(video.tsAtCameraUs(kUnixUs));  // SR 전
  ASSERT_TRUE(video.onSenderReport(kNtp, 0, now0));     // 카메라 시각 kUnixUs = 비디오 RTP 0
  ASSERT_TRUE(audio.onSenderReport(kNtp, 1000, now0));  // 같은 순간 = 오디오 RTP 1000
  auto cam = audio.cameraUs(1000 + 8000);               // 오디오 1초 뒤
  ASSERT_TRUE(cam);
  EXPECT_EQ(*cam, kUnixUs + 1'000'000);
  EXPECT_EQ(video.tsAtCameraUs(*cam), now0 + 1'000'000);
  EXPECT_EQ(video.skewMs(), -300);
}

TEST(RtpClock, RtpTimestampWrapIsContinuous) {
  RtpClock c(90000);
  auto a = c.map(0xFFFFF000u, 1'000'000, 1'000'000);
  auto b = c.map(0x00000BB8u, 1'080'000, 1'080'000);  // 7096 틱 뒤, 32비트 감김
  EXPECT_FALSE(b.discontinuity);
  EXPECT_EQ(b.ts_us - a.ts_us, (0x100000000ll - 0xFFFFF000ll + 0xBB8) * 1'000'000 / 90000);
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
