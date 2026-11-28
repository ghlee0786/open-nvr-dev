#include "ingest/recording_gap.h"

#include <algorithm>

namespace nvr::server::ingest {

void RecordingGapMeter::begin(std::string reason, std::string from, int64_t epoch, int64_t now_us) {
  active_ = true;
  reason_ = std::move(reason);
  from_ = std::move(from);
  epoch_ = epoch;
  since_us_ = now_us;
  gaps_ms_.clear();
}

std::optional<nlohmann::json> RecordingGapMeter::tick(const std::set<std::string>& recording,
                                                      const std::map<std::string, int64_t>& old_seen, int64_t now_us) {
  if (!active_) return std::nullopt;
  nlohmann::json unmeasured = nlohmann::json::array();
  for (const auto& [cam, last] : old_seen) {
    if (last < since_us_ - window_us_ || gaps_ms_.count(cam)) continue;
    if (recording.count(cam))
      gaps_ms_[cam] = now_us - last <= still_us_ ? 0 : (now_us - last) / 1000;
    else
      unmeasured.push_back(cam);
  }
  if (!unmeasured.empty() && now_us - since_us_ < timeout_us_) return std::nullopt;
  active_ = false;
  nlohmann::json gaps = nlohmann::json::object();
  int64_t max_ms = 0;
  for (const auto& [cam, ms] : gaps_ms_) {
    gaps[cam] = ms;
    max_ms = std::max(max_ms, ms);
  }
  return nlohmann::json{{"reason", reason_}, {"from", from_},   {"epoch", epoch_},
                        {"gaps", gaps},      {"max_gap_ms", max_ms}, {"unmeasured", unmeasured}};
}

nlohmann::json sseMaxGapMs(const nlohmann::json& detail) {
  const auto g = detail.find("gaps");
  if (g == detail.end() || !g->is_object() || g->empty()) return nullptr;
  return detail.value("max_gap_ms", nlohmann::json());
}

}  // namespace nvr::server::ingest
