// 알람 REST(PRD R12.5 「알람」 · S16): GET /alarms · POST /alarms/{id}/claim · resolve {memo, result?} · escalate {memo}.
// 권한은 그 알람 카메라의 EVENT. 처리(해결 · 오경보 · 상향)는 메모 필수. 바뀌면 SSE alarm · 감사 alarm.*.
#include "api/alarms.h"
#include "api/core_routes.h"
#include "api/sse_hub.h"
#include "nvrcore/time.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

std::vector<std::string> splitStates(const std::string& s) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i <= s.size()) {
    const size_t j = std::min(s.find(',', i), s.size());
    if (j > i) out.push_back(s.substr(i, j - i));
    i = j + 1;
  }
  return out;
}

int64_t num(const Request& req, const char* key) {
  if (!req.has_param(key)) return 0;
  try {
    return std::stoll(req.get_param_value(key));
  } catch (...) {
    return -1;
  }
}

// 조치 메모 상한(글자 수 — UTF-8 코드 포인트)
constexpr size_t kMemoMax = 1000;
size_t chars(const std::string& s) {
  size_t n = 0;
  for (unsigned char c : s) n += (c & 0xC0) != 0x80;
  return n;
}

void published(const RouteContext& d, const json& row) {
  if (d.sse) d.sse->publish("alarm", row, {row["camera_id"].get<std::string>(), std::nullopt, std::nullopt});
}

void audit(const RouteContext& d, const Request& req, const auth::Principal& p, const std::string& action,
           const json& row, const std::string& memo, json detail) {
  auth::AuditEvent e;
  e.action = action;
  e.user_id = p.user_id;
  e.username = p.username;
  e.ip = req.remote_addr;
  e.target = row["id"].get<std::string>();
  e.reason = memo;
  detail["camera_id"] = row["camera_id"];
  e.detail = std::move(detail);
  d.audit->write(e);
}

}  // namespace

void registerAlarmRoutes(ApiServer& api, RouteContext& d) {
  // ?state=open · state=resolved,false_alarm · from=&to=(opened_us) → {items:[…]} 새것부터, 그 사람이 EVENT 를 가진 카메라만
  api.route("GET", "/api/v1/alarms", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    if (!d.alarms) return sendJson(res, 200, {{"items", json::array()}});
    const int64_t from = num(req, "from"), to = num(req, "to");
    if (from < 0 || to < 0) return sendError(res, 400, "bad_request", "from · to 는 μs 정수다");
    json items = json::array();
    for (auto& r : d.alarms->list(splitStates(req.get_param_value("state")), from, to))
      if (d.perms->cameraPerms(p, r["camera_id"].get<std::string>()) & nvr::perm::EVENT) items.push_back(std::move(r));
    sendJson(res, 200, {{"items", items}});
  });

  // op: claim · resolve · escalate
  auto handle = [&d](const std::string& op) {
    return [&d, op](const Request& req, Response& res, const auth::Principal& p) {
      if (!d.alarms) return sendError(res, 404, "not_found", "알람이 없다");
      const auto row = d.alarms->get(req.path_params.at("id"));
      if (!row || !(d.perms->cameraPerms(p, (*row)["camera_id"].get<std::string>()) & nvr::perm::EVENT))
        return sendError(res, 404, "not_found", "알람이 없다");
      const std::string state = (*row)["state"], owner = (*row)["owner"].is_string() ? (*row)["owner"].get<std::string>() : "";
      if (AlarmStore::closed(state)) return sendError(res, 409, "conflict", "이미 닫힌 알람이다", {{"state", state}});
      const json b = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
      const std::string memo = b.is_object() ? b.value("memo", "") : "";
      if (chars(memo) > kMemoMax)
        return sendError(res, 400, "bad_request", "조치 메모는 1000자까지다", {{"field", "memo"}, {"max", kMemoMax}});
      const std::string id = (*row)["id"];
      // 읽은 state · owner 그대로일 때만 바꾼다 — 그새 다른 요청이 바꿨으면 409(동시 claim 이 닫힌 알람을 되살리지 않게)
      auto moved = [&](const std::string& to, const std::string& memo_to, int64_t closed) {
        return d.alarms->transition(id, state, owner, to, p.username, memo_to, closed);
      };
      std::optional<json> out;
      if (op == "claim") {
        out = moved("claimed", (*row)["memo"].is_string() ? (*row)["memo"].get<std::string>() : "", 0);
        // 다른 사람 담당을 가져오면 감사에 이전 담당을 남긴다(S16-01 가져오기)
        if (out)
          audit(d, req, p, "alarm.claim", *out, "", owner.empty() || owner == p.username ? json::object() : json{{"from_owner", owner}});
      } else {
        if (memo.empty()) return sendError(res, 400, "memo_required", "조치 메모가 필요하다", {{"field", "memo"}});
        if (!owner.empty() && owner != p.username)
          return sendError(res, 409, "conflict", "다른 사람이 담당한 알람이다 — 먼저 가져온다", {{"owner", owner}});
        if (op == "resolve") {
          const std::string result = b.value("result", "resolved");
          if (result != "resolved" && result != "false_alarm")
            return sendError(res, 400, "bad_request", "result 는 resolved · false_alarm 이다", {{"field", "result"}});
          out = moved(result, memo, nvr::nowUs());
          if (out) audit(d, req, p, "alarm.resolve", *out, memo, {{"result", result}});
        } else {
          out = moved("escalated", memo, 0);
          if (out) audit(d, req, p, "alarm.escalate", *out, memo, json::object());
        }
      }
      if (!out) return sendError(res, 409, "conflict", "그새 다른 요청이 이 알람을 바꿨다 — 다시 읽는다");
      published(d, *out);
      sendJson(res, 200, *out);
    };
  };
  api.route("POST", "/api/v1/alarms/:id/claim", "", handle("claim"));
  api.route("POST", "/api/v1/alarms/:id/resolve", "", handle("resolve"));
  api.route("POST", "/api/v1/alarms/:id/escalate", "", handle("escalate"));
}

}  // namespace nvr::server::api
