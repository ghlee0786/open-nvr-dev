#include "app/upgrade_commands.h"

#include <filesystem>
#include <optional>

#include <nlohmann/json.hpp>
#include <sqlite3.h>

#include "db/database.h"

namespace nvr::server::app {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

struct DbFacts {
  int64_t schema = 0;
  std::string last_state;
};

// 읽기 전용으로 연다 — 도는 서버의 DB 를 이전하거나 만들지 않는다.
std::optional<DbFacts> readDbFacts(const fs::path& path) {
  std::error_code ec;
  if (!fs::exists(path, ec)) return std::nullopt;
  sqlite3* db = nullptr;
  const auto u8 = path.u8string();
  if (sqlite3_open_v2(std::string(u8.begin(), u8.end()).c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
    sqlite3_close(db);
    throw std::runtime_error("nvr.db 를 열 수 없다");
  }
  sqlite3_busy_timeout(db, 5000);
  DbFacts f;
  auto scalar = [&](const char* q, const char* bind) -> std::optional<std::string> {
    sqlite3_stmt* st = nullptr;
    std::optional<std::string> v;
    if (sqlite3_prepare_v2(db, q, -1, &st, nullptr) == SQLITE_OK) {
      if (bind) sqlite3_bind_text(st, 1, bind, -1, SQLITE_STATIC);
      if (sqlite3_step(st) == SQLITE_ROW && sqlite3_column_type(st, 0) != SQLITE_NULL)
        v = reinterpret_cast<const char*>(sqlite3_column_text(st, 0));
    }
    sqlite3_finalize(st);
    return v;
  };
  if (auto s = scalar("SELECT MAX(id) FROM schema_migrations", nullptr)) f.schema = std::stoll(*s);
  if (auto s = scalar("SELECT value FROM cluster_state WHERE key=?", "cluster.last_state")) {
    const json j = json::parse(*s, nullptr, false);
    if (j.is_object()) f.last_state = j.value("state", "");
  }
  sqlite3_close(db);
  return f;
}

}  // namespace

int runMigrateCommand(const Config& cfg, std::ostream& out) {
  const fs::path path = cfg.data_dir / "nvr.db";
  const int64_t to = db::Database::schemaVersion();
  try {
    const auto facts = readDbFacts(path);
    if (!facts) {
      out << json{{"ok", false}, {"reason", "no_database"}, {"to", to}}.dump() << "\n";
      return 1;
    }
    if (facts->schema > to) {
      out << json{{"ok", false}, {"reason", "newer_schema"}, {"from", facts->schema}, {"to", to}}.dump() << "\n";
      return 1;
    }
    db::Database::open(path);  // 적용하지 않은 마이그레이션을 번호순으로 하나씩
    out << json{{"ok", true}, {"from", facts->schema}, {"to", to}}.dump() << "\n";
    return 0;
  } catch (const std::exception& e) {
    out << json{{"ok", false}, {"reason", "failed"}, {"error", e.what()}, {"to", to}}.dump() << "\n";
    return 1;
  }
}

PrecheckResult upgradePrecheck(const PrecheckFacts& f) {
  if (f.db_schema > f.binary_schema)
    return {false, "newer_schema", "설치된 데이터가 이 판보다 새 판의 것입니다 — 낮은 판으로 덮어 설치하지 않습니다."};
  if (f.cluster_role == "witness" || !f.clustered) return {true, "", ""};
  if (f.last_state == "active")
    return {false, "active_node",
            "이 노드는 이중화 Active 입니다. 먼저 S14 이중화 화면의 수동 전환으로 이 노드를 Standby 로 돌린 뒤 업그레이드하세요."};
  if (f.last_state.empty())
    return {true, "state_unknown", "이 노드의 이중화 상태 기록이 없습니다 — S14 에서 이 노드가 Active 가 아닌지 확인하세요."};
  return {true, "", ""};
}

int runUpgradePrecheckCommand(const Config& cfg, std::ostream& out) {
  try {
    const auto db = readDbFacts(cfg.data_dir / "nvr.db");
    PrecheckFacts f;
    f.cluster_role = cfg.cluster.role;
    f.clustered = !cfg.cluster.peers.empty() || !cfg.cluster.witness.empty();
    f.binary_schema = db::Database::schemaVersion();
    if (db) {
      f.db_schema = db->schema;
      f.last_state = db->last_state;
    }
    const auto r = upgradePrecheck(f);
    out << json{{"ok", r.ok},
                {"reason", r.reason},
                {"message", r.message},
                {"facts",
                 {{"role", f.cluster_role}, {"clustered", f.clustered}, {"last_state", f.last_state},
                  {"db_schema", f.db_schema}, {"binary_schema", f.binary_schema}}}}
                .dump()
        << "\n";
    return r.ok ? 0 : 1;
  } catch (const std::exception& e) {
    out << json{{"ok", false}, {"reason", "failed"}, {"error", e.what()}}.dump() << "\n";
    return 1;
  }
}

}  // namespace nvr::server::app
