#include <algorithm>
#include <limits>

#include "api/core_routes.h"
#include "media/ticket.h"
#include "nvrcore/time.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;
namespace perm = nvr::perm;

namespace {

constexpr size_t kMaxCameras = 64;

json itemError(const std::string& cam, const std::string& code, const std::string& message, json details = nullptr) {
  json e{{"code", code}, {"message", message}};
  if (!details.is_null()) e["details"] = std::move(details);
  return {{"camera", cam}, {"error", e}};
}

}  // namespace

// POST /media-endpoints {mode, cameras:[…], from_us?, to_us?} → {items:[{camera, endpoints, ticket} 또는 {camera, error}]}
// (PRD R12.2 · R19.5) — 그리드 · 동기 재생을 위해 GET /cameras/{id}/media-endpoint 를 카메라마다 한 번에(최대 64대).
// 권한(LIVE · PLAYBACK)과 재생 시간 제한은 카메라마다 보고, 안 되는 카메라는 그 항목만 error 다.
void registerMediaEndpointRoutes(ApiServer& api, RouteContext& d) {
  api.route("POST", "/api/v1/media-endpoints", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    if (!d.tickets) return sendError(res, 404, "not_found", "미디어 티켓을 쓸 수 없는 구성이다");
    const json b = body(req);
    const std::string mode = b.value("mode", "");
    if (mode != "live" && mode != "playback")
      return sendError(res, 400, "bad_request", "mode 는 live|playback 이다", {{"field", "mode"}});
    const auto cameras = b.value("cameras", std::vector<std::string>{});
    if (cameras.empty() || cameras.size() > kMaxCameras)
      return sendError(res, 400, "bad_request", "cameras 는 1~64대다", {{"field", "cameras"}});
    const uint32_t need = mode == "live" ? perm::LIVE : perm::PLAYBACK;
    const int64_t from = b.value("from_us", int64_t{0});
    const int64_t to = b.value("to_us", std::numeric_limits<int64_t>::max());
    if (need == perm::PLAYBACK && from > to)
      return sendError(res, 400, "bad_request", "from_us · to_us 가 틀렸다", {{"field", "from_us"}});

    const int64_t now = nvr::nowUs();
    const auto key = d.tickets->current();
    json items = json::array();
    for (const auto& cam : cameras) {
      if (!(d.perms->cameraPerms(p, cam) & need)) {
        items.push_back(itemError(cam, "forbidden", "이 카메라의 " + mode + " 권한이 없다"));
        continue;
      }
      media::MediaTicket t{p.user_id, cam, need, 0, 0, now + media::kTicketLifetimeUs, p.session_id, d.auth->permEpoch()};
      json range_from = nullptr, range_to = nullptr;
      if (need == perm::PLAYBACK) {
        // 재생 시간 제한보다 이른 구간은 잘라 낸다. 구간 전체가 제한 이전이면 그 카메라만 거절한다.
        const int64_t floor = d.perms->playbackFloorUs(p, cam, now);
        t.from_us = std::max(from, floor);
        t.to_us = to;
        if (t.to_us < t.from_us) {
          items.push_back(itemError(cam, "playback_limit", "재생 시간 제한보다 이른 구간이다",
                                    {{"allowed_from_us", floor}, {"allowed_to_us", now}}));
          continue;
        }
        range_from = t.from_us;
        range_to = t.to_us;
      }
      json ep{{"url", d.media_url_for ? d.media_url_for(req) : d.media_url}, {"node_id", d.node_id}, {"from_us", range_from}, {"to_us", range_to}};
      items.push_back({{"camera", cam}, {"endpoints", json::array({ep})}, {"ticket", media::issueTicket(t, key)}});
    }
    sendJson(res, 200, {{"items", items}});
  });
}

}  // namespace nvr::server::api
