#include <gtest/gtest.h>

#include <atomic>

#include "db/database.h"
#include "support/test_support.h"

using nlohmann::json;
using nvr::server::db::Change;
using nvr::server::db::Database;
using nvr::server::db::OplogEntry;

namespace {

class DatabaseTest : public ::testing::Test {
 protected:
  nvr::test::TempDir dir_;
  std::unique_ptr<Database> open(const char* name = "nvr.db") { return Database::open(dir_.path() / name); }
};

TEST_F(DatabaseTest, OpensInWalModeAndSeedsBuiltinRolesWithoutOplog) {
  auto db = open();
  EXPECT_EQ(db->query("PRAGMA journal_mode")[0]["journal_mode"], "wal");
  EXPECT_EQ(db->query("PRAGMA foreign_keys")[0]["foreign_keys"], 0);
  auto roles = db->query("SELECT id FROM roles ORDER BY id");
  std::vector<std::string> ids;
  for (auto& r : roles) ids.push_back(r["id"].get<std::string>());
  EXPECT_EQ(ids, (std::vector<std::string>{"role-auditor", "role-monitor", "role-operator", "role-secadmin",
                                           "role-sysadmin"}));
  EXPECT_EQ(db->lastSeq(), 0);

  // 다시 열어도 마이그레이션 · 시드가 겹치지 않고, 고친 기본 프로파일을 덮어쓰지 않는다.
  db->exec("UPDATE roles SET name='바뀐 이름' WHERE id='role-monitor'");
  db.reset();
  db = open();
  EXPECT_EQ(db->query("SELECT name FROM roles WHERE id='role-monitor'")[0]["name"], "바뀐 이름");
  EXPECT_EQ(db->query("PRAGMA user_version")[0]["user_version"], 1);
}

TEST_F(DatabaseTest, EveryWriteAddsOplogWithMonotonicSeq) {
  auto db = open();
  db->upsert("regions", {{"id", "r1"}, {"name", "본관동"}});
  db->upsert("regions", {{"id", "r1"}, {"name", "본관동2"}});
  db->transaction([](Database& d) {
    d.upsert("settings", {{"key", "a"}, {"value", "1"}});
    d.upsert("group_members", {{"group_id", "g"}, {"camera_id", "c"}});
  });
  db->remove("regions", {{"id", "r1"}});

  auto log = db->oplogAfter(0, 100);
  ASSERT_EQ(log.size(), 5u);
  for (size_t i = 0; i < log.size(); ++i) EXPECT_EQ(log[i].seq, static_cast<int64_t>(i + 1));
  EXPECT_EQ(log[0].table, "regions");
  EXPECT_EQ(log[0].op, "upsert");
  EXPECT_EQ(log[0].pk, json({{"id", "r1"}}));
  EXPECT_EQ(log[1].row["name"], "본관동2");
  EXPECT_EQ(log[3].pk, json({{"group_id", "g"}, {"camera_id", "c"}}));
  EXPECT_EQ(log[4].op, "delete");
  EXPECT_EQ(db->lastSeq(), 5);
  EXPECT_EQ(db->oplogAfter(3, 1).size(), 1u);
  EXPECT_EQ(db->oplogAfter(3, 1)[0].seq, 4);

  // 실패한 트랜잭션은 행도 oplog 도 남기지 않는다.
  EXPECT_THROW(db->transaction([](Database& d) {
    d.upsert("regions", {{"id", "r2"}, {"name", "x"}});
    throw std::runtime_error("실패");
  }),
               std::runtime_error);
  EXPECT_EQ(db->lastSeq(), 5);
  EXPECT_TRUE(db->query("SELECT * FROM regions WHERE id='r2'").empty());
}

TEST_F(DatabaseTest, RejectsUnknownTableColumnAndMissingPk) {
  auto db = open();
  EXPECT_THROW(db->upsert("sessions", {{"token_hash", "x"}}), std::invalid_argument);
  EXPECT_THROW(db->upsert("regions", {{"id", "r"}, {"name", "n"}, {"bogus", 1}}), std::invalid_argument);
  EXPECT_THROW(db->upsert("regions", {{"name", "n"}}), std::invalid_argument);
  EXPECT_EQ(db->lastSeq(), 0);
}

TEST_F(DatabaseTest, OplogCarriesEpochAndFullRow) {
  auto db = open();
  db->setEpoch(7);
  EXPECT_EQ(db->epoch(), 7);
  db->upsert("cameras", {{"id", "c1"}, {"name", "cam"}, {"host", "10.0.0.1"}});
  db->upsert("cameras", {{"id", "c1"}, {"description", "정문"}});  // 일부 열만
  auto log = db->oplogAfter(0, 10);
  ASSERT_EQ(log.size(), 2u);
  EXPECT_EQ(log[1].epoch, 7);
  EXPECT_EQ(log[1].row["name"], "cam");
  EXPECT_EQ(log[1].row["description"], "정문");
  EXPECT_EQ(log[1].row["http_port"], 80);
  // JSON 왕복
  OplogEntry back = json(log[1]).get<OplogEntry>();
  EXPECT_EQ(back.seq, log[1].seq);
  EXPECT_EQ(back.row, log[1].row);
  EXPECT_EQ(json(log[1])["json"]["name"], "cam");
}

TEST_F(DatabaseTest, ApplyReplicatedReproducesRowsAndOplog) {
  auto a = open("a.db");
  auto b = open("b.db");
  a->setEpoch(3);
  a->upsert("cameras", {{"id", "c1"},
                        {"name", "cam"},
                        {"host", "h"},
                        {"password_enc", {{"$b64", "AAECAw=="}}},
                        {"geo_lat", 37.5}});
  a->upsert("users", {{"id", "u1"}, {"username", "kim"}});
  a->upsert("user_roles", {{"user_id", "u1"}, {"role_id", "role-monitor"}});
  a->remove("user_roles", {{"user_id", "u1"}, {"role_id", "role-monitor"}});

  for (const auto& e : a->oplogAfter(b->lastSeq(), 100)) b->applyReplicated(json(e).get<OplogEntry>());

  EXPECT_EQ(b->query("SELECT * FROM cameras"), a->query("SELECT * FROM cameras"));
  EXPECT_EQ(b->query("SELECT * FROM users"), a->query("SELECT * FROM users"));
  EXPECT_TRUE(b->query("SELECT * FROM user_roles").empty());
  EXPECT_EQ(b->query("SELECT password_enc FROM cameras")[0]["password_enc"]["$b64"], "AAECAw==");
  EXPECT_EQ(b->lastSeq(), a->lastSeq());
  auto la = a->oplogAfter(0, 100), lb = b->oplogAfter(0, 100);
  ASSERT_EQ(la.size(), lb.size());
  for (size_t i = 0; i < la.size(); ++i) {
    EXPECT_EQ(lb[i].seq, la[i].seq);
    EXPECT_EQ(lb[i].epoch, 3);
    EXPECT_EQ(lb[i].row, la[i].row);
  }
  // 이어서 쓰면 seq 가 이어진다.
  b->upsert("settings", {{"key", "k"}, {"value", "v"}});
  EXPECT_EQ(b->lastSeq(), a->lastSeq() + 1);
}

TEST_F(DatabaseTest, SnapshotLoadSnapshotRoundTrip) {
  auto a = open("a.db");
  auto b = open("b.db");
  a->setEpoch(2);
  a->upsert("regions", {{"id", "r1"}, {"name", "본관동"}});
  a->upsert("regions", {{"id", "r2"}, {"parent_id", "r1"}, {"name", "정문"}, {"sort", 2}});
  a->upsert("cameras", {{"id", "c1"}, {"name", "cam"}, {"host", "h"}, {"password_enc", {{"$b64", "/w=="}}}});
  a->upsert("layouts", {{"user_id", "u1"}, {"version", 3}, {"json", "{}"}});
  b->upsert("regions", {{"id", "old"}, {"name", "지워질 것"}});

  auto snap = a->snapshot();
  EXPECT_EQ(snap["seq"], a->lastSeq());
  EXPECT_EQ(snap["epoch"], 2);
  EXPECT_EQ(snap["tables"]["regions"].size(), 2u);
  b->loadSnapshot(json::parse(snap.dump()));
  EXPECT_EQ(b->snapshot(), snap);
  EXPECT_EQ(b->lastSeq(), a->lastSeq());
  EXPECT_EQ(b->epoch(), 2);

  // 스냅숏 뒤의 oplog 를 이어 받는다.
  a->upsert("settings", {{"key", "x"}, {"value", "1"}});
  for (const auto& e : a->oplogAfter(b->lastSeq(), 100)) b->applyReplicated(e);
  EXPECT_EQ(b->snapshot(), a->snapshot());
}

TEST_F(DatabaseTest, SubscribersAreNotifiedAfterCommit) {
  auto db = open();
  std::vector<Change> seen;
  int id = db->subscribe([&](const Change& c) {
    // 커밋 뒤에 부르므로 바뀐 행이 이미 보인다.
    if (c.op == "upsert") EXPECT_FALSE(db->query("SELECT * FROM regions WHERE id=?", {c.pk["id"]}).empty());
    seen.push_back(c);
  });
  db->upsert("regions", {{"id", "r1"}, {"name", "a"}});
  db->transaction([](Database& d) {
    d.upsert("regions", {{"id", "r2"}, {"name", "b"}});
    d.remove("regions", {{"id", "r1"}});
  });
  ASSERT_EQ(seen.size(), 3u);
  EXPECT_EQ(seen[0].table, "regions");
  EXPECT_EQ(seen[0].op, "upsert");
  EXPECT_EQ(seen[0].pk, json({{"id", "r1"}}));
  EXPECT_EQ(seen[2].op, "delete");

  auto other = open("other.db");
  OplogEntry e{1, 1, 1, "settings", "upsert", {{"key", "k"}}, {{"key", "k"}, {"value", "v"}}};
  std::atomic<int> replicated{0}, snapshots{0};
  other->subscribe([&](const Change& c) {
    if (c.table == "settings" && c.op == "upsert") ++replicated;
    if (c.op == "snapshot") ++snapshots;
  });
  other->applyReplicated(e);
  EXPECT_EQ(replicated, 1);
  other->loadSnapshot(db->snapshot());
  EXPECT_EQ(snapshots, static_cast<int>(Database::replicatedTables().size()));

  db->unsubscribe(id);
  db->upsert("regions", {{"id", "r3"}, {"name", "c"}});
  EXPECT_EQ(seen.size(), 3u);
}

TEST_F(DatabaseTest, LocalValuesAreNotReplicated) {
  auto db = open();
  EXPECT_EQ(db->localGet("node_id"), "");
  db->localSet("node_id", "n1");
  db->localSet("node_id", "n2");
  EXPECT_EQ(db->localGet("node_id"), "n2");
  EXPECT_EQ(db->lastSeq(), 0);
  EXPECT_FALSE(db->snapshot()["tables"].contains("cluster_state"));
}

}  // namespace

// 사용자 삭제를 oplog 로 받은 노드도 그 사용자의 노드 로컬 로그인 · 잠금 기록(시각 · IP)을 지운다(S12 — 피어 정리).
TEST_F(DatabaseTest, ReplicatedUserDeleteClearsNodeLocalLoginRows) {
  auto a = open("a.db");
  auto b = open("b.db");
  a->upsert("users", {{"id", "u1"}, {"username", "kim"}});
  for (const auto& e : a->oplogAfter(b->lastSeq(), 100)) b->applyReplicated(e);
  b->exec("INSERT INTO user_login(user_id, last_login_us, last_login_ip) VALUES('u1', 1, '10.0.0.9')");
  b->exec("INSERT INTO user_lockout(user_id, failed_count, locked_until_us) VALUES('u1', 2, 0)");
  b->exec("INSERT INTO user_login(user_id, last_login_us, last_login_ip) VALUES('u2', 1, '10.0.0.8')");
  a->remove("users", {{"id", "u1"}});
  for (const auto& e : a->oplogAfter(b->lastSeq(), 100)) b->applyReplicated(e);
  EXPECT_TRUE(b->query("SELECT 1 FROM user_login WHERE user_id='u1'").empty());
  EXPECT_TRUE(b->query("SELECT 1 FROM user_lockout WHERE user_id='u1'").empty());
  EXPECT_FALSE(b->query("SELECT 1 FROM user_login WHERE user_id='u2'").empty());  // 다른 사용자는 그대로
}
