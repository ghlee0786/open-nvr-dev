// 알람 REST(PRD R12.5 「알람」 · S16): GET /alarms · POST /alarms/{id}/claim {reason?} · resolve {memo, result?, sop?} ·
// escalate {memo}.
// 권한은 그 알람 카메라의 EVENT. 처리(해결 · 오경보 · 상향)는 메모 필수. 바뀌면 SSE alarm · 감사 alarm.*.
#include <kcrypto/kcrypto.h>

#include "api/alarms.h"
#include "api/core_routes.h"
#include "api/sse_hub.h"
#include "nvrcore/encoding.h"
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

// 조치 메모 · claim 사유 상한(글자 수 — UTF-8 코드 포인트). SOP 체크 목록은 항목 100개 · 이름 200자까지.
constexpr size_t kMemoMax = 1000, kSopMax = 100, kSopLabelMax = 200;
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

// resolve 의 sop: [{label: 문자열, done: 참거짓}] 만 받는다
bool validSop(const json& s) {
  if (!s.is_array() || s.size() > kSopMax) return false;
  for (const auto& i : s)
    if (!i.is_object() || !i.contains("label") || !i["label"].is_string() || chars(i["label"].get<std::string>()) > kSopLabelMax ||
        !i.contains("done") || !i["done"].is_boolean())
      return false;
  return true;
}

// 감사 detail 의 SOP 요약 — 감사 체인이 체크 목록 크기만큼 자라지 않게 {total, done, labels_sha256} 만(전체는 알람 행 sop_json).
// labels_sha256 = 항목 이름을 순서대로 줄바꿈(\n)으로 이은 UTF-8 의 SHA-256 소문자 hex(계산하지 못하면 null).
json sopSummary(const json& sop) {
  std::string labels;
  int done = 0;
  for (size_t i = 0; i < sop.size(); ++i) {
    if (i) labels += '\n';
    labels += sop[i]["label"].get<std::string>();
    done += sop[i]["done"].get<bool>();
  }
  uint8_t h[32];
  const bool ok = kc_sha256(reinterpret_cast<const uint8_t*>(labels.data()), labels.size(), h) == KC_OK;
  return {{"total", sop.size()}, {"done", done}, {"labels_sha256", ok ? json(nvr::hexEncode(h)) : json()}};
}

}  // namespace

void registerAlarmRoutes(ApiServer& api, RouteContext& d) {
  // ?state=open · state=resolved,false_alarm · from=&to=(opened_us) · closed_from=&closed_to=(closed_us) → {items:[…]} 새것부터,
  // 그 사람이 EVENT 를 가진 카메라만
  api.route("GET", "/api/v1/alarms", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    if (!d.alarms) return sendJson(res, 200, {{"items", json::array()}});
    const int64_t from = num(req, "from"), to = num(req, "to"), cfrom = num(req, "closed_from"), cto = num(req, "closed_to");
    if (from < 0 || to < 0 || cfrom < 0 || cto < 0)
      return sendError(res, 400, "bad_request", "from · to · closed_from · closed_to 는 μs 정수다");
    json items = json::array();
    for (auto& r : d.alarms->list(splitStates(req.get_param_value("state")), from, to, cfrom, cto))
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
      const json reason_v = b.is_object() ? b.value("reason", json()) : json();
      if (!reason_v.is_null() && (!reason_v.is_string() || chars(reason_v.get<std::string>()) > kMemoMax))
        return sendError(res, 400, "bad_request", "사유는 1000자까지의 문자열이다", {{"field", "reason"}, {"max", kMemoMax}});
      const std::string reason = reason_v.is_string() ? reason_v.get<std::string>() : "";
      const json sop = b.is_object() ? b.value("sop", json()) : json();
      if (!sop.is_null() && !validSop(sop))
        return sendError(res, 400, "bad_request", "sop 는 [{label, done}] 목록이다(100개 · 이름 200자까지)", {{"field", "sop"}});
      const std::string id = (*row)["id"];
      // 읽은 state · owner 그대로일 때만 바꾼다 — 그새 다른 요청이 바꿨으면 409(동시 claim 이 닫힌 알람을 되살리지 않게)
      auto moved = [&](const std::string& to, const std::string& memo_to, int64_t closed, const json& sop_to = nullptr) {
        return d.alarms->transition(id, state, owner, to, p.username, memo_to, closed, sop_to);
      };
      std::optional<json> out;
      if (op == "claim") {
        out = moved("claimed", (*row)["memo"].is_string() ? (*row)["memo"].get<std::string>() : "", 0);
        // 다른 사람 담당을 가져오면 감사에 이전 담당을 남긴다(S16-01 가져오기)
        if (out)
          audit(d, req, p, "alarm.claim", *out, reason, owner.empty() || owner == p.username ? json::object() : json{{"from_owner", owner}});
      } else {
        if (memo.empty()) return sendError(res, 400, "memo_required", "조치 메모가 필요하다", {{"field", "memo"}});
        if (!owner.empty() && owner != p.username)
          return sendError(res, 409, "conflict", "다른 사람이 담당한 알람이다 — 먼저 가져온다", {{"owner", owner}});
        if (op == "resolve") {
          const std::string result = b.value("result", "resolved");
          if (result != "resolved" && result != "false_alarm")
            return sendError(res, 400, "bad_request", "result 는 resolved · false_alarm 이다", {{"field", "result"}});
          out = moved(result, memo, nvr::nowUs(), sop);
          json detail = {{"result", result}};
          if (!sop.is_null()) detail["sop"] = sopSummary(sop);
          if (out) audit(d, req, p, "alarm.resolve", *out, memo, std::move(detail));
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
