#include "ingest/recording_handover.h"

namespace nvr::server::ingest {

void RecordingHandover::begin(const std::set<std::string>& recording) {
  for (const auto& c : recording) cams_.emplace(c, -1);
}

std::set<std::string> RecordingHandover::tick(const std::optional<std::set<std::string>>& active_digest, int64_t now_us) {
  for (auto it = cams_.begin(); it != cams_.end();) {
    if (!active_digest || !active_digest->count(it->first)) {
      it->second = -1;  // 확인이 끊기면 겹침을 처음부터 다시 센다
      ++it;
      continue;
    }
    if (it->second < 0) it->second = now_us;
    if (now_us - it->second >= overlap_us_)
      it = cams_.erase(it);
    else
      ++it;
  }
  return keep();
}

std::vector<nlohmann::json> RecordingHandover::yieldBlocked(const std::optional<std::set<std::string>>& blocked,
                                                             int64_t heartbeat_us) {
  constexpr int kRounds = 2;
  std::vector<nlohmann::json> out;
  if (!blocked) {
    blocked_rounds_.clear();
    return out;
  }
  if (heartbeat_us == last_heartbeat_us_) return out;  // 같은 하트비트는 한 번만 센다
  last_heartbeat_us_ = heartbeat_us;
  for (auto it = cams_.begin(); it != cams_.end();) {
    int& n = blocked_rounds_[it->first];
    n = blocked->count(it->first) ? n + 1 : 0;
    if (n < kRounds) {
      ++it;
      continue;
    }
    out.push_back({{"camera", it->first}, {"reason", "session_limit"}, {"rounds", n}});
    blocked_rounds_.erase(it->first);
    it = cams_.erase(it);
  }
  return out;
}

std::set<std::string> RecordingHandover::keep() const {
  std::set<std::string> out;
  for (const auto& [c, _] : cams_) out.insert(c);
  return out;
}

}  // namespace nvr::server::ingest
