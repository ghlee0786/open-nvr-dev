// 설정 복제 oplog(PRD R7.4 · U-019 H2 C1): 항목마다 쓴 노드의 스키마 판 · 보안/일반 분류 · 재기록 출처(origin)를 단다.
// 복제 대상은 PRD 목록을 따르고, nvr.db 는 synchronous=FULL 로 연다.
#include <gtest/gtest.h>

#include <algorithm>

#include "db/database.h"
#include "support/test_support.h"

using namespace nvr::server::db;
using nlohmann::json;

namespace {

class OplogTest : public ::testing::Test {
 protected:
  void SetUp() override { db_ = Database::open(dir_.path() / "nvr.db"); }
  OplogEntry last() {
    const auto all = db_->oplogAfter(db_->lastSeq() - 1, 1);
    EXPECT_EQ(all.size(), 1u);
    return all.empty() ? OplogEntry{} : all[0];
  }
  nvr::test::TempDir dir_;
  std::unique_ptr<Database> db_;
};

bool has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

}  // namespace

TEST_F(OplogTest, EntriesCarrySchemaVersionAndClass) {
  EXPECT_GE(Database::schemaVersion(), 511);
  db_->upsert("users", {{"id", "u1"}, {"username", "kim"}});
  auto e = last();
  EXPECT_EQ(e.schema_version, Database::schemaVersion());
  EXPECT_EQ(e.cls, "security");
  EXPECT_TRUE(e.origin.empty());

  db_->upsert("layouts", {{"user_id", "u1"}, {"version", 1}, {"json", "{}"}});
  EXPECT_EQ(last().cls, "normal");
  // settings 는 키로 가른다 — 접속 · 관리 단말 · 카메라 대역 · 보안 정책 · 권한 판은 보안
  for (const char* k : {"security_policy", "mgmt_terminals", "perm_epoch", "netfilter", "camera_subnets"}) {
    db_->upsert("settings", {{"key", k}, {"value", "{}"}});
    EXPECT_EQ(last().cls, "security") << k;
  }
  db_->upsert("settings", {{"key", "remote_desktop"}, {"value", "{}"}});
  EXPECT_EQ(last().cls, "normal");
  // 세션은 생성이 일반, 폐기 · 잠금이 보안
  const json s = {{"session_id", "s1"}, {"token_hash", "t1"}, {"user_id", "u1"}, {"kind", "work"},
                  {"created_us", 1}, {"absolute_until_us", 2}};
  db_->upsert("sessions", s);
  EXPECT_EQ(last().cls, "normal");
  json revoked = s;
  revoked["revoked_us"] = 3;
  db_->upsert("sessions", revoked);
  EXPECT_EQ(last().cls, "security");
  db_->remove("sessions", {{"session_id", "s1"}});
  EXPECT_EQ(last().cls, "security");
}

TEST_F(OplogTest, ReplicatedTablesFollowPrdList) {
  const auto& t = Database::replicatedTables();
  for (const char* n : {"password_history", "sessions", "user_lockout", "epoch_history", "repl_conflicts"})
    EXPECT_TRUE(has(t, n)) << n;
  for (const char* n : {"cluster_state", "user_login", "exports", "upgrade_tasks", "oplog"}) EXPECT_FALSE(has(t, n)) << n;
  // 설정 백업(R21.8)은 복제 대상 가운데 설정 표만 — 세션 · 잠금 · 비밀번호 이력 · epoch 이력 · conflict 대장은 넣지 않는다
  const auto& c = Database::configTables();
  for (const char* n : {"cameras", "users", "roles", "user_roles", "settings", "layouts", "event_targets"})
    EXPECT_TRUE(has(c, n)) << n;
  for (const char* n : {"password_history", "sessions", "user_lockout", "epoch_history", "repl_conflicts"})
    EXPECT_FALSE(has(c, n)) << n;
  // S21: 북마크 · 잠금 의도는 복제하지만 증거라 설정 백업 밖(R21.8)
  for (const char* n : {"bookmarks", "retention_holds", "hold_status"}) EXPECT_TRUE(has(t, n) && !has(c, n)) << n;
  for (const auto& n : c) EXPECT_TRUE(has(t, n)) << n;  // 설정 표는 모두 복제 대상
}

// user_lockout 복제(판 0511 부터)는 0202 의 locked_at_us 열을 전제한다 — 0511 을 가진 실행 파일에는 0202 가 반드시 있다
// (0202 는 0511 보다 먼저 main 에 들어갔다). 판 510 노드는 user_lockout 을 복제하지 않으므로 0202 유무가 섞여도 무관.
TEST_F(OplogTest, ReplicatedUserLockoutHasLockedAtColumn) {
  EXPECT_EQ(db_->query("SELECT COUNT(*) AS n FROM pragma_table_info('user_lockout') WHERE name='locked_at_us'")[0]["n"], 1);
  db_->upsert("user_lockout", {{"user_id", "u1"}, {"failed_count", 5}, {"locked_until_us", 9}, {"locked_at_us", 7}});
  const auto e = last();
  EXPECT_EQ(e.row["locked_at_us"], 7);
  EXPECT_EQ(e.cls, "security");
}

TEST_F(OplogTest, PasswordHistoryReplicatesByUserAndTime) {
  db_->upsert("password_history", {{"user_id", "u1"}, {"hash", "h"}, {"created_us", 42}});
  const auto e = last();
  EXPECT_EQ(e.pk, json({{"created_us", 42}, {"user_id", "u1"}}));
  EXPECT_EQ(e.cls, "security");
}

TEST_F(OplogTest, ReplicatedEntryKeepsItsVersionClassAndOrigin) {
  // 다른 노드가 보낸 항목(json) — 받은 그대로 남긴다
  const OplogEntry in = json{{"seq", 7}, {"epoch", 2}, {"ts_us", 5}, {"table", "users"}, {"op", "upsert"},
                             {"pk", {{"id", "u9"}}}, {"json", {{"id", "u9"}, {"username", "lee"}}},
                             {"schema_version", 31}, {"class", "security"}, {"origin", "node-a:1:3"}}
                            .get<OplogEntry>();
  db_->applyReplicated(in);
  const auto e = db_->oplogAfter(6, 1).at(0);
  EXPECT_EQ(e.schema_version, 31);
  EXPECT_EQ(e.cls, "security");
  EXPECT_EQ(e.origin, "node-a:1:3");
  const json out = e;
  EXPECT_EQ(out["origin"], "node-a:1:3");
  EXPECT_EQ(out["class"], "security");

  // 옛 판 노드가 보낸 항목에는 새 키가 없다 — 판 0 · normal · origin 없음
  const OplogEntry old = json{{"seq", 8}, {"epoch", 2}, {"ts_us", 6}, {"table", "layouts"}, {"op", "upsert"},
                              {"pk", {{"user_id", "u9"}}}, {"json", {{"user_id", "u9"}, {"version", 1}}}}
                             .get<OplogEntry>();
  EXPECT_EQ(old.schema_version, 0);
  EXPECT_EQ(old.cls, "normal");
  EXPECT_TRUE(old.origin.empty());
  EXPECT_TRUE(json(old)["origin"].is_null());
}

// 비 Active 노드(setOplogWriter 가 false)의 로컬 쓰기는 행만 바꾸고 oplog 를 남기지 않는다(H2 C4). 받은 항목은 그대로.
TEST_F(OplogTest, NonWriterLocalWritesLeaveNoEntry) {
  db_->upsert("layouts", {{"user_id", "u1"}, {"version", 1}});
  const int64_t n = db_->lastSeq();
  db_->setOplogWriter([] { return false; });
  db_->upsert("layouts", {{"user_id", "u1"}, {"version", 2}});
  db_->remove("layouts", {{"user_id", "u1"}});
  EXPECT_EQ(db_->lastSeq(), n);
  EXPECT_TRUE(db_->query("SELECT 1 AS x FROM layouts WHERE user_id='u1'").empty());
  db_->applyReplicated(json{{"seq", n + 1}, {"epoch", 0}, {"ts_us", 1}, {"table", "layouts"}, {"op", "upsert"},
                            {"pk", {{"user_id", "u2"}}}, {"json", {{"user_id", "u2"}, {"version", 1}}}}
                           .get<OplogEntry>());
  EXPECT_EQ(db_->lastSeq(), n + 1);
  db_->setOplogWriter({});
  db_->upsert("layouts", {{"user_id", "u3"}, {"version", 1}});
  EXPECT_EQ(db_->lastSeq(), n + 2);
}

TEST_F(OplogTest, OpensWithSynchronousFullAndConflictTable) {
  EXPECT_EQ(db_->query("PRAGMA synchronous")[0]["synchronous"], 2);  // FULL
  EXPECT_EQ(db_->query("SELECT COUNT(*) AS n FROM sqlite_master WHERE type='table' AND name='repl_conflicts'")[0]["n"], 1);
  EXPECT_EQ(db_->query("SELECT COUNT(*) AS n FROM pragma_table_info('oplog') WHERE name IN "
                       "('schema_version','class','origin')")[0]["n"],
            3);
}

// 리뷰2 fffa MINOR — 프라이버시 마스크가 바뀌는 카메라 쓰기는 보안 분류(R7.4: 접근을 줄이거나 넓히는 변경). 다른 열만
// 바뀌면 일반.
TEST_F(OplogTest, CameraPrivacyMaskChangeIsSecurity) {
  const json cam = {{"id", "c1"}, {"name", "정문"}, {"host", "10.0.0.1"}};
  db_->upsert("cameras", cam);
  EXPECT_EQ(last().cls, "normal");
  const std::string masks = R"({"masks":[{"id":"m1"}]})";
  db_->upsert("cameras", {{"id", "c1"}, {"privacy_masks", masks}});
  EXPECT_EQ(last().cls, "security");
  db_->upsert("cameras", {{"id", "c1"}, {"name", "정문2"}, {"privacy_masks", masks}});  // 마스크는 그대로
  EXPECT_EQ(last().cls, "normal");
  db_->upsert("cameras", {{"id", "c1"}, {"privacy_masks", nullptr}});  // 지움(보기를 넓힘)
  EXPECT_EQ(last().cls, "security");
}
