#include "auth/audit_migrate.h"

#include <string>

#include "nvrcore/encoding.h"
#include "nvrcore/log.h"

namespace nvr::server::auth {

using nlohmann::json;

namespace {

std::string str(const json& v) { return v.is_string() ? v.get<std::string>() : std::string{}; }

// 옛 표의 chain 열(Database::query 는 BLOB 을 {"$b64": …} 로 낸다)
std::vector<uint8_t> storedChain(const json& v) {
  if (!v.is_object() || !v.contains("$b64")) return {};
  return nvr::base64Decode(v["$b64"].get<std::string>()).value_or(std::vector<uint8_t>{});
}

// 옛 행 → 새 행. 옛 detail 은 legacyWrite 의 {result, reason, detail} JSON 이거나, 다른 JSON, 또는 문자열(거부 코드)이다.
AuditImportRow importRow(const json& r) {
  AuditImportRow out;
  out.ts_us = r.value("ts_us", int64_t{0});
  AuditEvent& e = out.event;
  e.action = str(r["action"]);
  e.user_id = str(r["user_id"]);
  e.username = str(r["username"]);
  e.target = str(r["target"]);
  e.ip = str(r["ip"]);
  const std::string raw = str(r["detail"]);
  json inner = nullptr;
  if (!raw.empty()) {
    json d = json::parse(raw, nullptr, false);
    if (d.is_discarded()) {
      e.reason = raw;
    } else if (d.is_object() && d.contains("result") && d.contains("detail")) {
      if (d["result"].is_string() && !d["result"].get<std::string>().empty()) e.result = d["result"].get<std::string>();
      e.reason = str(d.value("reason", json()));
      inner = d["detail"];
    } else {
      inner = std::move(d);
    }
  }
  e.detail = inner.is_object() ? inner : inner.is_null() ? json::object() : json{{"value", inner}};
  e.detail["legacy_id"] = r["id"];
  return out;
}

}  // namespace

AuditMigrateResult migrateLegacyAudit(db::Database& nvr_db, const std::vector<uint8_t>& audit_key, AuditLog& audit,
                                      const std::function<void(size_t)>& on_row) {
  AuditMigrateResult res;
  // 앞 이전이 옮긴 마지막 옛 id — audit.migrate 행이 「옮겼다」 의 유일한 근거다(nvr.db 에는 표시하지 않는다).
  int64_t done_id = 0;
  {
    AuditQuery q;
    q.action = "audit.migrate";
    q.sort = "seq";
    q.limit = 1;
    const json last = audit.list(q);
    if (!last.empty() && last[0]["detail"].is_object())
      done_id = last[0]["detail"].value("legacy_last_id", int64_t{0});
  }

  // 옛 체인을 처음부터 끝까지 검증한다(이미 옮긴 행이 나중에 바뀌었어도 여기서 드러난다).
  const auto rows = nvr_db.query("SELECT * FROM audit ORDER BY id");
  std::vector<uint8_t> prev;
  for (const auto& r : rows) {
    const auto stored = storedChain(r["chain"]);
    if (res.legacy_chain_ok && stored != legacyAuditChain(audit_key, prev, r)) {
      res.legacy_chain_ok = false;
      res.first_bad_id = r["id"].get<int64_t>();
    }
    prev = stored;
  }

  std::vector<AuditImportRow> todo;
  for (const auto& r : rows)
    if (r["id"].get<int64_t>() > done_id) todo.push_back(importRow(r));
  if (todo.empty()) return res;

  res.rows = static_cast<int64_t>(todo.size());
  res.delta = done_id > 0;
  json detail = {{"legacy_rows", res.rows},
                 {"legacy_first_id", todo.front().event.detail["legacy_id"]},
                 {"legacy_last_id", todo.back().event.detail["legacy_id"]},
                 {"legacy_head", nvr::hexEncode(prev)},
                 {"legacy_chain_ok", res.legacy_chain_ok}};
  if (!res.legacy_chain_ok) detail["first_bad_id"] = res.first_bad_id;
  if (res.delta) detail["delta"] = true;
  AuditEvent mark;
  mark.action = "audit.migrate";
  mark.target = "nvr.db";
  mark.detail = std::move(detail);
  if (!res.legacy_chain_ok) {
    mark.result = "failed";
    mark.reason = "legacy_chain_broken";
  }
  audit.importRows(todo, mark, on_row);
  res.migrated = true;
  if (!res.legacy_chain_ok)
    nvr::log::json({{"level", "critical"},
                    {"event", "audit.legacy_chain_broken"},
                    {"first_bad_id", res.first_bad_id},
                    {"hint", "옛 nvr.db 감사 표가 바뀌었다 — 옮긴 뒤에도 옛 표는 그대로 두니 대조한다"}});
  return res;
}

}  // namespace nvr::server::auth
