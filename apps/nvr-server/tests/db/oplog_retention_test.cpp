// 설정 복제 oplog 의 보존 · 재기록 · 커밋 훅 · 판 검사(PRD R7.4 · U-019 H2 C2).
#include <gtest/gtest.h>

#include <chrono>
#include <future>

#include "db/database.h"
#include "support/test_support.h"

using namespace nvr::server::db;
using nlohmann::json;

namespace {

class OplogRetentionTest : public ::testing::Test {
 protected:
  void SetUp() override { db_ = Database::open(dir_.path() / "nvr.db"); }
  void layouts(int n) {
    for (int i = 0; i < n; ++i) db_->upsert("layouts", {{"user_id", "u" + std::to_string(i)}, {"version", 1}});
  }
  nvr::test::TempDir dir_;
  std::unique_ptr<Database> db_;
};

}  // namespace

// 리뷰2 MINOR ②: SQLite 제약 위반(UNIQUE 등)은 db::ConstraintViolation — 보관함 재기록이 충돌(대장)과 지나가는 오류(재시도)를
// 가른다. 메시지는 전과 같다(runtime_error 를 잇는다).
TEST_F(OplogRetentionTest, ConstraintViolationIsTyped) {
  db_->upsert("users", {{"id", "u1"}, {"username", "same"}});
  EXPECT_THROW(db_->upsert("users", {{"id", "u2"}, {"username", "same"}}), ConstraintViolation);
  try {
    db_->upsert("users", {{"id", "u2"}, {"username", "same"}});
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string(e.what()).find("UNIQUE"), std::string::npos);
  }
  EXPECT_EQ(db_->query("SELECT 1 AS x FROM users WHERE id='u2'").size(), 0u);
}

TEST_F(OplogRetentionTest, PruneKeepsRecentAndMinimumCount) {
  layouts(10);
  const int64_t last = db_->lastSeq();
  EXPECT_EQ(db_->oplogBaseSeq(), 0);
  // 하루보다 오래된 항목은 없다 — 아무것도 지우지 않는다
  EXPECT_EQ(db_->pruneOplog(int64_t{86400} * 1'000'000, 3), 0);
  EXPECT_EQ(db_->oplogAfter(0, 100).size(), 10u);
  // 나이 조건이 0 이면 최근 3건만 남긴다 — 잘라 낸 끝이 base, lastSeq 는 그대로
  EXPECT_EQ(db_->pruneOplog(0, 3), 7);
  EXPECT_EQ(db_->oplogBaseSeq(), last - 3);
  EXPECT_EQ(db_->lastSeq(), last);
  const auto left = db_->oplogAfter(0, 100);
  ASSERT_EQ(left.size(), 3u);
  EXPECT_EQ(left.front().seq, last - 2);
  // 다음 쓰기는 이어지는 seq
  layouts(1);
  EXPECT_EQ(db_->lastSeq(), last + 1);
  EXPECT_EQ(db_->pruneOplog(0, 4), 0);  // 남은 4건이 최소 건수 안
}

// 리뷰 MINOR(C9): 쪽 단위 정리 — 한 번에 max_rows 건까지만 한 트랜잭션으로 지운다(업그레이드 뒤 첫 정리가 쓰기를 오래
// 막지 않게). 되풀이하면 같은 끝(최근 min_keep 건)에 닿는다.
TEST_F(OplogRetentionTest, PruneInBatchesBoundsEachTransaction) {
  layouts(50);
  const int64_t last = db_->lastSeq();
  const int64_t first = db_->oplogAfter(0, 1).front().seq;
  EXPECT_EQ(db_->pruneOplog(0, 5, 10), 10);
  EXPECT_EQ(db_->oplogBaseSeq(), first - 1 + 10);
  // 쪽 사이에 다른 쓰기가 끼어도 이어진다
  layouts(1);
  int rounds = 1;
  while (db_->pruneOplog(0, 5, 10) > 0) ++rounds;
  EXPECT_EQ(rounds, 5);  // 51 − 5 = 46 → 10 · 10 · 10 · 10 · 6
  EXPECT_EQ(db_->oplogAfter(0, 100).size(), 5u);
  EXPECT_EQ(db_->oplogBaseSeq(), last + 1 - 5);
  EXPECT_EQ(db_->pruneOplog(0, 5, 0), 0);  // 0 = 상한 없음(예전 동작)
}

// 카드 A 리뷰2 M1: 실패 계수만 올리는 user_lockout 쓰기(locked_until_us 0)와 잠금 해제(삭제)는 접근을 줄이지 않으므로
// normal — 잠그는 쓰기만 security(R7.4). 없는 계정과 같은 응답이 되게(계정 열거 방지 — R8.2).
TEST(OplogClassify, UserLockoutCountOnlyIsNormal) {
  EXPECT_EQ(Database::classify("user_lockout", "upsert", {{"user_id", "u"}, {"failed_count", 2}, {"locked_until_us", 0}}), "normal");
  EXPECT_EQ(Database::classify("user_lockout", "upsert", {{"user_id", "u"}, {"failed_count", 0}, {"locked_until_us", 123}}),
            "security");
  EXPECT_EQ(Database::classify("user_lockout", "delete", {{"user_id", "u"}}), "normal");
}

TEST_F(OplogRetentionTest, LoadSnapshotKeepsLargerEpoch) {
  db_->setEpoch(5);
  db_->loadSnapshot({{"seq", 3}, {"epoch", 2}, {"tables", json::object()}});
  EXPECT_EQ(db_->epoch(), 5);  // 작은 epoch 의 스냅숏이 epoch 를 되돌리지 않는다
  db_->loadSnapshot({{"seq", 4}, {"epoch", 9}, {"tables", json::object()}});
  EXPECT_EQ(db_->epoch(), 9);
  EXPECT_EQ(db_->lastSeq(), 4);
}

TEST_F(OplogRetentionTest, ApplyAsLocalRecordsOrigin) {
  db_->setEpoch(4);
  layouts(2);
  const int64_t before = db_->lastSeq();
  OplogEntry e = json{{"seq", 77}, {"epoch", 3}, {"ts_us", 1}, {"table", "users"}, {"op", "upsert"},
                      {"pk", {{"id", "u9"}}}, {"json", {{"id", "u9"}, {"username", "lee"}}},
                      {"schema_version", 31}, {"class", "security"}}
                     .get<OplogEntry>();
  EXPECT_FALSE(db_->hasOrigin("node-b:3:77"));
  db_->applyAsLocal(e, "node-b:3:77");
  // 지금 epoch · 새 seq 의 로컬 쓰기 — 원래 자리는 origin 으로
  const auto got = db_->oplogAfter(before, 10);
  ASSERT_EQ(got.size(), 1u);
  EXPECT_EQ(got[0].seq, before + 1);
  EXPECT_EQ(got[0].epoch, 4);
  EXPECT_EQ(got[0].origin, "node-b:3:77");
  EXPECT_EQ(got[0].schema_version, Database::schemaVersion());
  EXPECT_EQ(got[0].cls, "security");
  EXPECT_EQ(db_->query("SELECT username FROM users WHERE id='u9'")[0]["username"], "lee");
  EXPECT_TRUE(db_->hasOrigin("node-b:3:77"));
  EXPECT_FALSE(db_->hasOrigin("node-b:3:78"));
}

TEST_F(OplogRetentionTest, CommitHookRunsOncePerOuterTransactionOutsideTheLock) {
  int calls = 0;
  int64_t seen_seq = 0;
  bool seen_security = false, other_thread_ok = false;
  db_->setCommitHook([&](int64_t seq, bool security) {
    ++calls;
    seen_seq = seq;
    seen_security = security;
    // 훅은 DB 잠금 밖에서 돈다 — 다른 스레드의 읽기가 막히지 않는다(반동기 확인을 기다리는 동안)
    auto f = std::async(std::launch::async, [&] { return db_->lastSeq(); });
    other_thread_ok = f.wait_for(std::chrono::seconds(5)) == std::future_status::ready && f.get() == seq;
  });
  db_->transaction([&](Database& d) {
    d.upsert("users", {{"id", "u1"}, {"username", "kim"}});
    d.upsert("layouts", {{"user_id", "u1"}, {"version", 1}});
  });
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(seen_seq, db_->lastSeq());
  EXPECT_TRUE(seen_security);
  EXPECT_TRUE(other_thread_ok);

  db_->upsert("layouts", {{"user_id", "u1"}, {"version", 2}});
  EXPECT_EQ(calls, 2);
  EXPECT_FALSE(seen_security);

  // 받은 항목 · 스냅숏 · 재기록은 훅 대상이 아니다
  db_->applyReplicated(json{{"seq", db_->lastSeq() + 1}, {"epoch", 0}, {"ts_us", 1}, {"table", "layouts"}, {"op", "upsert"},
                            {"pk", {{"user_id", "u2"}}}, {"json", {{"user_id", "u2"}, {"version", 1}}}}
                           .get<OplogEntry>());
  db_->applyAsLocal(json{{"seq", 5}, {"epoch", 0}, {"ts_us", 1}, {"table", "layouts"}, {"op", "upsert"},
                         {"pk", {{"user_id", "u3"}}}, {"json", {{"user_id", "u3"}, {"version", 1}}}}
                        .get<OplogEntry>(),
                    "node-b:0:5");
  db_->loadSnapshot(db_->snapshot());
  EXPECT_EQ(calls, 2);

  // 롤백한 트랜잭션은 부르지 않는다
  EXPECT_THROW(db_->transaction([&](Database& d) {
    d.upsert("users", {{"id", "u4"}, {"username", "park"}});
    throw std::runtime_error("되돌림");
  }),
               std::runtime_error);
  EXPECT_EQ(calls, 2);
}

TEST_F(OplogRetentionTest, NewerSchemaEntryIsNotApplied) {
  const int64_t before = db_->lastSeq();
  const OplogEntry e = json{{"seq", before + 1}, {"epoch", 0}, {"ts_us", 1}, {"table", "layouts"}, {"op", "upsert"},
                            {"pk", {{"user_id", "u1"}}}, {"json", {{"user_id", "u1"}, {"version", 1}}},
                            {"schema_version", Database::schemaVersion() + 1}}
                           .get<OplogEntry>();
  try {
    db_->applyReplicated(e);
    ADD_FAILURE() << "판이 더 큰 항목을 적용했다";
  } catch (const SchemaBehind& s) {
    EXPECT_EQ(s.entry_version, Database::schemaVersion() + 1);
    EXPECT_EQ(s.local_version, Database::schemaVersion());
  }
  EXPECT_THROW(db_->applyAsLocal(e, "node-b:0:1"), SchemaBehind);
  EXPECT_EQ(db_->lastSeq(), before);
  EXPECT_TRUE(db_->query("SELECT 1 AS x FROM layouts WHERE user_id='u1'").empty());
}
