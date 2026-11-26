#include "media/endpoint_routes.h"

#include <algorithm>
#include <charconv>
#include <limits>
#include <optional>

#include "nvrcore/time.h"

namespace nvr::server::media {

using nlohmann::json;
namespace perm = nvr::perm;

namespace {

// 없으면 dflt, 숫자가 아니면 nullopt
std::optional<int64_t> param(const httplib::Request& req, const char* name, int64_t dflt) {
  if (!req.has_param(name)) return dflt;
  const auto s = req.get_param_value(name);
  int64_t v = 0;
  if (s.empty() || std::from_chars(s.data(), s.data() + s.size(), v).ptr != s.data() + s.size()) return std::nullopt;
  return v;
}

}  // namespace

void registerEndpointRoutes(api::ApiServer& api, auth::PermissionEvaluator& perms, ITicketKeys& keys,
                            EndpointOptions opts) {
  api.route("GET", "/api/v1/cameras/:id/media-endpoint", "",
            [&perms, &keys, opts](const httplib::Request& req, httplib::Response& res, const auth::Principal& p) {
              const std::string cam = req.path_params.at("id"), mode = req.get_param_value("mode");
              if (mode != "live" && mode != "playback")
                return api::sendError(res, 400, "bad_request", "mode 는 live|playback 이다");
              const uint32_t need = mode == "live" ? perm::LIVE : perm::PLAYBACK;
              if (!(perms.cameraPerms(p, cam) & need))
                return api::sendError(res, 403, "forbidden", "이 카메라의 " + mode + " 권한이 없다");
              const int64_t now = nvr::nowUs();
              MediaTicket t{p.user_id, cam, need, 0, 0, now + kTicketLifetimeUs, p.session_id,
                            opts.perm_epoch ? opts.perm_epoch() : -1};
              json range_from = nullptr, range_to = nullptr;
              if (need == perm::PLAYBACK) {
                const auto from = param(req, "from", 0);
                const auto to = param(req, "to", std::numeric_limits<int64_t>::max());
                if (!from || !to || *from > *to) return api::sendError(res, 400, "bad_request", "from · to 가 틀렸다");
                // 재생 시간 제한보다 이른 구간은 티켓에서 잘라 낸다. 구간 전체가 제한 이전이면 거절한다.
                t.from_us = std::max(*from, perms.playbackFloorUs(p, cam, now));
                t.to_us = *to;
                if (t.to_us < t.from_us)
                  return api::sendError(res, 403, "playback_limit", "재생 시간 제한보다 이른 구간이다");
                range_from = t.from_us;
                range_to = t.to_us;
              }
              json ep{{"url", opts.media_url_for ? opts.media_url_for(req) : opts.media_url}, {"node_id", opts.node_id}, {"from_us", range_from}, {"to_us", range_to}};
              api::sendJson(res, 200, {{"endpoints", json::array({ep})}, {"ticket", issueTicket(t, keys.current())}});
            });
}

}  // namespace nvr::server::media
