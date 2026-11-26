// 이벤트 규칙 저장(PRD R12.2 · R15 · 설계 S19) — GET/POST/PUT/DELETE /api/v1/event-rules[/{id}], 권한 event.rule.manage.
// 모양은 클라이언트 ruleToJson(screens/rules/rules_logic.cpp)과 같다: {name, enabled, priority, triggers[], conditions{},
// actions[], sop?}. 검사를 통과한 본문을 받은 그대로 저장하고 돌려준다. 실행(평가 · 동작)은 이 파일 밖(다음 장)이다.
#include <algorithm>
#include <optional>
#include <regex>
#include <set>
#include <string>

#include "api/core_routes.h"
#include "db/repos.h"
#include "nvrcore/time.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

// 트리거 type → 카메라 트리거(ONVIF 토픽)인가. 클라이언트 triggerCatalog 와 같은 목록.
const std::pair<const char*, bool> kTriggers[] = {
    {"camera.motion", true},       {"camera.intrusion", true},      {"camera.line", true},
    {"camera.tamper", true},       {"camera.io", true},             {"camera.offline", false},
    {"camera.online", false},      {"camera.auth_failed", false},   {"recording.integrity", false},
    {"storage.volume_failed", false}, {"auth.login_failed", false}, {"webhook.received", false},
    {"user.button", false}};
const char* const kActions[] = {"alarm", "record", "preset", "relay", "layout", "webhook", "notify", "audit"};

using Err = std::optional<std::string>;

bool intIn(const json& o, const char* k, int64_t lo, int64_t hi) {
  auto it = o.find(k);
  return it == o.end() || (it->is_number_integer() && it->get<int64_t>() >= lo && it->get<int64_t>() <= hi);
}
bool strMax(const json& o, const char* k, size_t max, bool required = false) {
  auto it = o.find(k);
  if (it == o.end()) return !required;
  return it->is_string() && it->get<std::string>().size() <= max && (!required || !it->get<std::string>().empty());
}
bool boolOpt(const json& o, const char* k) {
  auto it = o.find(k);
  return it == o.end() || it->is_boolean();
}
bool oneOf(const json& o, const char* k, std::initializer_list<const char*> values) {
  auto it = o.find(k);
  if (it == o.end()) return true;
  return it->is_string() && std::any_of(values.begin(), values.end(), [&](const char* v) { return *it == v; });
}
bool hhmm(const json& o, const char* k) {
  static const std::regex re(R"(([01]\d|2[0-3]):[0-5]\d)");
  auto it = o.find(k);
  return it != o.end() && it->is_string() && std::regex_match(it->get<std::string>(), re);
}

Err checkTriggers(const json& t) {
  if (!t.is_array() || t.empty() || t.size() > 16) return "triggers 는 1~16개의 배열이다";
  for (const auto& x : t) {
    if (!x.is_object()) return "triggers[] 는 객체다";
    const auto k = std::find_if(std::begin(kTriggers), std::end(kTriggers), [&](auto& e) { return x.value("type", "") == e.first; });
    if (k == std::end(kTriggers)) return "모르는 트리거: " + x.value("type", "");
    if (!oneOf(x, "source", {k->second ? "camera" : "server"})) return "트리거 source 가 type 과 맞지 않다";
    if (!strMax(x, "topic", 256) || !strMax(x, "input", 16) || !oneOf(x, "direction", {"a_to_b", "b_to_a", "both"}))
      return "트리거 topic · input · direction 이 틀렸다";
  }
  return std::nullopt;
}

Err checkConditions(const RouteContext& d, const json& c) {
  if (!c.is_object()) return "conditions 는 객체다";
  if (auto it = c.find("cameras"); it != c.end()) {
    if (!it->is_object() || !boolOpt(*it, "all") || !boolOpt(*it, "include_children")) return "conditions.cameras 가 틀렸다";
    if (!it->value("all", true)) {
      size_t n = 0;
      for (const char* key : {"regions", "groups", "cameras"}) {
        auto l = it->find(key);
        if (l == it->end()) continue;
        if (!l->is_array() || l->size() > 1000) return std::string("conditions.cameras.") + key + " 는 배열이다";
        for (const auto& id : *l) {
          const std::string s = id.is_string() ? id.get<std::string>() : "";
          const bool found = key[0] == 'r'   ? db::RegionRepo(*d.db).get(s).has_value()
                             : key[0] == 'g' ? db::GroupRepo(*d.db).get(s).has_value()
                                             : db::CameraRepo(*d.db).get(s).has_value();
          if (!found) return std::string("conditions.cameras.") + key + " 에 없는 id 가 있다";
          ++n;
        }
      }
      if (n == 0) return "카메라 범위가 비었다(all:false 면 지역 · 그룹 · 카메라 중 하나 이상)";
    }
  }
  if (auto it = c.find("schedule"); it != c.end()) {
    if (!it->is_object() || !hhmm(*it, "from") || !hhmm(*it, "to") || !boolOpt(*it, "holidays")) return "schedule 이 틀렸다";
    auto days = it->find("days");
    if (days == it->end() || !days->is_array() || days->empty()) return "schedule.days 는 1~7 의 배열이다";
    std::set<int64_t> seen;
    for (const auto& x : *days)
      if (!x.is_number_integer() || x.get<int64_t>() < 1 || x.get<int64_t>() > 7 || !seen.insert(x.get<int64_t>()).second)
        return "schedule.days 는 1(월)~7(일)을 한 번씩이다";
  }
  if (!oneOf(c, "object", {"person", "vehicle"}) || !intIn(c, "min_duration_s", 0, 3600) || !intIn(c, "suppress_s", 0, 86400) ||
      !strMax(c, "armed", 64))
    return "object · min_duration_s · suppress_s · armed 가 틀렸다";
  return std::nullopt;
}

Err checkActions(const RouteContext& d, const json& a) {
  if (!a.is_array() || a.empty() || a.size() > 16) return "actions 는 1~16개의 배열이다";
  auto camera = [&](const json& x) {
    return x.contains("camera") && x["camera"].is_string() && db::CameraRepo(*d.db).get(x["camera"].get<std::string>());
  };
  for (const auto& x : a) {
    const std::string type = x.is_object() ? x.value("type", "") : "";
    if (std::find(std::begin(kActions), std::end(kActions), type) == std::end(kActions)) return "모르는 동작: " + type;
    bool ok = true;
    if (type == "record") ok = intIn(x, "pre_s", 0, 60) && intIn(x, "post_s", 0, 600) && boolOpt(x, "clip");
    if (type == "preset")
      ok = camera(x) && strMax(x, "preset", 32, true) && intIn(x, "home_s", 0, 3600) && strMax(x, "preset_name", 64);
    if (type == "relay")
      ok = camera(x) && strMax(x, "output", 32, true) && intIn(x, "seconds", 1, 3600) && strMax(x, "output_name", 64);
    if (type == "webhook") {
      const std::string url = x.value("url", "");
      // https 만(대상 허용 목록 · 루프백 · 링크로컬 · 메타데이터 거부 · 리다이렉트 안 따름은 실행 장에서 — PRD R12.2)
      ok = url.size() <= 2048 && url.size() > 8 && url.rfind("https://", 0) == 0 &&
           url.find_first_of(" \r\n\t") == std::string::npos && intIn(x, "retries", 0, 10) && strMax(x, "name", 64);
    }
    if (type == "notify")
      ok = oneOf(x, "channel", {"mail", "sms", "mail_sms"}) && x.contains("channel") && strMax(x, "to", 64) &&
           intIn(x, "delay_min", 0, 1440) && strMax(x, "address", 256);
    if (!ok) return "동작 " + type + " 의 값이 틀렸다";
  }
  return std::nullopt;
}

// 본문 검사. 통과하면 저장할 열을, 아니면 오류 글을 준다.
Err check(const RouteContext& d, const json& in) {
  if (!in.is_object()) return "본문은 객체다";
  const std::string name = in.value("name", "");
  if (!in.contains("name") || !in["name"].is_string() || name.empty() || name.size() > 128) return "name 이 필요하다(128바이트까지)";
  if (!boolOpt(in, "enabled") || !intIn(in, "priority", 1, 3)) return "enabled · priority(1~3) 가 틀렸다";
  if (auto e = checkTriggers(in.value("triggers", json()))) return e;
  if (auto e = checkConditions(d, in.value("conditions", json::object()))) return e;
  if (auto e = checkActions(d, in.value("actions", json()))) return e;
  if (auto it = in.find("sop"); it != in.end() && (!it->is_array() || it->size() > 50 || it->dump().size() > 16384))
    return "sop 는 50개 · 16 KiB 까지의 배열이다";
  return std::nullopt;
}

json rowOut(const json& r) {
  json out = {{"id", r["id"]},
              {"name", r["name"]},
              {"enabled", r["enabled"].get<int64_t>() != 0},
              {"priority", r["priority"]},
              {"triggers", json::parse(r["triggers_json"].get<std::string>(), nullptr, false)},
              {"conditions", json::parse(r["conditions_json"].get<std::string>(), nullptr, false)},
              {"actions", json::parse(r["actions_json"].get<std::string>(), nullptr, false)},
              {"updated_us", r["updated_us"]}};
  if (r["sop_json"].is_string()) out["sop"] = json::parse(r["sop_json"].get<std::string>(), nullptr, false);
  return out;
}

json rowIn(const std::string& id, const json& in, int64_t now) {
  return {{"id", id},
          {"name", in["name"]},
          {"enabled", in.value("enabled", true) ? 1 : 0},
          {"priority", in.value("priority", 2)},
          {"triggers_json", in["triggers"].dump()},
          {"conditions_json", in.value("conditions", json::object()).dump()},
          {"actions_json", in["actions"].dump()},
          {"sop_json", in.contains("sop") ? json(in["sop"].dump()) : json(nullptr)},
          {"updated_us", now}};
}

void audit(const RouteContext& d, const Request& req, const auth::Principal& p, const std::string& action,
           const std::string& id, const std::string& name) {
  auth::AuditEvent e;
  e.action = action;
  e.user_id = p.user_id;
  e.username = p.username;
  e.ip = req.remote_addr;
  e.target = id;
  e.detail = {{"name", name}};
  d.audit->write(e);
}

}  // namespace

void registerEventRuleRoutes(ApiServer& api, RouteContext& d) {
  constexpr const char* kPerm = "event.rule.manage";
  api.route("GET", "/api/v1/event-rules", kPerm, [&d](const Request&, Response& res, const auth::Principal&) {
    json out = json::array();
    for (const auto& r : d.db->query("SELECT * FROM event_rules ORDER BY priority DESC, name, id")) out.push_back(rowOut(r));
    sendJson(res, 200, out);
  });

  api.route("GET", "/api/v1/event-rules/:id", kPerm, [&d](const Request& req, Response& res, const auth::Principal&) {
    auto rows = d.db->query("SELECT * FROM event_rules WHERE id=?", {req.path_params.at("id")});
    if (rows.empty()) return sendError(res, 404, "not_found", "규칙이 없다");
    sendJson(res, 200, rowOut(rows[0]));
  });

  api.route("POST", "/api/v1/event-rules", kPerm, [&d](const Request& req, Response& res, const auth::Principal& p) {
    const json in = body(req);
    if (auto e = check(d, in)) return sendError(res, 400, "bad_request", *e);
    const std::string id = newId();
    const json row = rowIn(id, in, nvr::nowUs());
    d.db->upsert("event_rules", row);
    audit(d, req, p, "event_rule.create", id, row["name"].get<std::string>());
    sendJson(res, 201, rowOut(row));
  });

  api.route("PUT", "/api/v1/event-rules/:id", kPerm, [&d](const Request& req, Response& res, const auth::Principal& p) {
    const std::string id = req.path_params.at("id");
    if (d.db->query("SELECT 1 AS x FROM event_rules WHERE id=?", {id}).empty())
      return sendError(res, 404, "not_found", "규칙이 없다");
    const json in = body(req);
    if (auto e = check(d, in)) return sendError(res, 400, "bad_request", *e);
    const json row = rowIn(id, in, nvr::nowUs());
    d.db->upsert("event_rules", row);
    audit(d, req, p, "event_rule.update", id, row["name"].get<std::string>());
    sendJson(res, 200, rowOut(row));
  });

  api.route("DELETE", "/api/v1/event-rules/:id", kPerm, [&d](const Request& req, Response& res, const auth::Principal& p) {
    const std::string id = req.path_params.at("id");
    auto rows = d.db->query("SELECT name FROM event_rules WHERE id=?", {id});
    if (rows.empty()) return sendError(res, 404, "not_found", "규칙이 없다");
    d.db->remove("event_rules", {{"id", id}});
    audit(d, req, p, "event_rule.delete", id, rows[0]["name"].get<std::string>());
    ok(res);
  });
}

}  // namespace nvr::server::api
