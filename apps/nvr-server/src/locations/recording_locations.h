#pragma once
// 녹화 위치 표(PRD R7.5 · H4-2) — recording_locations 는 실제로 녹화된 구간(복제 대상). 각 노드는 자기 recindex 의 span 을 읽어
// 열림 · 닫힘을 묶어(1초 · 100건) Active 에 올리고(POST /api/v1/cluster/spans, 노드 간 7444), Active 가 기록한다. 올릴 수 없는
// 동안(fenced · Active 없음)은 노드 디스크 큐에 쌓는다. to_us null = 녹화 중.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "db/database.h"
#include "nvrstore/recindex.h"

namespace nvr::server::locations {

// POST /cluster/spans 본문 {spans:[{camera_id, stream, from_us, to_us|null, reason}]} 을 Active 가 기록한다. node_id 는 본문이
// 아니라 보낸 노드(피어 인증서 id). 200 · 400(틀린 본문 — 아무것도 쓰지 않음) · 409(Active 가 아님). out 은 응답 본문.
int acceptReport(db::Database& db, const std::string& node_id, int64_t epoch, bool is_active, const nlohmann::json& body,
                 nlohmann::json* out);

class SpanReporter {
 public:
  struct Deps {
    store::RecIndex* index = nullptr;
    db::Database* db = nullptr;
    std::string node_id;
    std::function<std::vector<std::pair<std::string, std::string>>()> recording;  // 지금 녹화하는 (카메라, reason)
    std::function<bool()> is_active;
    std::function<int64_t()> epoch;
    std::function<bool(const nlohmann::json& body)> send_to_active;  // false = 닿지 않음(큐에 남긴다)
    std::filesystem::path queue_path;                                // 노드 디스크 큐(JSON)
    int64_t closed_gap_us = 2'000'000;  // span 끝에서 이만큼 새 세그먼트가 없으면 닫힌 구간(recindex 가 2초 안이면 잇는다)
  };
  explicit SpanReporter(Deps deps);
  // 1초마다 부른다(시험은 직접). 바뀐 span 을 큐에 넣고, 큐를 100건씩 Active 에 올린다(자기가 Active 면 바로 기록).
  void tick(int64_t now_us);
  size_t queued() const { return queue_.size(); }

 private:
  void save();
  Deps d_;
  std::vector<nlohmann::json> queue_;
  std::map<std::string, std::string> reason_;                       // 카메라 → 마지막 reason(녹화가 멈춘 뒤 닫을 때 쓴다)
  std::map<std::tuple<std::string, int, int64_t>, int64_t> sent_;  // (카메라, stream, from) → 보낸 to(-1 = 열림)
};

}  // namespace nvr::server::locations
