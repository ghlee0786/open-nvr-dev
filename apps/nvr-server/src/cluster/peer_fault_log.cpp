#include "cluster/peer_fault_log.h"

#include "nvrcore/log.h"
#include "nvrcore/time.h"

namespace nvr::server::cluster {

namespace {
constexpr int64_t kWindowUs = 60'000'000;
constexpr size_t kMaxBundles = 256;
}  // namespace

PeerFaultLog::PeerFaultLog(std::function<void(const nlohmann::json&)> sink, std::function<int64_t()> now_us)
    : sink_(std::move(sink)), now_us_(std::move(now_us)) {}

void PeerFaultLog::fault(const std::string& dir, const std::string& node, const std::string& reason,
                         const std::string& detail) {
  const int64_t t = now_us_ ? now_us_() : nvr::monotonicUs();
  int count = 1;
  {
    std::lock_guard lk(mu_);
    if (bundles_.size() >= kMaxBundles) bundles_.clear();
    const auto [it, fresh] = bundles_.try_emplace(dir + "|" + node + "|" + reason, Bundle{t, 0});
    if (!fresh) {
      if (t - it->second.start_us < kWindowUs) {
        ++it->second.suppressed;
        return;
      }
      count += it->second.suppressed;
      it->second = Bundle{t, 0};
    }
  }
  nlohmann::json j{{"level", "warn"}, {"event", "cluster.peer_fault"}, {"dir", dir}, {"node", node},
                   {"reason", reason}, {"count", count}};
  if (!detail.empty()) j["detail"] = detail;
  sink_ ? sink_(j) : nvr::log::json(j);
}

PeerFaultLog& PeerFaultLog::instance() {
  static PeerFaultLog log;
  return log;
}

}  // namespace nvr::server::cluster
