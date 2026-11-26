#include "db/migrate.h"

#include <sqlite3.h>

#include <algorithm>
#include <set>
#include <stdexcept>
#include <string>

#include "nvrcore/time.h"

namespace nvr::server::db {

namespace {

void exec(sqlite3* db, const std::string& sql) {
  char* err = nullptr;
  if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &err) != SQLITE_OK) {
    std::string msg = err ? err : sqlite3_errmsg(db);
    sqlite3_free(err);
    throw std::runtime_error(msg);
  }
}

// 결과 행마다 첫 열(정수)을 모은다.
std::vector<int64_t> column(sqlite3* db, const char* sql) {
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK)
    throw std::runtime_error(std::string("nvr.db 마이그레이션 조회 실패: ") + sqlite3_errmsg(db));
  std::vector<int64_t> out;
  int rc;
  while ((rc = sqlite3_step(st)) == SQLITE_ROW) out.push_back(sqlite3_column_int64(st, 0));
  sqlite3_finalize(st);
  if (rc != SQLITE_DONE) throw std::runtime_error(std::string("nvr.db 마이그레이션 조회 실패: ") + sqlite3_errmsg(db));
  return out;
}

// fn 을 한 트랜잭션으로 돈다. 실패하면 되돌리고 what 을 붙여 다시 던진다.
template <class Fn>
void inTransaction(sqlite3* db, const std::string& what, Fn&& fn) {
  try {
    exec(db, "BEGIN IMMEDIATE");
  } catch (const std::exception& e) {
    throw std::runtime_error("nvr.db " + what + " 실패: " + e.what());
  }
  try {
    fn();
    exec(db, "COMMIT");
  } catch (const std::exception& e) {
    sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
    throw std::runtime_error("nvr.db " + what + " 실패: " + e.what());
  }
}

}  // namespace

std::vector<int> applyMigrations(sqlite3* db, std::span<const Migration> migrations) {
  std::vector<Migration> todo(migrations.begin(), migrations.end());
  std::sort(todo.begin(), todo.end(), [](const Migration& a, const Migration& b) { return a.id < b.id; });
  for (size_t i = 1; i < todo.size(); ++i)
    if (todo[i].id == todo[i - 1].id)
      throw std::runtime_error("nvr.db 마이그레이션 번호가 겹친다: " + std::to_string(todo[i].id));

  inTransaction(db, "마이그레이션 표 준비", [&] {
    exec(db, "CREATE TABLE IF NOT EXISTS schema_migrations(id INTEGER PRIMARY KEY, applied_us INTEGER)");
    // 번호 표가 생기기 전 판은 user_version 에 적용한 개수를 두었고, 그 1번이 지금의 0001_base 다.
    if (column(db, "SELECT COUNT(*) FROM schema_migrations")[0] == 0 && column(db, "PRAGMA user_version")[0] >= 1)
      exec(db, "INSERT INTO schema_migrations(id, applied_us) VALUES(1, " + std::to_string(nvr::nowUs()) + ")");
  });

  std::set<int64_t> done;
  for (int64_t id : column(db, "SELECT id FROM schema_migrations")) done.insert(id);
  // 0511 부터 번호는 판이다(PRD R7.4 — 스키마 판 = 가장 큰 번호): 적용된 가장 큰 번호보다 작은 새 번호가 있으면 시작하지
  // 않는다. 0510 이하는 이미 나간 판이라 집합 규칙(빠진 번호를 채움) 그대로 — 갈래마다 늦게 합쳐진 0202 등.
  const int64_t max_done = done.empty() ? 0 : *done.rbegin();
  for (const auto& m : todo)
    if (!done.count(m.id) && m.id >= kOrderedFrom && m.id < max_done)
      throw std::runtime_error("nvr.db 마이그레이션 " + std::string(m.name) + " 의 번호가 이미 적용된 " +
                               std::to_string(max_done) + " 보다 작다 — 새 마이그레이션은 그때 가장 큰 번호보다 커야 한다");
  std::vector<int> applied;
  for (const auto& m : todo) {
    if (done.count(m.id)) continue;
    inTransaction(db, "마이그레이션 " + std::string(m.name), [&] {
      exec(db, std::string(m.sql));
      exec(db, "INSERT INTO schema_migrations(id, applied_us) VALUES(" + std::to_string(m.id) + ", " +
                   std::to_string(nvr::nowUs()) + ")");
    });
    applied.push_back(m.id);
  }
  return applied;
}

}  // namespace nvr::server::db
