// 전환 공백 실측(PRD R7.6 「실제 공백은 카메라마다 잰다」 · H5-2) — 새 Active 는 옛 Active 가 녹화하던 카메라가 자기 녹화
// digest 에 처음 나타날 때 공백 = 그 시각 − 옛 노드의 하트비트 digest 에서 그 카메라를 마지막으로 본 시각(아직 녹화 중으로
// 보이면 0 — make-before-break). 하트비트 · 1초 tick 해상도라 조금 크게 잰다. 시각은 벽시계 µs(이 노드). 한 스레드에서만.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>

#include <nlohmann/json.hpp>

namespace nvr::server::ingest {

class RecordingGapMeter {
 public:
  // still_recording_us: 옛 노드를 이만큼 안에 녹화 중으로 봤으면 공백 0. seen_window_us: begin 앞 이만큼 안에 본 카메라만
  // 옛 Active 의 녹화로 센다. timeout_us: 그 뒤에도 새 노드가 녹화하지 못한 카메라는 unmeasured.
  explicit RecordingGapMeter(int64_t still_recording_us = 2'000'000, int64_t seen_window_us = 30'000'000,
                             int64_t timeout_us = 60'000'000)
      : still_us_(still_recording_us), window_us_(seen_window_us), timeout_us_(timeout_us) {}
  // 이 노드가 Active 가 됐다(reason failover · switchover, from = 앞 Active).
  void begin(std::string reason, std::string from, int64_t epoch, int64_t now_us);
  bool active() const { return active_; }
  const std::string& from() const { return from_; }
  // recording = 이 노드가 지금 녹화하는 카메라, old_seen = 옛 노드 digest 에서 카메라를 마지막으로 본 시각. 모두 재거나
  // timeout 이 지나면 감사 detail {reason, from, epoch, gaps:{카메라: ms}, max_gap_ms, unmeasured:[카메라…]} 를 한 번 돌려준다.
  std::optional<nlohmann::json> tick(const std::set<std::string>& recording, const std::map<std::string, int64_t>& old_seen,
                                     int64_t now_us);

 private:
  int64_t still_us_, window_us_, timeout_us_;
  bool active_ = false;
  std::string reason_, from_;
  int64_t epoch_ = 0, since_us_ = 0;
  std::map<std::string, int64_t> gaps_ms_;  // 잰 카메라
};

// SSE cluster 전환 이벤트의 max_gap_ms — tick 이 낸 detail 에서 잰 카메라가 있으면 max_gap_ms, 없으면 null.
nlohmann::json sseMaxGapMs(const nlohmann::json& detail);

}  // namespace nvr::server::ingest
