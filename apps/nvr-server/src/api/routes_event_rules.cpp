// 이벤트 규칙 저장(PRD R12.2 · R15 · 설계 S19) — GET/POST/PUT/DELETE /api/v1/event-rules[/{id}], 권한 event.rule.manage.
// 모양은 클라이언트 ruleToJson(screens/rules/rules_logic.cpp)과 같다: {name, enabled, priority, triggers[], conditions{},
// actions[], sop?}. 검사한 키만 새 객체로 옮겨 저장하고 돌려준다(모르는 키는 버림 · 본문 64 KiB · 규칙 1,000개).
// 실행(평가 · 동작)은 api/rule_engine · api/webhook 이다. webhook 토큰(token)은 받아서 CK 로 봉인해 token_enc 로만 저장하고
// 응답에는 token_set 만 싣는다(S19 E2). webhook 허용 목록 GET/PUT /system/webhook-allow(system.config)도 여기 둔다.
#include <algorithm>
#include <optional>
#include <regex>
#include <set>
#include <string>

#include "api/core_routes.h"
#include "api/rule_engine.h"
#include "api/webhook.h"
#include "db/repos.h"
#include "nvrcore/encoding.h"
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
    if (!ruleTriggerSupported(k->first))  // 실행 못 하는 규칙은 저장하지 않는다(총괄 결정 — E1 지원 목록)
      return std::string("아직 실행하지 않는 트리거: ") + k->first + " (지원: " + ruleTriggersSupportedText() + ")";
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
    if (!ruleActionSupported(type))
      return "아직 실행하지 않는 동작: " + type + " (지원: " + ruleActionsSupportedText() + ")";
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
           url.find_first_of(" \r\n\t") == std::string::npos && intIn(x, "retries", 0, 10) && strMax(x, "name", 64) &&
           strMax(x, "token", 512);
      // 토큰은 Authorization 머리에 실린다 — 제어 문자(머리 끼워 넣기)는 받지 않는다
      if (ok && x.contains("token"))
        for (unsigned char ch : x["token"].get<std::string>()) ok = ok && ch >= 0x20 && ch != 0x7f;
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
  if (auto it = in.find("sop"); it != in.end()) {
    if (!it->is_array() || it->size() > 50) return "sop 는 50개까지의 배열이다";
    for (const auto& s : *it) {
      const json label = s.is_object() ? s.value("label", json()) : s;
      if (!label.is_string() || label.get<std::string>().empty() || label.get<std::string>().size() > 256)
        return "sop[] 는 글자 또는 {label}(256바이트까지)이다";
    }
  }
  return std::nullopt;
}

// 검사한 키만 새 객체로 옮긴다(리뷰 b08f F2) — 모르는 키는 저장 · 복제 · 응답 어디에도 남지 않는다.
json pick(const json& from, std::initializer_list<const char*> keys) {
  json out = json::object();
  for (const char* k : keys)
    if (auto it = from.find(k); it != from.end()) out[k] = *it;
  return out;
}

json cleanRule(const json& in) {
  json triggers = json::array(), actions = json::array();
  for (const auto& t : in["triggers"]) triggers.push_back(pick(t, {"type", "source", "topic", "direction", "input"}));
  const json c = in.value("conditions", json::object());
  json cond = pick(c, {"object", "min_duration_s", "suppress_s", "armed"});
  if (auto it = c.find("cameras"); it != c.end())
    cond["cameras"] = pick(*it, {"all", "regions", "groups", "cameras", "include_children"});
  if (auto it = c.find("schedule"); it != c.end()) cond["schedule"] = pick(*it, {"days", "from", "to", "holidays"});
  for (const auto& a : in["actions"]) {
    const std::string type = a["type"].get<std::string>();
    json o = type == "record"    ? pick(a, {"pre_s", "post_s", "clip"})
             : type == "preset"  ? pick(a, {"camera", "preset", "home_s", "preset_name"})
             : type == "relay"   ? pick(a, {"camera", "output", "seconds", "output_name"})
             : type == "webhook" ? pick(a, {"url", "retries", "name"})
             : type == "notify"  ? pick(a, {"channel", "to", "delay_min", "address"})
                                 : json::object();
    o["type"] = type;
    actions.push_back(std::move(o));
  }
  json out = pick(in, {"name", "enabled", "priority"});
  out["triggers"] = std::move(triggers);
  out["conditions"] = std::move(cond);
  out["actions"] = std::move(actions);
  if (auto it = in.find("sop"); it != in.end()) {
    json sop = json::array();
    for (const auto& s : *it) sop.push_back(s.is_object() ? json{{"label", s["label"]}} : s);
    out["sop"] = std::move(sop);
  }
  return out;
}

// webhook 토큰을 CK 로 봉인해 out(cleanRule 결과)의 webhook 동작에 token_enc 로 넣는다(S19 E2). in 은 검사한 원래 본문,
// old 는 저장돼 있던 actions(없으면 null). token 이 없으면 같은 자리 · 같은 url 의 옛 token_enc 를 이어 쓰고(토큰을 다시
// 보내지 않고 규칙을 고칠 수 있게), 빈 token 은 토큰을 지운다.
Err sealTokens(const RouteContext& d, const std::string& rule_id, const json& in, json& out, const json& old) {
  for (size_t i = 0; i < out["actions"].size(); ++i) {
    json& a = out["actions"][i];
    if (a["type"] != "webhook") continue;
    const json& src = in["actions"][i];
    if (auto t = src.find("token"); t != src.end()) {
      const std::string tok = t->get<std::string>();
      if (tok.empty()) continue;
      if (!d.secrets) return "webhook 토큰을 봉인할 수 없다(비밀 상자가 없다)";
      const auto enc = d.secrets->seal(webhookTokenAad(rule_id),
                                       std::span(reinterpret_cast<const uint8_t*>(tok.data()), tok.size()));
      a["token_enc"] = nvr::base64Encode(enc);
    } else if (old.is_array() && i < old.size() && old[i].is_object() && old[i].value("type", "") == "webhook" &&
               old[i].value("url", "") == a.value("url", "") && old[i].contains("token_enc")) {
      a["token_enc"] = old[i]["token_enc"];
    }
  }
  return std::nullopt;
}

// 응답 모양: 봉인한 토큰은 내보내지 않고 있다는 것만(token_set)
json publicActions(json actions) {
  for (auto& a : actions)
    if (a.is_object() && a.contains("token_enc")) {
      a.erase("token_enc");
      a["token_set"] = true;
    }
  return actions;
}

constexpr size_t kMaxRuleBytes = 64 * 1024;  // 규칙 본문 상한
constexpr int64_t kMaxRules = 1000;          // 규칙 수 상한

json rowOut(const json& r) {
  json out = {{"id", r["id"]},
              {"name", r["name"]},
              {"enabled", r["enabled"].get<int64_t>() != 0},
              {"priority", r["priority"]},
              {"triggers", json::parse(r["triggers_json"].get<std::string>(), nullptr, false)},
              {"conditions", json::parse(r["conditions_json"].get<std::string>(), nullptr, false)},
              {"actions", publicActions(json::parse(r["actions_json"].get<std::string>(), nullptr, false))},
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
    if (req.body.size() > kMaxRuleBytes) return sendError(res, 400, "bad_request", "규칙 본문은 64 KiB 까지다");
    const json in = body(req);
    if (auto e = check(d, in)) return sendError(res, 400, "bad_request", *e);
    if (d.db->query("SELECT COUNT(*) AS n FROM event_rules")[0]["n"].get<int64_t>() >= kMaxRules)
      return sendError(res, 409, "conflict", "규칙은 1,000개까지다");
    const std::string id = newId();
    json rule = cleanRule(in);
    if (auto e = sealTokens(d, id, in, rule, nullptr)) return sendError(res, 400, "bad_request", *e);
    const json row = rowIn(id, rule, nvr::nowUs());
    d.db->upsert("event_rules", row);
    audit(d, req, p, "event_rule.create", id, row["name"].get<std::string>());
    sendJson(res, 201, rowOut(row));
  });

  // 시험 실행(S19-05) — {rule, event{type, camera_id, start_us?, end_us?, data?}, real?}. 저장과 같은 검사 뒤 판정 단계를
  // 돌려주고, 맞고 real 이면 동작을 실제로 하고 감사 event_rule.test. 억제(suppress_s)는 보지 않는다.
  api.route("POST", "/api/v1/event-rules/test", kPerm, [&d](const Request& req, Response& res, const auth::Principal& p) {
    if (req.body.size() > kMaxRuleBytes) return sendError(res, 400, "bad_request", "규칙 본문은 64 KiB 까지다");
    const json in = body(req);
    if (!in.is_object()) return sendError(res, 400, "bad_request", "본문은 객체다");
    const json raw = in.value("rule", json());
    if (auto e = check(d, raw)) return sendError(res, 400, "bad_request", *e);
    json rule = cleanRule(raw);
    // 저장된 규칙의 시험이면 그 id 로 봉인 · 옛 토큰을 이어 쓴다(토큰을 다시 보내지 않아도 실제로 보낼 수 있게)
    const std::string rule_id = raw.value("id", "");
    json old_actions;
    if (!rule_id.empty())
      if (auto rows = d.db->query("SELECT actions_json FROM event_rules WHERE id=?", {rule_id}); !rows.empty())
        old_actions = json::parse(rows[0]["actions_json"].get<std::string>(), nullptr, false);
    if (auto e = sealTokens(d, rule_id, raw, rule, old_actions)) return sendError(res, 400, "bad_request", *e);
    rule["id"] = rule_id;
    const json evj = in.value("event", json::object());
    if (!evj.is_object()) return sendError(res, 400, "bad_request", "event 는 객체다");
    nvr::dto::Event ev;
    ev.type = evj.value("type", "");
    ev.camera_id = evj.value("camera_id", "");
    ev.start_us = evj.value("start_us", nvr::nowUs());
    ev.end_us = evj.value("end_us", int64_t{0});
    ev.data = evj.value("data", json::object());
    const RuleEval r = evaluateRule(*d.db, rule, ev, systemLocalTime(ev.start_us));
    json steps = json::array(), actions = json::array();
    for (const auto& s : r.steps) steps.push_back({{"condition", s.condition}, {"ok", s.ok}, {"why", s.why}});
    if (!r.matched) {
      for (const auto& a : rule["actions"]) actions.push_back({{"type", a["type"]}, {"ok", false}, {"reason", "not_matched"}});
    } else if (in.value("real", false)) {
      ev.id = "test-" + newId();
      actions = runRuleActions(rule, ev, d.webhooks);
      auth::AuditEvent e;
      e.action = "event_rule.test";
      e.user_id = p.user_id;
      e.username = p.username;
      e.ip = req.remote_addr;
      e.target = in["rule"].value("id", "");
      e.detail = {{"rule", rule["name"]}, {"actions", actions}};
      d.audit->write(e);
    } else {
      for (const auto& a : rule["actions"]) actions.push_back({{"type", a["type"]}, {"ok", true}, {"reason", "mock"}});
    }
    sendJson(res, 200, {{"matched", r.matched}, {"steps", steps}, {"actions", actions}});
  });

  api.route("PUT", "/api/v1/event-rules/:id", kPerm, [&d](const Request& req, Response& res, const auth::Principal& p) {
    const std::string id = req.path_params.at("id");
    const auto old = d.db->query("SELECT actions_json FROM event_rules WHERE id=?", {id});
    if (old.empty()) return sendError(res, 404, "not_found", "규칙이 없다");
    if (req.body.size() > kMaxRuleBytes) return sendError(res, 400, "bad_request", "규칙 본문은 64 KiB 까지다");
    const json in = body(req);
    if (auto e = check(d, in)) return sendError(res, 400, "bad_request", *e);
    json rule = cleanRule(in);
    if (auto e = sealTokens(d, id, in, rule, json::parse(old[0]["actions_json"].get<std::string>(), nullptr, false)))
      return sendError(res, 400, "bad_request", *e);
    const json row = rowIn(id, rule, nvr::nowUs());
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

  // webhook 대상 허용 목록(S19 E2) — {hosts:[호스트 이름 · IP]}, 준 본문으로 통째로 바꾼다. 감사 webhook_allow.change.
  api.route("GET", "/api/v1/system/webhook-allow", "system.config", [&d](const Request&, Response& res, const auth::Principal&) {
    sendJson(res, 200, {{"hosts", loadWebhookAllow(*d.db)}});
  });
  api.route("PUT", "/api/v1/system/webhook-allow", "system.config",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              std::vector<std::string> after;
              try {
                after = parseWebhookAllow(body(req));
              } catch (const std::exception& e) {
                return sendError(res, 400, "bad_request", e.what());
              }
              const auto before = loadWebhookAllow(*d.db);
              saveWebhookAllow(*d.db, after);
              auth::AuditEvent e;
              e.action = "webhook_allow.change";
              e.user_id = p.user_id;
              e.username = p.username;
              e.ip = req.remote_addr;
              e.target = "webhook_allow";
              e.detail = {{"before", before}, {"after", after}};
              d.audit->write(e);
              sendJson(res, 200, {{"hosts", after}});
            });
}

}  // namespace nvr::server::api
