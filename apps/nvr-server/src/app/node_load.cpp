#include "app/node_load.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fstream>
#include <sstream>
#include <string>
#endif

#include "nvrcore/time.h"

namespace nvr::server::app {

using nlohmann::json;

CpuTimes systemCpuTimes() {
#ifdef _WIN32
  FILETIME idle, kernel, user;
  if (!GetSystemTimes(&idle, &kernel, &user)) return {};
  auto u64 = [](const FILETIME& f) { return (uint64_t{f.dwHighDateTime} << 32) | f.dwLowDateTime; };
  return {u64(idle), u64(kernel) + u64(user)};  // kernel 시간에 idle 이 들어 있다
#else
  std::ifstream in("/proc/stat");
  std::string line;
  if (!std::getline(in, line) || line.rfind("cpu ", 0) != 0) return {};
  std::istringstream ss(line.substr(4));
  uint64_t v = 0, total = 0, idle = 0;
  for (int i = 0; ss >> v; ++i) {
    total += v;
    if (i == 3 || i == 4) idle += v;  // idle · iowait
  }
  return {idle, total};
#endif
}

NodeLoadMeter::NodeLoadMeter(std::function<int64_t()> rx_bytes, std::function<int64_t()> written_bytes,
                             std::function<CpuTimes()> cpu, std::function<int64_t()> now_us)
    : rx_(std::move(rx_bytes)),
      written_(std::move(written_bytes)),
      cpu_(std::move(cpu)),
      now_(now_us ? std::move(now_us) : std::function<int64_t()>([] { return nvr::monotonicUs(); })) {}

json NodeLoadMeter::sample() {
  std::lock_guard lk(mu_);
  const int64_t now = now_();
  if (has_prev_ && now - prev_us_ < 1'000'000) return last_;
  const int64_t rx = rx_ ? rx_() : 0, written = written_ ? written_() : 0;
  const CpuTimes cpu = cpu_ ? cpu_() : CpuTimes{};
  if (has_prev_) {
    const double secs = static_cast<double>(now - prev_us_) / 1e6;
    json out = json::object();
    out["rx_mbps"] = rx >= prev_rx_ ? static_cast<double>(rx - prev_rx_) * 8 / 1e6 / secs : 0.0;
    out["write_mbs"] = written >= prev_written_ ? static_cast<double>(written - prev_written_) / 1e6 / secs : 0.0;
    const uint64_t dt = cpu.total - prev_cpu_.total, didle = cpu.idle - prev_cpu_.idle;
    if (cpu.total > prev_cpu_.total && cpu.idle >= prev_cpu_.idle)
      out["cpu_pct"] = didle >= dt ? 0.0 : 100.0 * static_cast<double>(dt - didle) / static_cast<double>(dt);
    last_ = std::move(out);
  }
  has_prev_ = true;
  prev_us_ = now;
  prev_rx_ = rx;
  prev_written_ = written;
  prev_cpu_ = cpu;
  return last_;
}

}  // namespace nvr::server::app
