#pragma once
// 녹화 위치 표(PRD R7.5 · H4-2) — recording_locations 는 실제로 녹화된 구간(복제 대상). 각 노드는 자기 recindex 의 span 을 읽어
// 열림 · 닫힘을 묶어(1초 · 100건) Active 에 올리고(POST /api/v1/cluster/spans, 노드 간 7444), Active 가 기록한다. 올릴 수 없는
// 동안(fenced · Active 없음)은 노드 디스크 큐에 쌓는다. to_us null = 녹화 중. 노드는 카메라마다 지금 열린 행 하나를 따로 기억하고
// (디스크에도), 녹화 중이면 1분마다 다시 알린다. Active 는 하트비트가 끊긴 노드의 열린 행을 마지막 알림 시각으로 닫는다.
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

// 녹화 중인 카메라의 마지막 span 끝이 지금에서 이만큼 안이면 열린 구간 — 세그먼트는 닫힐 때만 색인되므로 segment_seconds
// 최대(60초) + 2초(t183 5f12 리뷰 M1 ①)
inline constexpr int64_t kOpenGapUs = 62'000'000;

// POST /cluster/spans 본문 {spans:[{camera_id, stream, from_us, to_us|null, reason}]} 을 Active 가 기록한다. node_id 는 본문이
// 아니라 보낸 노드(피어 인증서 id). 200 · 400(틀린 본문 — 아무것도 쓰지 않음) · 409(Active 가 아님). out 은 응답 본문.
int acceptReport(db::Database& db, const std::string& node_id, int64_t epoch, bool is_active, const nlohmann::json& body,
                 nlohmann::json* out);
// 그 노드의 열린 행(to_us null)을 마지막 알림 시각 reported_us 로 닫는다 — Active 가 하트비트가 끊긴 노드에(리뷰 M1 ③).
// 닫은 수. 노드가 돌아와 녹화 중이면 다음 다시 알림이 행을 다시 연다.
int closeOpenRows(db::Database& db, const std::string& node_id);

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
    int64_t open_gap_us = kOpenGapUs;  // 녹화 중 카메라의 마지막 span 끝이 이만큼 안이면 열림
    int64_t refresh_us = 60'000'000;  // 열린 행을 다시 알리는 간격
  };
  explicit SpanReporter(Deps deps);
  // 1초마다 부른다(시험은 직접). 바뀐 span 을 큐에 넣고, 큐를 100건씩 Active 에 올린다(자기가 Active 면 바로 기록).
  void tick(int64_t now_us);
  size_t queued() const { return queue_.size(); }

 private:
  void save();
  struct Open {
    int64_t from = 0;     // 행 키(보낸 from_us) — 보존 정리로 span 시작이 옮겨 가도 그대로 쓴다
    int64_t end = 0;      // 마지막으로 본 span 끝
    int64_t sent_us = 0;  // 마지막으로 열린 행을 보낸 시각
  };
  Deps d_;
  std::vector<nlohmann::json> queue_;
  std::map<std::string, std::string> reason_;                       // 카메라 → 마지막 reason(녹화가 멈춘 뒤 닫을 때 쓴다)
  std::map<std::tuple<std::string, int, int64_t>, int64_t> sent_;  // (카메라, stream, from) → 보낸 to(닫힌 것)
  std::map<std::string, Open> open_;                               // 카메라 → 지금 열린 행(stream 0)
};

}  // namespace nvr::server::locations
