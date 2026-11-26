// PRD R7.10 — 서버 프로세스 셋(A · B 는 cluster.role=member, W 는 cluster.role=witness 인 nvr-server):
// 둘 다 standby 로 시작해 찬 시동으로 A 만 Active · oplog 복제 · 로그인 응답의 노드 목록 · A 종료 → B 가 증인 표로 승격 ·
// 증인이 없으면 승격하지 않음. 임대 · 하트비트는 설정으로 줄인다.
#include <gtest/gtest.h>

#include <sqlite3.h>

#include <algorithm>

#include "server_env.h"

using namespace itest;

namespace {

constexpr const char* kSecret = "cluster-secret-1";
const httplib::Headers kSecretHeader{{"X-NVR-Cluster-Secret", kSecret}};
constexpr int kLeaseMs = 3000, kGraceMs = 500;

std::string httpsUrl(uint16_t port) { return "https://127.0.0.1:" + std::to_string(port); }

// 시험용 시간 상수(운영 기본값 5초 · 1초 · 1초 · 10초)
json clusterTimes(json c) {
  c["lease_ms"] = kLeaseMs;
  c["heartbeat_ms"] = 300;
  c["grace_ms"] = kGraceMs;
  c["cold_start_wait_ms"] = 3000;
  return c;
}

class Failover : public ::testing::Test {
 protected:
  // 증인을 띄우고, A(priority 100)를 띄워 그 kek.bin 을 B 에 복사한 뒤 B 를 띄운다. A 가 찬 시동으로 Active 가 되어
  // admin 을 만들 때까지 기다린다.
  void startAll() {
    const uint16_t pw = nvr::test::allocatePort(), pa = nvr::test::allocatePort(), pb = nvr::test::allocatePort();
    w_ = std::make_unique<ServerProcess>(
        tmp_.path() / "w", json{{"api_port", pw}, {"cluster", clusterTimes({{"role", "witness"}, {"secret", kSecret}})}});
    auto config = [&](const char* node, uint16_t self, uint16_t peer, int priority) {
      // 피어 · 증인 REST 도 HTTPS 다 — 서로의 인증서를 시험 인증서(tls.ca)로 검증한다.
      return json{{"api_port", self},
                  {"tls", {{"ca", nvr::test::utf8Path(testCert().cert)}}},
                  {"node", {{"id", node}, {"name", node}}},
                  {"cluster", clusterTimes({{"role", "member"},
                                            {"priority", priority},
                                            {"peers", {httpsUrl(peer)}},
                                            {"witness", httpsUrl(pw)},
                                            {"secret", kSecret}})}};
    };
    a_ = std::make_unique<ServerProcess>(tmp_.path() / "a", config("node-a", pa, pb, 100));
    b_ = std::make_unique<ServerProcess>(tmp_.path() / "b", config("node-b", pb, pa, 0));
    ASSERT_NO_THROW(w_->start());
    ASSERT_NO_THROW(a_->start());
    // 시작은 언제나 standby 다 — priority 가 높아도 임대를 얻기 전에는 Active 가 아니다(R7.1).
    EXPECT_NE(heartbeat(*a_)["state"], "active");
    fs::create_directories(b_->dataDir() / "keys");
    fs::copy_file(a_->dataDir() / "keys" / "kek.bin", b_->dataDir() / "keys" / "kek.bin");
    ASSERT_NO_THROW(b_->start());
    json hb;
    ASSERT_TRUE(waitUntil([&] { return (hb = heartbeat(*a_))["state"] == "active"; }, 30s)) << hb.dump() << a_->output();
    EXPECT_EQ(hb["epoch"], 1);
    json resp;
    ASSERT_TRUE(waitUntil([&] { return !(admin_a_ = a_->login(kAdminUser, kAdminPw, &resp)).empty(); }, 30s))
        << resp.dump() << "\n" << a_->output();
  }

  json heartbeat(ServerProcess& s) { return http(s.apiPort(), "GET", "/api/v1/cluster/heartbeat", {}, nullptr, kSecretHeader).body; }

  // admin 이 B 로 복제되어 B 에서 로그인할 수 있을 때까지(B 는 admin 을 따로 만들지 않는다)
  std::string waitAdminOnB() {
    std::string t;
    waitUntil([&] { return !(t = b_->login(kAdminUser, kAdminPw)).empty(); }, 20s);
    return t;
  }

  nvr::test::TempDir tmp_;
  std::unique_ptr<ServerProcess> w_, a_, b_;
  std::string admin_a_;
};

}  // namespace

TEST_F(Failover, ReplicatesToStandbyAndPromotesWhenWitnessIsVisible) {
  ASSERT_NO_FATAL_FAILURE(startAll());
  const uint16_t pa = a_->apiPort(), pb = b_->apiPort();

  // A 에 지역 · 카메라 · 사용자를 만든다.
  auto region = http(pa, "POST", "/api/v1/regions", admin_a_, {{"name", "본관동"}});
  ASSERT_EQ(region.status, 201) << region.body.dump();
  // 카메라 등록 대상은 카메라 대역 안이어야 한다(R15)
  ASSERT_EQ(http(pa, "PUT", "/api/v1/system/camera-subnets", admin_a_, {{"subnets", nlohmann::json::array({"10.0.0.0/8"})}}).status, 200);
  auto camera = http(pa, "POST", "/api/v1/cameras", admin_a_,
                     {{"name", "정문"}, {"host", "10.0.0.1"}, {"region_id", region.body["id"]}, {"recording", {{"mode", "off"}}}});
  ASSERT_EQ(camera.status, 201) << camera.body.dump();
  const std::string kOperPw = "Oper1!pass";
  auto user = http(pa, "POST", "/api/v1/users", admin_a_,
                   {{"username", "oper1"}, {"password", kOperPw}, {"roles", {"role-operator"}}});
  ASSERT_EQ(user.status, 201) << user.body.dump();

  // B 로 복제된다 — 새 사용자로 B 에 로그인하고, 지역 · 카메라가 보인다.
  std::string oper_b;
  ASSERT_TRUE(waitUntil([&] { return !(oper_b = b_->login("oper1", kOperPw)).empty(); }, 20s)) << b_->output();
  const std::string admin_b = waitAdminOnB();
  ASSERT_FALSE(admin_b.empty());
  auto regions = http(pb, "GET", "/api/v1/regions", admin_b).body;
  ASSERT_TRUE(regions.is_array());
  EXPECT_TRUE(std::any_of(regions.begin(), regions.end(), [&](const json& r) { return r["id"] == region.body["id"]; }));
  auto cams = http(pb, "GET", "/api/v1/cameras", oper_b).body;
  ASSERT_EQ(cams.size(), 1u) << cams.dump();
  EXPECT_EQ(cams[0]["id"], camera.body["id"]);

  // 로그인 응답의 cluster.nodes 에 두 노드와 실행 상태가 있다.
  json resp;
  ASSERT_TRUE(waitUntil(
      [&] {
        a_->login(kAdminUser, kAdminPw, &resp);
        const json& nodes = resp["cluster"]["nodes"];
        if (!nodes.is_array() || nodes.size() != 2) return false;
        bool a = false, b = false;
        for (const auto& n : nodes) {
          a = a || (n["id"] == "node-a" && n["role"] == "active" && n["url"] == a_->url());
          b = b || (n["id"] == "node-b" && n["role"] == "standby" && n["url"] == b_->url());
        }
        return a && b;
      },
      10s))
      << resp.dump();
  EXPECT_EQ(heartbeat(*b_)["state"], "standby");
  EXPECT_EQ(heartbeat(*b_)["epoch"], 1);
  // Standby 는 쓰기를 받지 않는다.
  EXPECT_EQ(http(pb, "POST", "/api/v1/regions", admin_b, {{"name", "별관"}}).code(), "not_active");

  // A 를 죽이면 A 에게 한 약속이 끝난 뒤 B 가 자기 표 + 증인 표로 epoch 2 를 얻는다.
  a_->kill();
  json hb;
  ASSERT_TRUE(waitUntil([&] { return (hb = heartbeat(*b_))["state"] == "active"; }, 30s)) << hb.dump();
  EXPECT_EQ(hb["epoch"], 2);
  auto health = http(pb, "GET", "/api/v1/system/health", admin_b);
  EXPECT_EQ(health.body["role"], "active");
  EXPECT_EQ(health.body["epoch"], 2);
  auto write = http(pb, "POST", "/api/v1/regions", admin_b, {{"name", "별관"}});
  EXPECT_EQ(write.status, 201) << write.body.dump();
}

TEST_F(Failover, StandbyDoesNotPromoteWithoutWitness) {
  ASSERT_NO_FATAL_FAILURE(startAll());
  const std::string admin_b = waitAdminOnB();
  ASSERT_FALSE(admin_b.empty()) << b_->output();
  ASSERT_TRUE(waitUntil([&] { return heartbeat(*b_)["epoch"] == 1; }, 10s));

  w_->kill();
  a_->kill();
  // 임대(L + Δ)를 두 번 넘게 지켜봐도 Standby(또는 획득 시도 중)로 남는다 — 증인 표 없이는 epoch 가 오르지 않는다.
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds((kLeaseMs + kGraceMs) * 2);
  while (std::chrono::steady_clock::now() < until) {
    ASSERT_NE(heartbeat(*b_)["state"], "active");
    std::this_thread::sleep_for(200ms);
  }
  EXPECT_EQ(heartbeat(*b_)["epoch"], 1);
  auto write = http(b_->apiPort(), "POST", "/api/v1/regions", admin_b, {{"name", "별관"}});
  EXPECT_EQ(write.status, 503);
  EXPECT_EQ(write.code(), "not_active");
}

// 이중 장애 비상 수단(R7.2): 피어 · 증인이 모두 없어 standby 로 남은 노드를 `nvr-server cluster force-active` 로 강제
// 승격한다 — 로컬 nvr.db 에 epoch + 1 을 남기고, 다시 뜬 서버가 그 epoch 의 Active 가 되며 감사를 남긴다.
TEST_F(Failover, ForceActiveCommandPromotesLoneNode) {
  const uint16_t dead_peer = nvr::test::allocatePort(), dead_witness = nvr::test::allocatePort();
  ServerProcess a(tmp_.path() / "a",
                  json{{"tls", {{"ca", nvr::test::utf8Path(testCert().cert)}}},
                       {"node", {{"id", "node-a"}, {"name", "node-a"}}},
                       {"cluster", clusterTimes({{"role", "member"},
                                                 {"peers", {httpsUrl(dead_peer)}},
                                                 {"witness", httpsUrl(dead_witness)},
                                                 {"secret", kSecret}})}});
  ASSERT_NO_THROW(a.start());
  EXPECT_EQ(heartbeat(a)["state"], "standby");
  a.kill();

  const std::string config = nvr::test::utf8Path(tmp_.path() / "a" / "nvr-server.json");
  auto run = [&](std::vector<std::string> args) {
    args.insert(args.begin(), {"--config", config});
    // 로컬 관리 명령의 OS 관리자 확인을 시험에서만 통과시킨다(개발 판만 따른다).
    nvr::test::Process p(fs::path(NVR_SERVER_EXE), args, tmp_.path() / "force.out", {{"NVR_TEST_ASSUME_LOCAL_ADMIN", "1"}});
    return p.wait(60000);
  };
  EXPECT_EQ(run({"cluster", "force-active"}), 2);                      // 사유 없음
  EXPECT_EQ(run({"--reason", "사유만"}), 2);                            // force-active 없이 --reason
  EXPECT_EQ(run({"cluster", "force-active", "--reason", "B · 증인 동시 장애"}), 0);

  ASSERT_NO_THROW(a.start());
  json hb;
  ASSERT_TRUE(waitUntil([&] { return (hb = heartbeat(a))["state"] == "active"; }, 30s)) << hb.dump() << a.output();
  EXPECT_EQ(hb["epoch"], 1);
  std::string token;
  ASSERT_TRUE(waitUntil([&] { return !(token = a.login(kAdminUser, kAdminPw)).empty(); }, 30s)) << a.output();
  EXPECT_EQ(http(a.apiPort(), "POST", "/api/v1/regions", token, {{"name", "별관"}}).status, 201);
  // 서버가 강제 요청을 적용하며 남긴 줄(감사 행은 프로세스 안 시험이 본다)
  const auto lines = a.logLines();
  EXPECT_TRUE(std::any_of(lines.begin(), lines.end(), [](const json& l) {
    return l.value("event", "") == "cluster.force_active" && l.value("epoch", 0) == 1;
  }));
}

// 정확성 재리뷰 N2: 업그레이드 대역 채움(결정 P(2))은 settings(복제 테이블)를 쓰므로 Active 만 한다 — Standby 는 표시를 남겨
// 두고, Active 가 된 뒤에 한 번 한다.
TEST_F(Failover, UpgradeSubnetSeedRunsOnlyWhenActive) {
  const uint16_t dead_peer = nvr::test::allocatePort(), dead_witness = nvr::test::allocatePort();
  ServerProcess a(tmp_.path() / "a",
                  json{{"tls", {{"ca", nvr::test::utf8Path(testCert().cert)}}},
                       {"node", {{"id", "node-a"}, {"name", "node-a"}}},
                       {"cluster", clusterTimes({{"role", "member"},
                                                 {"peers", {httpsUrl(dead_peer)}},
                                                 {"witness", httpsUrl(dead_witness)},
                                                 {"secret", kSecret}})}});
  ASSERT_NO_THROW(a.start());
  a.kill();
  // 업그레이드 표시(마이그레이션 0303 이 남기는 것)를 서버 밖에서 넣는다 — upgrade_tasks 는 설정 MAC 보호 대상이 아니다.
  auto sql = [&](const std::string& q) {
    sqlite3* db = nullptr;
    EXPECT_EQ(sqlite3_open(nvr::test::utf8Path(a.dataDir() / "nvr.db").c_str(), &db), SQLITE_OK);
    sqlite3_busy_timeout(db, 10000);
    int rows = 0;
    EXPECT_EQ(sqlite3_exec(db, q.c_str(), [](void* n, int, char**, char**) { ++*static_cast<int*>(n); return 0; }, &rows,
                           nullptr),
              SQLITE_OK)
        << sqlite3_errmsg(db);
    sqlite3_close(db);
    return rows;
  };
  sql("INSERT INTO upgrade_tasks(name) VALUES('camera_subnets_seed')");
  auto seeded = [&] {
    const auto lines = a.logLines();
    return std::any_of(lines.begin(), lines.end(),
                       [](const json& l) { return l.value("event", "") == "camera_subnets.upgrade_seed"; });
  };

  ASSERT_NO_THROW(a.start());  // Standby — 채우지 않는다
  std::this_thread::sleep_for(std::chrono::milliseconds(kLeaseMs + kGraceMs));
  EXPECT_NE(heartbeat(a)["state"], "active");  // standby 또는 획득 시도 중(candidate)
  EXPECT_FALSE(seeded());
  a.kill();
  EXPECT_EQ(sql("SELECT name FROM upgrade_tasks WHERE name = 'camera_subnets_seed'"), 1);

  const std::string config = nvr::test::utf8Path(tmp_.path() / "a" / "nvr-server.json");
  nvr::test::Process p(fs::path(NVR_SERVER_EXE),
                       {"--config", config, "cluster", "force-active", "--reason", "시험"}, tmp_.path() / "force.out",
                       {{"NVR_TEST_ASSUME_LOCAL_ADMIN", "1"}});  // 로컬 관리 명령(개발 판만 따른다, 배정 8 R3)
  ASSERT_EQ(p.wait(60000), 0);
  ASSERT_NO_THROW(a.start());
  ASSERT_TRUE(waitUntil([&] { return heartbeat(a)["state"] == "active"; }, 30s)) << a.output();
  ASSERT_TRUE(waitUntil(seeded, 10s)) << a.output();
  a.kill();
  EXPECT_EQ(sql("SELECT name FROM upgrade_tasks WHERE name = 'camera_subnets_seed'"), 0);
}
