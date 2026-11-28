#include "clock/clock_monitor.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>

#include <asio/io_context.hpp>
#include <asio/ip/udp.hpp>

#include "nvrcore/time.h"

namespace nvr::server::clock {

namespace {

using asio::ip::udp;

// 1900-01-01 과 1970-01-01 사이의 초
constexpr int64_t kNtpUnixOffset = 2208988800LL;

uint64_t toNtp(int64_t unix_us) {
  const auto sec = static_cast<uint64_t>(unix_us / 1'000'000 + kNtpUnixOffset);  // 2036 년 뒤에는 32비트로 감긴다
  const auto frac = (static_cast<uint64_t>(unix_us % 1'000'000) << 32) / 1'000'000;
  return sec << 32 | (frac & 0xFFFFFFFFull);
}

int64_t fromNtp(uint64_t ntp) {
  auto sec = static_cast<int64_t>(ntp >> 32);
  if (sec < 0x80000000LL) sec += 0x100000000LL;  // 최상위 비트가 0 이면 다음 시대(RFC 4330 3)
  return (sec - kNtpUnixOffset) * 1'000'000 + static_cast<int64_t>(((ntp & 0xFFFFFFFFull) * 1'000'000ull) >> 32);
}

uint64_t get64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 0; i < 8; ++i) v = v << 8 | p[i];
  return v;
}

}  // namespace

std::optional<int64_t> sntpOffsetUs(const std::string& server, int timeout_ms) {
  std::string host = server, port = "123";
  if (const size_t c = server.rfind(':'); c != std::string::npos && server.find(':') == c) {
    host = server.substr(0, c);
    port = server.substr(c + 1);
  }
  asio::io_context io;
  std::error_code ec;
  udp::resolver resolver(io);
  auto eps = resolver.resolve(host, port, ec);
  if (ec || eps.empty()) return std::nullopt;
  const udp::endpoint ep = *eps.begin();
  udp::socket sock(io);
  sock.open(ep.protocol(), ec);
  if (ec) return std::nullopt;

  std::array<uint8_t, 48> req{};
  req[0] = 0x23;  // LI 0 · VN 4 · Mode 3(클라이언트)
  const int64_t t1 = nvr::nowUs();
  const uint64_t t1_ntp = toNtp(t1);
  for (int i = 0; i < 8; ++i) req[40 + i] = static_cast<uint8_t>(t1_ntp >> (56 - 8 * i));
  sock.send_to(asio::buffer(req), ep, 0, ec);
  if (ec) return std::nullopt;

  std::array<uint8_t, 128> resp{};
  udp::endpoint from;
  size_t n = 0;
  int64_t t4 = 0;
  sock.async_receive_from(asio::buffer(resp), from, [&](std::error_code e, size_t len) {
    if (e) return;
    t4 = nvr::nowUs();
    n = len;
  });
  io.run_for(std::chrono::milliseconds(timeout_ms));
  if (n < 48) return std::nullopt;
  // 서버 응답(Mode 4) · 경보 아님(LI ≠ 3) · 계층 1~15 · 우리가 보낸 시각을 그대로 돌려줌(RFC 4330 5)
  const int li = resp[0] >> 6, mode = resp[0] & 7, stratum = resp[1];
  if (li == 3 || mode != 4 || stratum < 1 || stratum > 15 || get64(&resp[24]) != t1_ntp || get64(&resp[40]) == 0)
    return std::nullopt;
  const int64_t t2 = fromNtp(get64(&resp[32])), t3 = fromNtp(get64(&resp[40]));
  return ((t2 - t1) + (t3 - t4)) / 2;
}

ClockMonitor::ClockMonitor(ClockMonitorOptions opts)
    : opts_(std::move(opts)), last_reply_mono_us_(opts_.mono_us ? opts_.mono_us() : nvr::monotonicUs()) {}

ClockMonitor::~ClockMonitor() { stop(); }

void ClockMonitor::start() {
  std::lock_guard lk(mu_);
  if (th_.joinable()) return;
  stop_ = false;
  th_ = std::thread([this] {
    std::unique_lock lk2(mu_);
    auto next_check = std::chrono::steady_clock::now();
    while (!stop_) {
      lk2.unlock();
      // 도약 뒤에는 오차를 곧바로 다시 잰다.
      if (checkStep()) next_check = std::chrono::steady_clock::now();
      if (std::chrono::steady_clock::now() >= next_check) {
        checkNow();
        next_check = std::chrono::steady_clock::now() + std::chrono::milliseconds(opts_.interval_ms);
      }
      lk2.lock();
      cv_.wait_for(lk2, std::chrono::milliseconds(std::min(opts_.step_check_ms, opts_.interval_ms)),
                   [this] { return stop_; });
    }
  });
}

void ClockMonitor::stop() {
  {
    std::lock_guard lk(mu_);
    stop_ = true;
  }
  cv_.notify_all();
  if (th_.joinable()) th_.join();
}

void ClockMonitor::checkNow() {
  if (opts_.ntp_servers.empty()) return;
  std::optional<int64_t> off;
  std::string src;
  for (const auto& s : opts_.ntp_servers)
    if ((off = sntpOffsetUs(s, opts_.timeout_ms))) {
      src = s;
      break;
    }
  const int64_t mono = opts_.mono_us ? opts_.mono_us() : nvr::monotonicUs();
  nlohmann::json fire;
  {
    std::lock_guard lk(mu_);
    checked_us_ = opts_.wall_us ? opts_.wall_us() : nvr::nowUs();
    bool ok = synced_;  // 응답이 없으면 30분까지는 앞 판정을 둔다
    if (off) {
      offset_ms_ = *off / 1000;
      source_ = src;
      last_reply_mono_us_ = mono;
      ok = std::llabs(offset_ms_) <= opts_.max_offset_ms;
    } else if (mono - last_reply_mono_us_ > opts_.no_reply_ms * 1000) {
      ok = false;
    }
    if (synced_ && !ok) fire = {{"offset_ms", offset_ms_}, {"source", source_}};
    synced_ = ok;
  }
  if (!fire.is_null() && on_unsynced) on_unsynced(fire);
}

bool ClockMonitor::checkStep() {
  const int64_t wall = opts_.wall_us ? opts_.wall_us() : nvr::nowUs();
  const int64_t mono = opts_.mono_us ? opts_.mono_us() : nvr::monotonicUs();
  nlohmann::json fire;
  {
    std::lock_guard lk(mu_);
    if (has_base_) {
      const int64_t expected = base_wall_us_ + (mono - base_mono_us_);
      if (std::llabs(wall - expected) > opts_.step_threshold_ms * 1000)
        fire = {{"before_us", expected}, {"after_us", wall}, {"offset_ms", (wall - expected) / 1000}};
    if (!fire.is_null()) {
      stepped_ = true;
      last_step_mono_us_ = mono;
    }
    }
    has_base_ = true;
    base_wall_us_ = wall;
    base_mono_us_ = mono;
  }
  if (fire.is_null()) return false;
  if (on_step) on_step(fire);
  return true;
}

bool ClockMonitor::synced() const {
  std::lock_guard lk(mu_);
  return synced_;
}

bool ClockMonitor::trustedForExpiry() const {
  const int64_t mono = opts_.mono_us ? opts_.mono_us() : nvr::monotonicUs();
  std::lock_guard lk(mu_);
  if (!synced_) return false;
  return !stepped_ || mono - last_step_mono_us_ >= opts_.expiry_hold_after_step_ms * 1000;
}

nlohmann::json ClockMonitor::status() const {
  std::lock_guard lk(mu_);
  return {{"synced", synced_}, {"offset_ms", offset_ms_}, {"source", source_}, {"checked_us", checked_us_}};
}

}  // namespace nvr::server::clock
