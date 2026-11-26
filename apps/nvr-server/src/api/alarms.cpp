#include "api/alarms.h"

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

std::vector<json> AlarmStore::list(const std::vector<std::string>& states, int64_t from_us, int64_t to_us, int limit) {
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

}  // namespace nvr::server::api
