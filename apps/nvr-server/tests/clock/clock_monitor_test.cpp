// ClockMonitor(PRD R2.4) — 자기 스레드에서 도는 가짜 SNTP 서버로 오차 측정 · |오차| > 1초 · 무응답 판정을 본다.
#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <thread>

#include <asio.hpp>

#include "clock/clock_monitor.h"
#include "nvrcore/time.h"

using namespace nvr::server::clock;
using asio::ip::udp;

namespace {

constexpr int64_t kNtpUnixOffset = 2208988800LL;

void put64(uint8_t* p, uint64_t v) {
  for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (56 - 8 * i));
}

uint64_t ntpOf(int64_t unix_us) {
  return static_cast<uint64_t>(unix_us / 1'000'000 + kNtpUnixOffset) << 32 |
         ((static_cast<uint64_t>(unix_us % 1'000'000) << 32) / 1'000'000);
}

// 요청마다 "지금 + offset_us" 를 받은 · 보낸 시각으로 답한다.
class FakeSntp {
 public:
  FakeSntp() : sock_(io_, udp::endpoint(asio::ip::make_address_v4("127.0.0.1"), 0)) {
    receive();
    th_ = std::thread([this] { io_.run(); });
  }
  ~FakeSntp() {
    io_.stop();
    th_.join();
  }
  std::string address() const { return "127.0.0.1:" + std::to_string(sock_.local_endpoint().port()); }
  std::atomic<int64_t> offset_us{0};
  std::atomic<int> stratum{2};

 private:
  void receive() {
    sock_.async_receive_from(asio::buffer(buf_), from_, [this](std::error_code ec, size_t n) {
      if (ec) return;
      if (n >= 48) {
        std::array<uint8_t, 48> r{};
        r[0] = 0x24;  // LI 0 · VN 4 · Mode 4(서버)
        r[1] = static_cast<uint8_t>(stratum.load());
        std::copy(buf_.begin() + 40, buf_.begin() + 48, r.begin() + 24);  // 받은 transmit → originate
        const uint64_t t = ntpOf(nvr::nowUs() + offset_us.load());
        put64(&r[32], t);
        put64(&r[40], t);
        std::error_code wec;
        sock_.send_to(asio::buffer(r), from_, 0, wec);
      }
      receive();
    });
  }

  asio::io_context io_;
  udp::socket sock_;
  udp::endpoint from_;
  std::array<uint8_t, 128> buf_{};
  std::thread th_;
};

// 아무도 듣지 않는 UDP 주소(바인드했다 닫은 포트)
std::string deadAddress() {
  asio::io_context io;
  udp::socket s(io, udp::endpoint(asio::ip::make_address_v4("127.0.0.1"), 0));
  return "127.0.0.1:" + std::to_string(s.local_endpoint().port());
}

}  // namespace

TEST(ClockMonitor, SntpOffsetMatchesServer) {
  FakeSntp ntp;
  ntp.offset_us = 3'000'000;
  auto off = sntpOffsetUs(ntp.address(), 2000);
  ASSERT_TRUE(off);
  EXPECT_NEAR(static_cast<double>(*off), 3'000'000.0, 200'000.0);
  ntp.offset_us = -1'500'000;
  off = sntpOffsetUs(ntp.address(), 2000);
  ASSERT_TRUE(off);
  EXPECT_NEAR(static_cast<double>(*off), -1'500'000.0, 200'000.0);
  // 계층 0(Kiss-o'-Death) 응답은 쓰지 않는다.
  ntp.stratum = 0;
  EXPECT_FALSE(sntpOffsetUs(ntp.address(), 2000));
}

TEST(ClockMonitor, OffsetOverOneSecondIsUnsyncedOnceAndRecovers) {
  FakeSntp ntp;
  ClockMonitorOptions o;
  o.ntp_servers = {deadAddress(), ntp.address()};  // 첫 서버가 답하지 않으면 다음 서버
  o.timeout_ms = 500;
  ClockMonitor m(o);
  int fired = 0;
  nlohmann::json data;
  m.on_unsynced = [&](const nlohmann::json& d) {
    ++fired;
    data = d;
  };

  ntp.offset_us = 200'000;
  m.checkNow();
  EXPECT_TRUE(m.synced());
  auto st = m.status();
  EXPECT_TRUE(st["synced"].get<bool>());
  EXPECT_NEAR(st["offset_ms"].get<double>(), 200.0, 150.0);
  EXPECT_EQ(st["source"], ntp.address());
  EXPECT_GT(st["checked_us"].get<int64_t>(), 0);

  ntp.offset_us = 2'500'000;
  m.checkNow();
  m.checkNow();
  EXPECT_FALSE(m.synced());
  EXPECT_FALSE(m.trustedForExpiry());  // 동기화가 깨진 동안은 보존 만료 · 파기를 미룬다(리뷰 fcc9 MINOR 1)
  EXPECT_EQ(fired, 1);  // 바뀔 때 한 번
  EXPECT_NEAR(data["offset_ms"].get<double>(), 2500.0, 150.0);
  EXPECT_EQ(data["source"], ntp.address());

  ntp.offset_us = 0;
  m.checkNow();
  EXPECT_TRUE(m.synced());
  EXPECT_TRUE(m.trustedForExpiry());
}

TEST(ClockMonitor, NoReplyLongerThanLimitIsUnsynced) {
  ClockMonitorOptions o;
  o.ntp_servers = {deadAddress()};
  o.timeout_ms = 300;
  o.no_reply_ms = 60'000;
  ClockMonitor m(o);
  int fired = 0;
  m.on_unsynced = [&](const nlohmann::json&) { ++fired; };
  m.checkNow();
  EXPECT_TRUE(m.synced());  // 아직 무응답 한도 안
  ClockMonitorOptions o2 = o;
  o2.no_reply_ms = 0;
  ClockMonitor m2(o2);
  m2.on_unsynced = [&](const nlohmann::json&) { ++fired; };
  m2.checkNow();
  EXPECT_FALSE(m2.synced());
  EXPECT_EQ(fired, 1);
}

TEST(ClockMonitor, NoServersStaysSyncedAndStartStops) {
  ClockMonitor m(ClockMonitorOptions{});
  m.start();
  m.checkNow();
  EXPECT_TRUE(m.synced());
  m.stop();
  m.stop();
}
