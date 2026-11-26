#pragma once
// nvr.db(계약 5): WAL 모드 SQLite 연결 하나를 recursive_mutex 로 지킨다. 복제 테이블의 쓰기는 모두 upsert/remove 를
// 거쳐 같은 트랜잭션에서 oplog 에 남고(PRD R7.2), 커밋 뒤 구독자에게 알린다.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

struct sqlite3;

namespace nvr::server::db {

// JSON 은 {"seq","epoch","ts_us","table","op","pk","json"} 이다. pk · json 은 객체로 싣는다(문자열도 받는다).
struct OplogEntry {
  int64_t seq = 0, epoch = 0, ts_us = 0;
  std::string table, op;  // op: "upsert" | "delete"
  nlohmann::json pk, row;
  int64_t schema_version = 0;  // 쓴 노드의 nvr.db 마이그레이션 판(R7.4 — 받는 쪽은 자기 판 이하만 적용)
  std::string cls = "normal";  // "security" | "normal"(R7.4 보안 분류)
  std::string origin;          // 다른 노드에서 넘겨받은 항목의 "node:epoch:seq"(보통 빈 값)
};
void to_json(nlohmann::json& j, const OplogEntry& e);
void from_json(const nlohmann::json& j, OplogEntry& e);

// op: "upsert" | "delete" | "snapshot"(loadSnapshot 으로 테이블 전체가 바뀌었다 — pk 는 null)
struct Change {
  std::string table, op;
  nlohmann::json pk;
};

class Database {
 public:
  // 마이그레이션을 하고 기본 프로파일을 시드한다(oplog 없이, 이미 있으면 그대로). 실패하면 std::runtime_error.
  static std::unique_ptr<Database> open(const std::filesystem::path& path);
  ~Database();
  Database(const Database&) = delete;
  Database& operator=(const Database&) = delete;

  sqlite3* handle();
  std::recursive_mutex& mutex();

  // 행 JSON 은 {열 이름: 값}(BLOB 은 {"$b64":"…"}, NULL 은 null). upsert 는 준 열만 고친다.
  void upsert(const std::string& table, const nlohmann::json& row);
  // pk 는 PK 열만 담은 객체
  void remove(const std::string& table, const nlohmann::json& pk);
  // 안의 upsert/remove/exec 는 한 트랜잭션이 된다. 예외면 되돌리고 다시 던진다. 겹쳐 부르면 바깥 것에 합친다.
  void transaction(const std::function<void(Database&)>& fn);

  int64_t lastSeq();
  int64_t epoch();
  void setEpoch(int64_t epoch);
  std::vector<OplogEntry> oplogAfter(int64_t seq, int limit);
  // 같은 seq/epoch 로 자기 oplog 에도 남긴다.
  void applyReplicated(const OplogEntry& e);
  // {"seq","epoch","tables":{"<복제 테이블>":[행…]}}
  nlohmann::json snapshot();
  void loadSnapshot(const nlohmann::json& snap);

  int subscribe(std::function<void(const Change&)> fn);
  void unsubscribe(int id);
  // 노드 로컬 값(cluster_state). 없으면 "".
  std::string localGet(const std::string& key);
  void localSet(const std::string& key, const std::string& value);

  // 계약 밖 도우미 — 매개변수 바인딩 질의. 결과 행은 upsert 와 같은 {열: 값} JSON 이다.
  std::vector<nlohmann::json> query(const std::string& sql, const std::vector<nlohmann::json>& params = {});
  // 로컬 테이블 쓰기용(oplog 없음). 바뀐 행 수를 돌려준다.
  int exec(const std::string& sql, const std::vector<nlohmann::json>& params = {});
  int64_t lastInsertRowid();
  static const std::vector<std::string>& replicatedTables();
  // 설정 표 — 복제 대상 가운데 설정 백업(R21.8)에 넣는 것(세션 · 잠금 · 비밀번호 이력 · epoch 이력 · conflict 대장 제외).
  static const std::vector<std::string>& configTables();
  // 이 실행 파일의 nvr.db 마이그레이션 판(가장 큰 번호).
  static int64_t schemaVersion();
  // R7.4 보안 분류 — "security" | "normal". row_or_pk 는 upsert 면 쓴 뒤의 행, delete 면 pk.
  static std::string classify(const std::string& table, const std::string& op, const nlohmann::json& row_or_pk);

 private:
  struct TableInfo {
    std::vector<std::string> cols, pk;
  };
  Database() = default;
  void migrate();
  void seed();
  void loadTableInfo();
  const TableInfo& info(const std::string& table) const;
  void writeRow(const std::string& table, const nlohmann::json& row);
  void deleteRow(const std::string& table, const nlohmann::json& pk);
  nlohmann::json readRow(const std::string& table, const nlohmann::json& pk);
  void appendOplog(const OplogEntry& e);
  void notify(const std::vector<Change>& changes);

  sqlite3* db_ = nullptr;
  std::recursive_mutex mu_;
  int depth_ = 0;                // transaction 깊이
  std::vector<Change> pending_;  // 커밋 뒤 알릴 변경
  std::map<std::string, TableInfo> tables_;

  std::mutex subs_mu_;
  int next_sub_ = 1;
  std::map<int, std::function<void(const Change&)>> subs_;
};

}  // namespace nvr::server::db
