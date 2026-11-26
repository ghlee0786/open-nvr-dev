#include "api/rule_engine.h"

#include <algorithm>
#include <ctime>
#include <set>

#include "db/repos.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"

namespace nvr::server::api {

using nlohmann::json;

namespace {

const char* const kTriggers[] = {"camera.motion", "camera.io", "camera.offline", "camera.online", "camera.auth_failed",
                                 "recording.integrity"};
const char* const kActions[] = {"audit", "webhook"};

// 서버 이벤트 type → 규칙 트리거 type(PullPoint eventKind 의 짧은 이름)
std::string canonical(const std::string& event_type) {
  if (event_type == "motion") return "camera.motion";
  if (event_type == "input") return "camera.io";
  return event_type;
}

int minutes(const std::string& hhmm) { return std::stoi(hhmm.substr(0, 2)) * 60 + std::stoi(hhmm.substr(3, 2)); }

bool inScope(db::Database& db, const json& cams, const std::string& camera, std::string& why) {
  if (!cams.is_object() || cams.value("all", true)) return true;
  if (camera.empty()) {
    why = "이벤트에 카메라가 없다";
    return false;
  }
  auto has = [](const json& list, const std::string& id) {
    return list.is_array() && std::find(list.begin(), list.end(), json(id)) != list.end();
  };
  if (has(cams.value("cameras", json()), camera)) return true;
  const auto cam = db::CameraRepo(db).get(camera);
  if (cam && !cam->region_id.empty()) {
    const bool children = cams.value("include_children", true);
    db::RegionRepo regions(db);
    std::string r = cam->region_id;
    for (int depth = 0; !r.empty() && depth < 64; ++depth) {
      if (has(cams.value("regions", json()), r)) return true;
      if (!children) break;
      auto reg = regions.get(r);
      r = reg ? reg->parent_id : "";
    }
  }
  if (auto groups = cams.value("groups", json()); groups.is_array())
    for (const auto& g : groups)
      if (auto grp = db::GroupRepo(db).get(g.get<std::string>()))
        if (std::find(grp->members.begin(), grp->members.end(), camera) != grp->members.end()) return true;
  why = "카메라 범위 밖";
  return false;
}

bool inSchedule(const json& s, LocalTime at, std::string& why) {
  std::set<int> days;
  for (const auto& d : s.value("days", json::array())) days.insert(d.get<int>());
  const int from = minutes(s.value("from", "00:00")), to = minutes(s.value("to", "00:00"));
  const int prev = at.weekday == 1 ? 7 : at.weekday - 1;
  bool ok;
  if (from == to) ok = days.count(at.weekday) > 0;  // 종일
  else if (from < to) ok = days.count(at.weekday) && at.minute >= from && at.minute < to;
  else ok = (days.count(at.weekday) && at.minute >= from) || (days.count(prev) && at.minute < to);  // 자정 넘김
  if (!ok) why = "스케줄 밖";
  return ok;
}

json ruleFromRow(const json& r) {
  return {{"id", r["id"]},
          {"name", r["name"]},
          {"priority", r["priority"]},
          {"triggers", json::parse(r["triggers_json"].get<std::string>(), nullptr, false)},
          {"conditions", json::parse(r["conditions_json"].get<std::string>(), nullptr, false)},
          {"actions", json::parse(r["actions_json"].get<std::string>(), nullptr, false)}};
}

}  // namespace

bool ruleTriggerSupported(const std::string& type) {
  return std::find(std::begin(kTriggers), std::end(kTriggers), type) != std::end(kTriggers);
}
bool ruleActionSupported(const std::string& type) {
  return std::find(std::begin(kActions), std::end(kActions), type) != std::end(kActions);
}
const char* ruleTriggersSupportedText() {
  return "camera.motion · camera.io · camera.offline · camera.online · camera.auth_failed · recording.integrity";
}
const char* ruleActionsSupportedText() { return "audit · webhook"; }

LocalTime systemLocalTime(int64_t us) {
  const std::time_t t = static_cast<std::time_t>(us / 1'000'000);
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  return {tm.tm_wday == 0 ? 7 : tm.tm_wday, tm.tm_hour * 60 + tm.tm_min};
}

RuleEval evaluateRule(db::Database& db, const json& rule, const nvr::dto::Event& ev, LocalTime at) {
  RuleEval out;
  auto step = [&](const char* name, bool ok, std::string why = {}) {
    out.steps.push_back({name, ok, std::move(why)});
    return ok;
  };
  const std::string type = canonical(ev.type);
  bool trig = false;
  for (const auto& t : rule.value("triggers", json::array())) trig = trig || t.value("type", "") == type;
  if (!step("trigger", trig, trig ? "" : "트리거가 아니다: " + ev.type)) return out;
  const json c = rule.value("conditions", json::object());
  std::string why;
  if (!step("cameras", inScope(db, c.value("cameras", json()), ev.camera_id, why), why)) return out;
  if (auto s = c.find("schedule"); s != c.end() && !step("schedule", inSchedule(*s, at, why), why)) return out;
  if (auto o = c.find("object"); o != c.end()) {
    const bool ok = ev.data.is_object() && ev.data.value("object", "") == o->get<std::string>();
    if (!step("object", ok, ok ? "" : "이벤트에 그 객체 정보가 없다")) return out;
  }
  if (auto m = c.find("min_duration_s"); m != c.end() && m->get<int64_t>() > 0) {
    const bool ok = ev.end_us > ev.start_us && (ev.end_us - ev.start_us) >= m->get<int64_t>() * 1'000'000;
    if (!step("min_duration_s", ok, ok ? "" : "지속 시간이 모자라거나 모른다")) return out;
  }
  if (c.contains("armed") && !step("armed", false, "무장 상태는 아직 없다(E3)")) return out;
  out.matched = true;
  return out;
}

json runRuleActions(const json& rule, const nvr::dto::Event& ev, WebhookSender* webhooks) {
  json out = json::array();
  for (const auto& a : rule.value("actions", json::array())) {
    const std::string type = a.value("type", "");
    if (type == "webhook") {
      // 보내기는 WebhookSender 작업 스레드 — 여기서는 넣기만(결과는 감사 event_rule.webhook)
      WebhookJob job;
      job.rule_id = rule.value("id", "");
      job.rule_name = rule.value("name", "");
      job.event_id = ev.id;
      job.url = a.value("url", "");
      job.retries = a.value("retries", 0);
      job.token_enc = a.value("token_enc", "");
      job.body = json{{"rule", {{"id", job.rule_id}, {"name", job.rule_name}, {"priority", rule.value("priority", 2)}}},
                      {"event",
                       {{"id", ev.id},
                        {"type", ev.type},
                        {"camera_id", ev.camera_id},
                        {"start_us", ev.start_us},
                        {"end_us", ev.end_us},
                        {"data", ev.data}}}}
                     .dump();
      if (webhooks && webhooks->push(std::move(job))) out.push_back({{"type", type}, {"ok", true}, {"queued", true}});
      else out.push_back({{"type", type}, {"ok", false}, {"reason", "not_available"}});
      continue;
    }
    // audit: 발동 감사(event_rule.fire · event_rule.test)가 그 기록이다
    if (ruleActionSupported(type)) out.push_back({{"type", type}, {"ok", true}});
    else out.push_back({{"type", type}, {"ok", false}, {"reason", "not_supported"}});
  }
  return out;
}

RuleEngine::RuleEngine(db::Database& db, auth::AuditLog* audit, std::function<bool()> active,
                       std::function<LocalTime(int64_t)> local, size_t cap)
    : db_(db), audit_(audit), active_(std::move(active)), local_(std::move(local)), cap_(cap), worker_([this] { run(); }) {}

RuleEngine::~RuleEngine() { stop(); }

void RuleEngine::stop() {
  {
    std::lock_guard lk(mu_);
    stop_ = true;
    q_.clear();
  }
  cv_.notify_all();
  idle_cv_.notify_all();
  if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id()) worker_.join();
}

void RuleEngine::push(const nvr::dto::Event& ev) {
  uint64_t log_dropped = 0;  // 넘침 로그는 잠금 밖에서 쓴다(리뷰 7a92 MINOR 2)
  {
    std::lock_guard lk(mu_);
    if (stop_) return;
    if (q_.size() >= cap_) {
      q_.pop_front();  // 가장 오래된 것을 버린다
      const uint64_t n = ++dropped_;
      if (n % 100 == 1) log_dropped = n;
    }
    q_.push_back(ev);
  }
  cv_.notify_one();
  if (log_dropped)
    nvr::log::json({{"level", "warn"}, {"event", "event_rule.queue_full"}, {"dropped", log_dropped}, {"cap", cap_}});
}

void RuleEngine::waitIdle() {
  std::unique_lock lk(mu_);
  idle_cv_.wait(lk, [this] { return stop_ || (q_.empty() && !busy_); });
}

void RuleEngine::run() {
  for (;;) {
    nvr::dto::Event ev;
    {
      std::unique_lock lk(mu_);
      cv_.wait(lk, [this] { return stop_ || !q_.empty(); });
      if (stop_) {
        idle_cv_.notify_all();
        return;
      }
      ev = std::move(q_.front());
      q_.pop_front();
      busy_ = true;
    }
    process(ev);
    {
      std::lock_guard lk(mu_);
      busy_ = false;
    }
    idle_cv_.notify_all();
  }
}

void RuleEngine::process(const nvr::dto::Event& ev) {
  if (!active_ || !active_()) return;  // Standby · 관리 연결 없는 노드는 평가하지 않는다(PRD 표 1002)
  try {
    const int64_t at = ev.start_us ? ev.start_us : nvr::nowUs();
    const LocalTime lt = local_(at);
    for (const auto& row : db_.query("SELECT * FROM event_rules WHERE enabled=1 ORDER BY priority DESC, id")) {
      const json rule = ruleFromRow(row);
      if (!evaluateRule(db_, rule, ev, lt).matched) continue;
      const int64_t suppress_us = rule["conditions"].value("suppress_s", int64_t{0}) * 1'000'000;
      auto& last = last_fire_us_[rule["id"].get<std::string>() + "|" + ev.camera_id];
      if (last && suppress_us > 0 && at - last < suppress_us && at >= last) continue;
      last = std::max(last, at);
      const json results = runRuleActions(rule, ev, webhooks_.load());
      if (!audit_) continue;
      auth::AuditEvent e;
      e.action = "event_rule.fire";
      e.target = rule["id"].get<std::string>();
      e.detail = {{"rule", rule["name"]}, {"event_id", ev.id}, {"event_type", ev.type}, {"camera", ev.camera_id},
                  {"actions", results}};
      audit_->write(e);
    }
  } catch (const std::exception& ex) {
    nvr::log::json({{"level", "warn"}, {"event", "event_rule.eval_failed"}, {"event_id", ev.id}, {"error", ex.what()}});
  }
}

}  // namespace nvr::server::api
