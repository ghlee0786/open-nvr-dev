#include "api/alarms.h"

#include "nvrcore/log.h"
#include "nvrcore/uuid.h"

namespace nvr::server::api {

using nlohmann::json;

namespace {

// DB 행 → 응답 행(클라이언트 S16 이 읽는 이름: camera · camera_id 둘 다)
json rowOut(json r) {
  for (const char* k : {"rule_id", "owner", "memo", "closed_us"})
    if (!r.contains(k)) r[k] = nullptr;
  r["camera"] = r["camera_id"];
  r["sop"] = r.contains("sop_json") && r["sop_json"].is_string() ? json::parse(r["sop_json"].get<std::string>(), nullptr, false)
                                                                  : json();
  r.erase("sop_json");
  return r;
}

}  // namespace

std::optional<json> AlarmStore::onEvent(const nvr::dto::Event& ev) {
  if (ev.severity < kMinSeverity || ev.camera_id.empty()) return std::nullopt;
  std::optional<std::string> id;
  db_.transaction([&](db::Database& db) {
    const auto open = db.query(
        "SELECT id FROM alarms WHERE camera_id=? AND type=? AND state NOT IN ('resolved','false_alarm') AND opened_us>=? "
        "AND opened_us<=? ORDER BY opened_us DESC LIMIT 1",
        {ev.camera_id, ev.type, ev.start_us - kGroupWindowUs, ev.start_us});
    if (!open.empty()) {
      id = open[0]["id"].get<std::string>();
      db.exec("UPDATE alarms SET count=count+1, severity=MAX(severity,?), last_us=MAX(last_us,?) WHERE id=?",
              {ev.severity, ev.start_us, *id});
      return;
    }
    id = nvr::Uuid::generate().str();
    db.exec("INSERT INTO alarms(id, event_id, camera_id, type, severity, state, count, opened_us, last_us) "
            "VALUES(?,?,?,?,?,'open',1,?,?)",
            {*id, ev.id, ev.camera_id, ev.type, ev.severity, ev.start_us, ev.start_us});
  });
  return get(*id);
}

std::optional<json> AlarmStore::get(const std::string& id) {
  const auto rows = db_.query("SELECT * FROM alarms WHERE id=?", {id});
  if (rows.empty()) return std::nullopt;
  return rowOut(rows[0]);
}

void AlarmStore::annotate(json& event) const {
  const std::string id = event.value("id", ""), cam = event.value("camera_id", ""), type = event.value("type", "");
  const int64_t at = event.value("start_us", int64_t{0});
  const bool can_group = event.value("severity", 0) >= kMinSeverity && !cam.empty();
  const auto rows = db_.query(
      "SELECT id, state, owner FROM alarms WHERE event_id=? OR (? AND camera_id=? AND type=? AND opened_us<=? AND last_us>=?) "
      "ORDER BY (event_id=?) DESC, opened_us DESC LIMIT 1",
      {id, can_group ? 1 : 0, cam, type, at, at, id});
  if (rows.empty()) return;
  json& data = event["data"];
  if (!data.is_object()) data = json::object();
  data["alarm_id"] = rows[0]["id"];
  data["alarm_state"] = rows[0]["state"];
  data["alarm_owner"] = rows[0].contains("owner") && rows[0]["owner"].is_string() ? rows[0]["owner"] : json("");
}

std::vector<json> AlarmStore::list(const std::vector<std::string>& states, int64_t from_us, int64_t to_us,
                                   int64_t closed_from_us, int64_t closed_to_us, int limit) {
  std::string sql = "SELECT * FROM alarms WHERE 1=1";
  std::vector<json> args;
  if (!states.empty()) {
    sql += " AND state IN (";
    for (size_t i = 0; i < states.size(); ++i) {
      sql += i ? ",?" : "?";
      args.push_back(states[i]);
    }
    sql += ")";
  }
  if (from_us > 0) {
    sql += " AND opened_us>=?";
    args.push_back(from_us);
  }
  if (to_us > 0) {
    sql += " AND opened_us<?";
    args.push_back(to_us);
  }
  if (closed_from_us > 0) {
    sql += " AND closed_us>=?";
    args.push_back(closed_from_us);
  }
  if (closed_to_us > 0) {
    sql += " AND closed_us<?";
    args.push_back(closed_to_us);
  }
  sql += " ORDER BY opened_us DESC LIMIT ?";
  args.push_back(limit);
  std::vector<json> out;
  for (auto& r : db_.query(sql, args)) out.push_back(rowOut(std::move(r)));
  return out;
}

json AlarmStore::update(const std::string& id, const std::string& state, const std::string& owner, const std::string& memo,
                        int64_t closed_us) {
  db_.exec("UPDATE alarms SET state=?, owner=?, memo=?, closed_us=? WHERE id=?",
           {state, owner.empty() ? json() : json(owner), memo.empty() ? json() : json(memo),
            closed_us ? json(closed_us) : json(), id});
  return *get(id);
}

std::optional<json> AlarmStore::transition(const std::string& id, const std::string& from_state, const std::string& from_owner,
                                           const std::string& state, const std::string& owner, const std::string& memo,
                                           int64_t closed_us, const json& sop) {
  const int n = db_.exec(
      "UPDATE alarms SET state=?, owner=?, memo=?, closed_us=?, sop_json=COALESCE(?, sop_json) WHERE id=? AND state=? AND "
      "COALESCE(owner,'')=?",
      {state, owner.empty() ? json() : json(owner), memo.empty() ? json() : json(memo), closed_us ? json(closed_us) : json(),
       sop.is_null() ? json() : json(sop.dump()), id, from_state, from_owner});
  if (n == 0) return std::nullopt;
  return get(id);
}

AlarmQueue::AlarmQueue(AlarmStore& store, std::function<void(const json&)> on_alarm, size_t cap)
    : store_(store), on_alarm_(std::move(on_alarm)), cap_(cap), worker_([this] { run(); }) {}

AlarmQueue::~AlarmQueue() {
  {
    std::lock_guard lk(mu_);
    stop_ = true;
  }
  cv_.notify_all();
  worker_.join();
}

void AlarmQueue::push(const nvr::dto::Event& ev) {
  if (ev.severity < AlarmStore::kMinSeverity || ev.camera_id.empty()) return;
  {
    std::lock_guard lk(mu_);
    if (q_.size() >= cap_) {
      if (dropped_++ % 100 == 0)
        nvr::log::json({{"level", "warn"}, {"event", "alarm.queue_full"}, {"dropped", dropped_.load()}, {"cap", cap_}});
      return;
    }
    q_.push_back(ev);
  }
  cv_.notify_one();
}

void AlarmQueue::run() {
  for (;;) {
    nvr::dto::Event ev;
    {
      std::unique_lock lk(mu_);
      cv_.wait(lk, [this] { return stop_ || !q_.empty(); });
      if (stop_) return;
      ev = std::move(q_.front());
      q_.pop_front();
    }
    try {
      if (auto a = store_.onEvent(ev); a && on_alarm_) on_alarm_(*a);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "alarm.create_failed"}, {"error", e.what()}});
    }
  }
}

}  // namespace nvr::server::api
