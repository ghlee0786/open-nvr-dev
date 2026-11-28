#include "media/endpoint_routes.h"

#include <algorithm>
#include <charconv>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <tuple>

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

// 재생 구간 [from, to] 를 위치 표로 나눈다(R7.5). 경계마다 그 구간을 덮는 노드 중 ① 닿는 노드 ② closed ③ 그 시각 Active
// ④ node_id 순으로 하나를 고르고 나머지 닿는 노드는 alternates. 닿는 노드가 없는 구간 · 녹화가 없는 틈은 앞 endpoint 가 덮어
// 요청 구간을 빈틈 없이 잇는다(클라이언트가 이어 붙인다). 티켓은 노드마다 한 번 — 다른 노드는 그 노드가 자기 키로 낸다.
json splitPlayback(const EndpointOptions& opts, const std::string& self_url, const MediaTicket& t,
                   const std::string& self_ticket) {
  std::vector<PlaybackLocation> locs;
  for (auto l : opts.locations(t.camera, t.from_us, t.to_us)) {
    l.from_us = std::max(l.from_us, t.from_us);
    l.to_us = l.to_us < 0 ? t.to_us : std::min(l.to_us, t.to_us);
    if (l.to_us > l.from_us) locs.push_back(std::move(l));
  }
  std::map<std::string, std::optional<std::string>> tickets{{opts.node_id, self_ticket}};
  const auto ticketOf = [&](const std::string& node) -> const std::optional<std::string>& {
    auto it = tickets.find(node);
    if (it != tickets.end()) return it->second;
    const json body{{"u", t.user}, {"sid", t.session}, {"cam", t.camera}, {"ops", t.ops}, {"from", t.from_us}, {"to", t.to_us}};
    return tickets[node] = opts.peer_ticket ? opts.peer_ticket(node, body) : std::nullopt;
  };
  const auto urlOf = [&](const std::string& node) {
    return node == opts.node_id ? self_url : (opts.node_media_url ? opts.node_media_url(node) : std::string());
  };
  std::set<int64_t> cuts;
  for (const auto& l : locs) cuts.insert({l.from_us, l.to_us});
  json out = json::array();
  for (auto x = cuts.begin(); x != cuts.end() && std::next(x) != cuts.end(); ++x) {
    const int64_t b = *x, e = *std::next(x);
    std::map<std::string, std::pair<bool, bool>> cover;  // node → (closed, active)
    for (const auto& l : locs)
      if (l.from_us <= b && l.to_us >= e) {
        auto& c = cover[l.node];
        c.first |= l.closed;
        c.second |= l.active;
      }
    std::vector<std::tuple<bool, bool, bool, std::string>> order;  // false 가 앞 — (닿지 않음, 열림, Active 아님, node)
    for (const auto& [node, c] : cover) order.emplace_back(!ticketOf(node).has_value(), !c.first, !c.second, node);
    std::sort(order.begin(), order.end());
    if (order.empty() || std::get<0>(order[0])) continue;
    const std::string& pick = std::get<3>(order[0]);
    json alts = json::array();
    for (size_t i = 1; i < order.size() && !std::get<0>(order[i]); ++i) {
      const auto& n = std::get<3>(order[i]);
      alts.push_back({{"url", urlOf(n)}, {"node_id", n}, {"ticket", *ticketOf(n)}});
    }
    if (!out.empty() && out.back()["node_id"] == pick) {
      out.back()["to_us"] = e;
      for (const auto& a : alts)
        if (std::find(out.back()["alternates"].begin(), out.back()["alternates"].end(), a) == out.back()["alternates"].end())
          out.back()["alternates"].push_back(a);
      continue;
    }
    out.push_back({{"url", urlOf(pick)}, {"node_id", pick}, {"from_us", b}, {"to_us", e}, {"ticket", *ticketOf(pick)},
                   {"alternates", alts}});
  }
  if (out.empty()) return out;
  out.front()["from_us"] = t.from_us;
  for (size_t i = 0; i + 1 < out.size(); ++i) out[i]["to_us"] = out[i + 1]["from_us"];
  out.back()["to_us"] = t.to_us;
  return out;
}

}  // namespace

std::optional<std::string> issuePeerTicket(const json& body, ITicketKeys& keys, int64_t rv) {
  if (!body.is_object()) return std::nullopt;
  MediaTicket t;
  try {
    t.user = body.at("u").get<std::string>();
    t.session = body.at("sid").get<std::string>();
    t.camera = body.at("cam").get<std::string>();
    t.ops = body.at("ops").get<uint32_t>();
    t.from_us = body.at("from").get<int64_t>();
    t.to_us = body.at("to").get<int64_t>();
  } catch (const nlohmann::json::exception&) {
    return std::nullopt;
  }
  if (t.user.empty() || t.session.empty() || t.camera.empty() || t.from_us > t.to_us) return std::nullopt;
  t.exp_us = nvr::nowUs() + kTicketLifetimeUs;
  t.rv = rv;
  return issueTicket(t, keys.current());
}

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
              const std::string url = opts.media_url_for ? opts.media_url_for(req) : opts.media_url;
              const std::string ticket = issueTicket(t, keys.current());
              json eps = need == perm::PLAYBACK && opts.locations ? splitPlayback(opts, url, t, ticket) : json::array();
              if (eps.empty())
                eps.push_back({{"url", url}, {"node_id", opts.node_id}, {"from_us", range_from}, {"to_us", range_to},
                               {"ticket", ticket}, {"alternates", json::array()}});
              api::sendJson(res, 200, {{"endpoints", eps}, {"ticket", eps[0]["ticket"]}});
            });
}

}  // namespace nvr::server::media
