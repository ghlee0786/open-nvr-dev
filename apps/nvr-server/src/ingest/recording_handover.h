// 녹화 넘겨주기(make-before-break, PRD R7.3 · R7.5) — Active 에서 Standby 로 내려간 노드는 녹화하던 카메라를, 새 Active
// 하트비트 recording_digest 에서 녹화 중임을 본 뒤 겹침(overlap) 만큼 더 녹화하고 멈춘다. 새 Active 를 볼 수 없으면 계속.
// 시각은 부르는 쪽이 준다(단조 µs). 한 스레드(서버 주 루프)에서만 부른다.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace nvr::server::ingest {

class RecordingHandover {
 public:
  explicit RecordingHandover(int64_t overlap_us) : overlap_us_(overlap_us) {}
  // 내려가는 순간 녹화하던 카메라를 넘겨줄 목록에 더한다(이미 있는 것은 그대로).
  void begin(const std::set<std::string>& recording);
  // 새 Active 의 digest(nullopt = 볼 수 없음)를 보고 아직 녹화를 이어 갈 카메라를 돌려준다.
  std::set<std::string> tick(const std::optional<std::set<std::string>>& active_digest, int64_t now_us);
  // 양보(H5-4, R7.5 예외): 새 Active 의 하트비트 record_blocked(nullopt = 볼 수 없음)에 넘겨주기 카메라가 하트비트 두 번
  // 연속(heartbeat_us 가 다른 하트비트) 들어 있으면 그 카메라를 목록에서 빼고 감사 detail {camera, reason: session_limit} 을
  // 돌려준다 — 옛 노드가 녹화를 멈춰 세션을 돌려주게(break-before-make). tick 앞에 부른다.
  std::vector<nlohmann::json> yieldBlocked(const std::optional<std::set<std::string>>& blocked, int64_t heartbeat_us);
  // 녹화가 다시 허락됐다(Active · fenced) — 넘겨줄 것이 없다.
  void clear() {
    cams_.clear();
    blocked_rounds_.clear();
  }
  std::set<std::string> keep() const;

 private:
  int64_t overlap_us_;
  std::map<std::string, int64_t> cams_;  // 카메라 → 새 Active 가 녹화 중임을 이어서 본 첫 시각(-1 = 아직 못 봄)
  std::map<std::string, int> blocked_rounds_;  // 카메라 → record_blocked 에 이어서 든 하트비트 수
  int64_t last_heartbeat_us_ = 0;              // 마지막으로 센 하트비트
};

}  // namespace nvr::server::ingest
