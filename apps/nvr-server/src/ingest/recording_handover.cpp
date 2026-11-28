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

std::set<std::string> RecordingHandover::keep() const {
  std::set<std::string> out;
  for (const auto& [c, _] : cams_) out.insert(c);
  return out;
}

}  // namespace nvr::server::ingest
