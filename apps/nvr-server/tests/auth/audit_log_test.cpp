#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>
#include <sqlite3.h>

#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "auth/audit_log.h"
#include "nvrcore/encoding.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

constexpr int64_t kStartUs = 1'790'000'000'000'000;  // 고정 시각(UTC 자정과 멀다)
constexpr int64_t kDayUs = 86'400'000'000;

// 이중화 피어처럼 받은 체크포인트를 들고 있는 곳
struct HoldingSink : auth::IAuditCheckpointSink {
  std::vector<auth::AuditCheckpoint> got;
  bool fail = false;
  bool send(const auth::AuditCheckpoint& cp, std::string* error) override {
    if (fail) {
      *error = "peer_unreachable";
      return false;
    }
    got.push_back(cp);
    return true;
  }
  std::optional<auth::AuditCheckpoint> latest() override {
    if (got.empty()) return std::nullopt;
    return got.back();
  }
};

class AuditLogTest : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_EQ(kc_init(), KC_OK); }

  std::unique_ptr<auth::AuditLog> open() { return open(base()); }
  std::unique_ptr<auth::AuditLog> open(auth::AuditOptions o) {
    return auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x42), std::move(o));
  }
  auth::AuditOptions base() {
    auth::AuditOptions o;
    o.node_id = "node-a";
    o.background = false;
    o.now_us = [this] { return clock_.load(); };
    return o;
  }
  // 감사 로그 밖에서 audit.db 를 고친다(공격자 · 사고 흉내).
  void tamper(const std::string& sql) {
    sqlite3* db = nullptr;
    ASSERT_EQ(sqlite3_open((dir_.path() / "audit.db").string().c_str(), &db), SQLITE_OK);
    ASSERT_EQ(sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr), SQLITE_OK) << sqlite3_errmsg(db);
    sqlite3_close(db);
  }
  static auth::AuditEvent ev(const std::string& action, const std::string& target = "cam-1") {
    auth::AuditEvent e;
    e.action = action;
    e.user_id = "u-kim";
    e.username = "kim";
    e.ip = "10.0.0.5";
    e.target = target;
    return e;
  }

  nvr::test::TempDir dir_;
  std::atomic<int64_t> clock_{kStartUs};
};

TEST_F(AuditLogTest, WritesCatalogRowsWithCategoryAndVerifiableChain) {
  auto log = open();
  auto upd = ev("camera.update");
  upd.detail = {{"name", {{"from", "a"}, {"to", "b"}}}};
  ASSERT_TRUE(log->write(ev("auth.login", "u-kim")));
  ASSERT_TRUE(log->write(upd));
  auto denied = ev("user.create");
  denied.result = "denied";
  denied.reason = "grant_exceeds_actor";
  ASSERT_TRUE(log->write(denied));

  auto rows = log->list({});
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_EQ(rows[0]["seq"], 3);
  EXPECT_EQ(rows[0]["category"], "perm");
  EXPECT_EQ(rows[0]["result"], "denied");
  EXPECT_EQ(rows[1]["category"], "config");
  EXPECT_EQ(rows[1]["detail"]["name"]["to"], "b");
  EXPECT_EQ(rows[2]["category"], "auth");
  EXPECT_EQ(rows[2]["node_id"], "node-a");
  EXPECT_EQ(rows[2]["chain"].get<std::string>().size(), 64u);

  auth::AuditQuery q;
  q.result = "denied";
  EXPECT_EQ(log->list(q).size(), 1u);
  q = {};
  q.category = "config";
  q.target = "cam-1";
  EXPECT_EQ(log->list(q).size(), 1u);

  auto v = log->verify();
  EXPECT_TRUE(v["ok"]);
  EXPECT_FALSE(v["empty"]);
  EXPECT_EQ(v["rows"], 3);
  EXPECT_EQ(v["first_seq"], 1);
  EXPECT_EQ(v["last_seq"], 3);

  // 시스템 작업은 username='system'
  ASSERT_TRUE(log->write(auth::AuditEvent{"rec.delete", "", "", "", "", "cam-1/20261024", "ok", "retention", nullptr}));
  EXPECT_EQ(log->list({})[0]["username"], "system");
  EXPECT_EQ(log->list({})[0]["category"], "retention");
}

TEST_F(AuditLogTest, GenesisBindsTheChainToNodeId) {
  {
    auto log = open();
    ASSERT_TRUE(log->write(ev("auth.login")));
    EXPECT_TRUE(log->verifyChain());
  }
  auto o = base();
  o.node_id = "node-b";
  auto other = open(std::move(o));
  auto v = other->verify();
  EXPECT_FALSE(v["ok"]);
  EXPECT_EQ(v["first_bad_seq"], 1);
}

TEST_F(AuditLogTest, FirstRowDeletionAndMiddleEditsBreakTheChain) {
  auto log = open();
  for (int i = 0; i < 4; ++i) ASSERT_TRUE(log->write(ev("camera.update", "cam-" + std::to_string(i))));
  ASSERT_TRUE(log->verifyChain());

  tamper("UPDATE audit SET target='other' WHERE seq=3");
  auto v = log->verify();
  EXPECT_FALSE(v["ok"]);
  EXPECT_EQ(v["first_bad_seq"], 3);

  tamper("DELETE FROM audit WHERE seq>=3");
  ASSERT_TRUE(log->verifyChain());
  tamper("DELETE FROM audit WHERE seq=1");
  v = log->verify();
  EXPECT_FALSE(v["ok"]);
  EXPECT_EQ(v["first_bad_seq"], 2);
}

TEST_F(AuditLogTest, MiddleDeletionIsASeqGap) {
  auto log = open();
  for (int i = 0; i < 5; ++i) ASSERT_TRUE(log->write(ev("camera.update")));
  tamper("DELETE FROM audit WHERE seq=3");
  auto v = log->verify();
  EXPECT_FALSE(v["ok"]);
  EXPECT_EQ(v["first_bad_seq"], 4);
  // 범위 검증
  EXPECT_TRUE(log->verify(1, 2)["ok"]);
  EXPECT_FALSE(log->verify(4, 5)["ok"]);
}

TEST_F(AuditLogTest, CheckpointEveryNRowsCoversItsOwnRowAndGoesToSinks) {
  auto o = base();
  o.checkpoint_rows = 5;
  auto log = open(std::move(o));
  auto peer = std::make_shared<HoldingSink>();
  log->setCheckpointSink("peer", peer);
  for (int i = 0; i < 4; ++i) ASSERT_TRUE(log->write(ev("camera.update")));
  EXPECT_TRUE(peer->got.empty());
  ASSERT_TRUE(log->write(ev("camera.update")));  // 5번째 행
  ASSERT_EQ(peer->got.size(), 1u);
  const auto cp = peer->got[0];
  EXPECT_EQ(cp.node_id, "node-a");
  EXPECT_EQ(cp.seq, 6);  // audit.checkpoint 행 자신
  EXPECT_EQ(cp.rows, 6);
  auto rows = log->list({});
  EXPECT_EQ(rows[0]["action"], "audit.checkpoint");
  EXPECT_EQ(rows[0]["target"], "6");
  EXPECT_EQ(rows[0]["chain"], nvr::hexEncode(cp.chain_head));
  ASSERT_TRUE(log->latestCheckpoint());
  EXPECT_EQ(log->latestCheckpoint()->seq, 6);

  auto v = log->verify();
  EXPECT_TRUE(v["ok"]);
  EXPECT_EQ(v["anchor"]["seq"], 6);
  EXPECT_EQ(v["anchor"]["source"], "peer");
  EXPECT_TRUE(v["anchor"]["ok"]);

  // 보내지 못하면 audit.checkpoint(failed)
  peer->fail = true;
  for (int i = 0; i < 5; ++i) ASSERT_TRUE(log->write(ev("camera.update")));
  rows = log->list({});
  EXPECT_EQ(rows[0]["action"], "audit.checkpoint");
  EXPECT_EQ(rows[0]["result"], "failed");
  EXPECT_EQ(rows[0]["reason"], "peer_unreachable");
}

TEST_F(AuditLogTest, CheckpointAfterIntervalWhenThereAreNewRows) {
  auto log = open();
  auto peer = std::make_shared<HoldingSink>();
  log->setCheckpointSink("peer", peer);
  ASSERT_TRUE(log->write(ev("camera.update")));
  log->tick();
  EXPECT_TRUE(peer->got.empty());
  clock_ += 600'000'000;
  log->tick();
  ASSERT_EQ(peer->got.size(), 1u);
  // 새 행이 없으면 더 만들지 않는다.
  clock_ += 600'000'000;
  log->tick();
  EXPECT_EQ(peer->got.size(), 1u);
}

TEST_F(AuditLogTest, TailDeletionIsCaughtOnlyByTheExternalCheckpoint) {
  auto log = open();
  auto peer = std::make_shared<HoldingSink>();
  log->setCheckpointSink("peer", peer);
  for (int i = 0; i < 3; ++i) ASSERT_TRUE(log->write(ev("camera.update")));
  ASSERT_TRUE(log->checkpoint());
  ASSERT_TRUE(log->verify()["anchor"]["ok"]);

  // 끝 1행 삭제(체크포인트 행 자신) — 체인은 맞지만 체크포인트와 맞지 않는다. 로컬 체크포인트 표도 함께 지운다.
  tamper("DELETE FROM audit WHERE seq=(SELECT MAX(seq) FROM audit); DELETE FROM audit_checkpoints");
  auto v = log->verify();
  EXPECT_TRUE(v["ok"]);
  EXPECT_FALSE(v["anchor"]["ok"]);
  EXPECT_EQ(v["anchor"]["source"], "peer");
}

TEST_F(AuditLogTest, FullDeletionIsEmptyButFailsTheAnchor) {
  auto log = open();
  auto peer = std::make_shared<HoldingSink>();
  log->setCheckpointSink("peer", peer);
  for (int i = 0; i < 3; ++i) ASSERT_TRUE(log->write(ev("camera.update")));
  ASSERT_TRUE(log->checkpoint());
  tamper("DELETE FROM audit; DELETE FROM audit_checkpoints");
  auto v = log->verify();
  EXPECT_TRUE(v["empty"]);
  EXPECT_EQ(v["rows"], 0);
  EXPECT_FALSE(v["anchor"]["ok"]);
}

TEST_F(AuditLogTest, NewRowsAfterTailDeletionStillFailTheAnchor) {
  auto peer = std::make_shared<HoldingSink>();
  {
    auto log = open();
    log->setCheckpointSink("peer", peer);
    for (int i = 0; i < 3; ++i) ASSERT_TRUE(log->write(ev("camera.update")));
    ASSERT_TRUE(log->checkpoint());
  }
  // 멈춘 동안 끝을 지우고 로컬 체크포인트도 지운 뒤 다시 열어 새 행을 쓴다.
  tamper("DELETE FROM audit WHERE seq>=3; DELETE FROM audit_checkpoints");
  auto log = open();
  log->setCheckpointSink("peer", peer);
  ASSERT_TRUE(log->write(ev("auth.login")));
  ASSERT_TRUE(log->write(ev("auth.login")));
  auto v = log->verify();
  EXPECT_FALSE(v["anchor"]["ok"]);
}

TEST_F(AuditLogTest, NoAnchorWithoutAnyCheckpointAndLocalFallback) {
  auto log = open();
  ASSERT_TRUE(log->write(ev("camera.update")));
  EXPECT_TRUE(log->verify()["anchor"].is_null());
  ASSERT_TRUE(log->checkpoint());
  auto v = log->verify();
  EXPECT_EQ(v["anchor"]["source"], "local");
  EXPECT_TRUE(v["anchor"]["ok"]);
  auto empty = auth::AuditLog::open(dir_.path() / "empty.db", std::vector<uint8_t>(32, 1), base());
  auto e = empty->verify();
  EXPECT_TRUE(e["empty"]);
  EXPECT_TRUE(e["ok"]);
}

TEST_F(AuditLogTest, CapacityListenerAt70And90AndFullUsesReservedArea) {
  auto o = base();
  o.max_bytes = 256 << 10;
  auto log = open(std::move(o));
  std::vector<std::string> levels;
  log->setCapacityListener([&](const auth::AuditCapacity& c) { levels.push_back(c.level); });
  auto big = ev("camera.update");
  big.detail = {{"blob", std::string(2000, 'x')}};
  for (int i = 0; i < 500 && !log->auditFull(); ++i) ASSERT_TRUE(log->write(big));
  ASSERT_TRUE(log->auditFull());
  EXPECT_EQ(levels, (std::vector<std::string>{"warn", "critical", "full"}));
  EXPECT_EQ(log->capacity().level, "full");
  EXPECT_GE(log->capacity().used_pct, 100);

  auth::AuditQuery q;
  q.action = "audit.capacity";
  auto cap_rows = log->list(q);
  ASSERT_EQ(cap_rows.size(), 2u);
  EXPECT_EQ(cap_rows[0]["reason"], "90");
  EXPECT_EQ(cap_rows[1]["reason"], "70");
  q.action = "audit.full";
  EXPECT_EQ(log->list(q).size(), 1u);

  // 가득 차면 설정 변경은 받지 않고 로그인 · 라이브 시청 · 보안 이벤트는 예약 영역에 쓴다.
  EXPECT_FALSE(log->write(big));
  EXPECT_TRUE(log->write(ev("auth.login")));
  EXPECT_TRUE(log->write(ev("live.view")));
  EXPECT_TRUE(log->write(ev("tls.renew")));
  // 예약 영역까지 차면 그것도 받지 않는다(덮어쓰지 않는다).
  auto big_login = ev("auth.login");
  big_login.detail = big.detail;
  for (int i = 0; i < 100 && log->write(big_login); ++i) {
  }
  EXPECT_FALSE(log->write(big_login));
  EXPECT_TRUE(log->verifyChain());
}

TEST_F(AuditLogTest, AccessDeniedIsBundledPerUserAndTargetFor60Seconds) {
  auto log = open();
  for (int i = 0; i < 3; ++i) log->denied("u-kim", "kim", "10.0.0.5", "GET /api/v1/audit", "forbidden");
  log->denied("u-kim", "kim", "10.0.0.5", "GET /api/v1/users", "forbidden");
  auth::AuditQuery q;
  q.action = "access.denied";
  auto rows = log->list(q);
  ASSERT_EQ(rows.size(), 2u);
  EXPECT_EQ(rows[1]["target"], "GET /api/v1/audit");
  EXPECT_EQ(rows[1]["result"], "denied");
  EXPECT_EQ(rows[1]["reason"], "forbidden");
  EXPECT_EQ(rows[1]["category"], "view");
  EXPECT_EQ(rows[1]["detail"]["count"], 1);

  clock_ += 61'000'000;
  log->tick();
  rows = log->list(q);
  ASSERT_EQ(rows.size(), 3u);
  EXPECT_EQ(rows[0]["target"], "GET /api/v1/audit");
  EXPECT_EQ(rows[0]["detail"]["count"], 2);
  // 창이 끝나면 다음 거부는 다시 바로 남는다.
  log->denied("u-kim", "kim", "10.0.0.5", "GET /api/v1/audit", "forbidden");
  EXPECT_EQ(log->list(q).size(), 4u);
}

TEST_F(AuditLogTest, PurgeRemovesOnlyExpiredPrefixCoveredBySentCheckpoint) {
  auto log = open();
  auto peer = std::make_shared<HoldingSink>();
  log->setCheckpointSink("peer", peer);
  auto perm = ev("user.roles");
  ASSERT_TRUE(log->write(ev("camera.update")));
  ASSERT_TRUE(log->write(ev("camera.update")));
  ASSERT_TRUE(log->checkpoint());  // seq 3
  ASSERT_TRUE(log->write(perm));   // seq 4 — 권한 분류(1,095일)
  ASSERT_TRUE(log->write(ev("camera.update")));
  ASSERT_TRUE(log->checkpoint());  // seq 6

  clock_ += 731 * kDayUs;
  EXPECT_EQ(log->purge(), 3);  // 1..3 만 — 4 는 아직 보관해야 해서 그 앞 체크포인트까지
  auto rows = log->list({});
  EXPECT_EQ(rows[0]["action"], "audit.purge");
  EXPECT_EQ(rows[0]["target"], "1-3");
  auto v = log->verify();
  EXPECT_TRUE(v["ok"]);
  EXPECT_EQ(v["first_seq"], 4);
  EXPECT_TRUE(v["anchor"]["ok"]);

  clock_ += 400 * kDayUs;
  EXPECT_EQ(log->purge(), 3);  // 4..6
  v = log->verify();
  EXPECT_TRUE(v["ok"]);
  EXPECT_EQ(v["first_seq"], 7);
  // 앞쪽을 모두 정리하고 다시 열어도 seq 와 체인이 이어진다.
  log.reset();
  log = open();
  ASSERT_TRUE(log->write(ev("auth.login")));
  EXPECT_TRUE(log->verifyChain());
  EXPECT_EQ(log->list({})[0]["seq"], 9);
}

TEST_F(AuditLogTest, PurgeKeepsRowsWithoutExternalCheckpoint) {
  auto log = open();
  ASSERT_TRUE(log->write(ev("camera.update")));
  ASSERT_TRUE(log->checkpoint());  // 싱크가 없어 노드 밖으로 나가지 않았다
  clock_ += 800 * kDayUs;
  EXPECT_EQ(log->purge(), 0);
}

TEST_F(AuditLogTest, InspectionsAreStored) {
  auto log = open();
  auto row = log->addInspection("auditor1", kStartUs - kDayUs, kStartUs, "all", "이상 없음", "-");
  EXPECT_FALSE(row["id"].get<std::string>().empty());
  auto list = log->inspections(10);
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0]["inspector"], "auditor1");
  EXPECT_EQ(list[0]["result"], "이상 없음");
}

TEST_F(AuditLogTest, ExportCsvIsOldestFirstWithQuotedFields) {
  auto log = open();
  auto e = ev("camera.update", "a,b");
  e.detail = {{"k", "v"}};
  ASSERT_TRUE(log->write(ev("auth.login")));
  ASSERT_TRUE(log->write(e));
  int64_t rows = 0;
  const auto csv = log->exportCsv({}, &rows);
  EXPECT_EQ(rows, 2);
  EXPECT_EQ(csv.rfind("seq,node_id,epoch,ts_us,", 0), 0u);
  const auto first = csv.find("\r\n1,");
  const auto second = csv.find("\r\n2,");
  ASSERT_NE(first, std::string::npos);
  EXPECT_LT(first, second);
  EXPECT_NE(csv.find("\"a,b\""), std::string::npos);
  EXPECT_NE(csv.find("\"{\"\"k\"\":\"\"v\"\"}\""), std::string::npos);
}

TEST(AuditSyslogTest, FrameIsOctetCountedRfc5424) {
  auth::AuditCheckpoint cp{"node-a", 7, 7, kStartUs, std::vector<uint8_t>(32, 0xab)};
  const auto f = auth::SyslogCheckpointSink::frame("nvr1", cp);
  const auto sp = f.find(' ');
  ASSERT_NE(sp, std::string::npos);
  const std::string msg = f.substr(sp + 1);
  EXPECT_EQ(std::to_string(msg.size()), f.substr(0, sp));
  EXPECT_EQ(msg.rfind("<109>1 ", 0), 0u);
  EXPECT_NE(msg.find(" nvr1 nvr-server - audit.checkpoint - {"), std::string::npos);
  auto body = json::parse(msg.substr(msg.find('{')));
  EXPECT_EQ(body.get<auth::AuditCheckpoint>().chain_head, cp.chain_head);
  EXPECT_EQ(body["seq"], 7);

  std::string sent;
  auth::SyslogCheckpointSink sink("nvr1", [&](const std::string& frame, std::string*) {
    sent = frame;
    return true;
  });
  std::string err;
  EXPECT_TRUE(sink.send(cp, &err));
  EXPECT_EQ(sent, f);
}

TEST(AuditCategoryTest, CatalogCategories) {
  EXPECT_EQ(auth::auditCategoryOf("auth.login"), "auth");
  EXPECT_EQ(auth::auditCategoryOf("session.timeout"), "auth");
  EXPECT_EQ(auth::auditCategoryOf("perm.denied"), "perm");
  EXPECT_EQ(auth::auditCategoryOf("camera.move"), "perm");
  EXPECT_EQ(auth::auditCategoryOf("camera.update"), "config");
  EXPECT_EQ(auth::auditCategoryOf("access.denied"), "view");
  EXPECT_EQ(auth::auditCategoryOf("export.create"), "export");
  EXPECT_EQ(auth::auditCategoryOf("rec.delete"), "retention");
  EXPECT_EQ(auth::auditCategoryOf("crypto.shred"), "retention");
  EXPECT_EQ(auth::auditCategoryOf("crypto.kek_rotate"), "security");
  EXPECT_EQ(auth::auditCategoryOf("storage.volume_failed"), "retention");
  EXPECT_EQ(auth::auditCategoryOf("storage.volume_add"), "config");
  EXPECT_EQ(auth::auditCategoryOf("audit.full"), "security");
  EXPECT_EQ(auth::auditCategoryOf("audit.view"), "audit");
  EXPECT_EQ(auth::auditCategoryOf("cluster.failover"), "config");
}

}  // namespace

// 여러 프로세스(서버 · 로컬 명령)가 같은 audit.db 에 쓴다 — 쓰기마다 잠금 안에서 꼬리를 다시 읽어 한 체인으로 잇는다(U-015 ⓐ0).
// 전에는 열 때 읽은 꼬리를 메모리에 두어 두 번째 쓰기가 seq 를 겹쳐(PRIMARY KEY 오류) 실패하거나 체인이 갈라졌다.
TEST_F(AuditLogTest, TwoWritersKeepOneChain) {
  auto a = open();
  auto b = open();
  for (int i = 0; i < 10; ++i) {
    ASSERT_TRUE(a->write(ev("camera.update", "a-" + std::to_string(i))));
    ASSERT_TRUE(b->write(ev("camera.update", "b-" + std::to_string(i))));
  }
  const auto rows = a->list({});
  ASSERT_EQ(rows.size(), 20u);
  for (size_t i = 0; i < rows.size(); ++i) EXPECT_EQ(rows[i]["seq"], 20 - static_cast<int>(i));  // 새것부터 · 빈틈 없음
  EXPECT_TRUE(a->verify(0, 0)["ok"].get<bool>()) << a->verify(0, 0).dump();
  EXPECT_TRUE(b->verify(0, 0)["ok"].get<bool>());
  // 다른 쪽이 쓴 뒤의 체크포인트도 그 꼬리를 덮는다.
  ASSERT_TRUE(b->checkpoint());
  ASSERT_TRUE(a->write(ev("camera.update", "after")));
  EXPECT_EQ(a->list({})[0]["seq"], 22);
  EXPECT_TRUE(a->verify(0, 0)["ok"].get<bool>());
}
