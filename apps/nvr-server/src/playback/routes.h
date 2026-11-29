#pragma once
// 재생 REST(계약 8, PRD R12): GET /api/v1/recordings/timeline · /recordings/calendar · /events, POST /events/:id/ack.
// 카메라마다 권한으로 거르고(타임라인 · 달력 PLAYBACK, 이벤트 EVENT), 재생 시간 제한 이전 구간은 잘라 낸다.
#include <functional>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "api/alarms.h"
#include "api/api_server.h"
#include "auth/auth.h"
#include "nvrstore/recindex.h"

namespace nvr::server::playback {

// 노드를 넘는 타임라인(PRD R7.5 · H4-3). 녹화 위치 표에 다른 노드 구간이 있으면 그 노드에서 span 을 받아 합치고, 닿지 않으면
// elsewhere 로 낸다. nullptr 이면 자기 노드만.
struct PeerTimeline {
  std::string self;  // 이 노드 id
  // 그 카메라의 다른 노드 구간 (node_id, from_us, to_us — -1 = 녹화 중) 중 [from, to] 와 겹치는 것(녹화 위치 표)
  std::function<std::vector<std::tuple<std::string, int64_t, int64_t>>(const std::string& camera, int64_t from, int64_t to)>
      locations;
  // 그 노드의 span [[s,e,kind]](노드 간 GET /cluster/spans) — 닿지 않으면 nullopt
  std::function<std::optional<nlohmann::json>(const std::string& node, const std::string& camera, int64_t from, int64_t to)>
      fetch;
};

// alarms 가 있으면 GET /events 의 알람에 묶인 이벤트에 data.alarm_id · alarm_state · alarm_owner 를 싣는다(AlarmStore::annotate).
// retention_days(카메라 id → 보존 일수, 0 이하 = 무기한)가 비면 기본값(RecordingSettings, 30일)으로 달력 purged 를 정한다.
void registerRoutes(api::ApiServer& api, nvr::store::RecIndex& index, auth::PermissionEvaluator& perms,
                    const PeerTimeline* peers = nullptr, const api::AlarmStore* alarms = nullptr,
                    std::function<int(const std::string& camera_id)> retention_days = {});
// 노드 간 GET /cluster/spans 의 본문 — 이 노드 span [[s,e,kind]](stream 0)
nlohmann::json localSpans(nvr::store::RecIndex& index, const std::string& camera, int64_t from, int64_t to);

}  // namespace nvr::server::playback
