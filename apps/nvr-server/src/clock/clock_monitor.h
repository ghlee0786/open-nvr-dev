#pragma once
// 서버 시계 감시(PRD R2.4). 시계를 맞추는 것은 OS NTP 클라이언트(w32time · chrony)이고, ClockMonitor 는 설정
// time.ntp_servers 에 10분마다 SNTP(RFC 4330) 질의를 해 오차만 잰다. |오차| > 1초거나 30분 넘게 응답이 없으면
// synced=false · system.clock_unsynced(심각) — 그동안 쓴 레코드에 CLOCK_UNSYNCED(Frame::clock_unsynced = !synced()).
// 또 step_check_ms 마다 벽시계 − 단조 시계의 차를 보고, step_threshold_ms 넘게 바뀌면 시각 도약(수동 시각 변경 · NTP 가
// 맞춘 결과)으로 on_step 을 부른다(V4 clock.step) — 도약 뒤에는 오차를 곧바로 다시 잰다.
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

namespace nvr::server::clock {

// SNTP 질의 한 번. server 는 "host" 또는 "host:port"(기본 123). 서버 시각 − 이 컴퓨터 시각(μs), 응답이 없거나
// 틀리면(모드 · 계층 · 경보 · 보낸 시각 되돌림) nullopt.
std::optional<int64_t> sntpOffsetUs(const std::string& server, int timeout_ms);

struct ClockMonitorOptions {
  std::vector<std::string> ntp_servers;  // time.ntp_servers. 비면 재지 않고 synced 로 둔다.
  int64_t interval_ms = 10 * 60 * 1000;
  int64_t max_offset_ms = 1000;
  int64_t no_reply_ms = 30 * 60 * 1000;
  int timeout_ms = 2000;  // 서버 하나의 응답 대기
  int64_t step_check_ms = 1000;
  int64_t step_threshold_ms = 1000;
  int64_t expiry_hold_after_step_ms = 24 * 3600 * 1000;  // 도약을 본 뒤 이만큼(단조 시계)은 trustedForExpiry false
  std::function<int64_t()> wall_us;  // 시험용 가짜 시계. 없으면 nvr::nowUs
  std::function<int64_t()> mono_us;  // 없으면 nvr::monotonicUs
};

class ClockMonitor {
 public:
  explicit ClockMonitor(ClockMonitorOptions opts);
  ~ClockMonitor();  // stop
  ClockMonitor(const ClockMonitor&) = delete;
  ClockMonitor& operator=(const ClockMonitor&) = delete;

  // synced 가 true → false 로 바뀔 때 한 번. data = {offset_ms, source} — system.clock_unsynced 이벤트로 남긴다.
  // 감시 스레드(또는 checkNow 를 부른 스레드)에서 부른다. start 전에 정한다.
  std::function<void(const nlohmann::json& data)> on_unsynced;
  // 시각 도약을 볼 때마다. data = {before_us(도약이 없었다면의 지금 시각), after_us(지금 벽시계), offset_ms(after − before)}.
  // 감시 스레드(또는 checkStep 을 부른 스레드)에서 부른다. start 전에 정한다.
  std::function<void(const nlohmann::json& data)> on_step;

  // 곧바로 한 번 재고 interval_ms 마다 다시 잰다.
  void start();
  void stop();
  // 서버를 차례로 물어 처음 답한 것으로 오차를 정한다.
  void checkNow();
  // 벽시계 도약을 한 번 본다(첫 호출은 기준만 잡는다). 도약이면 true.
  bool checkStep();

  bool synced() const;
  // 되돌릴 수 없는 보존(기간 만료 삭제 · DEK 파기 — StorageManager)에 이 벽시계를 써도 되는가: synced 이고 최근
  // expiry_hold_after_step_ms 안에 도약을 보지 않았다(리뷰 fcc9 MINOR 1).
  bool trustedForExpiry() const;
  // /system/health 의 clock: {synced, offset_ms, source, checked_us}
  nlohmann::json status() const;

 private:
  const ClockMonitorOptions opts_;
  mutable std::mutex mu_;
  bool synced_ = true;
  int64_t offset_ms_ = 0;
  std::string source_;
  int64_t checked_us_ = 0;
  int64_t last_reply_mono_us_;  // 마지막 응답(처음에는 만든 시각) — 단조 시계
  bool has_base_ = false;
  int64_t base_wall_us_ = 0, base_mono_us_ = 0;  // 마지막으로 본 벽시계 · 단조 시계
  bool stepped_ = false;
  int64_t last_step_mono_us_ = 0;  // 마지막 도약을 본 단조 시각
  std::condition_variable cv_;
  bool stop_ = false;
  std::thread th_;
};

}  // namespace nvr::server::clock
