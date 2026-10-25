// 완료 기준 7 — 서버 프로세스 두 개(A primary · B standby): oplog 복제 · 로그인 응답의 노드 목록 ·
// A 종료 → B 승격(증인 확인) · 증인이 없으면 승격하지 않음.
#include <gtest/gtest.h>

#include <algorithm>

#include "server_env.h"

using namespace itest;

namespace {

constexpr const char* kSecret = "cluster-secret-1";
const httplib::Headers kSecretHeader{{"X-NVR-Cluster-Secret", kSecret}};

// 연결만 받는 TCP 리스너(증인). accept 하지 않아도 backlog 로 연결이 된다.
struct Witness {
  asio::io_context io;
  uint16_t port = nvr::test::allocatePort();
  asio::ip::tcp::acceptor acceptor{io, {asio::ip::make_address("127.0.0.1"), port}};
};

std::string tcpUrl(uint16_t port) { return "tcp://127.0.0.1:" + std::to_string(port); }
std::string httpsUrl(uint16_t port) { return "https://127.0.0.1:" + std::to_string(port); }

class Failover : public ::testing::Test {
 protected:
  // A 를 띄우고 그 kek.bin 을 B 에 복사한 뒤 B 를 띄운다. witness_alive 가 아니면 아무도 듣지 않는 포트를 증인으로 둔다.
  void startPair(bool witness_alive) {
    if (witness_alive) witness_ = std::make_unique<Witness>();
    const std::string witness = tcpUrl(witness_ ? witness_->port : nvr::test::allocatePort());
    const uint16_t pa = nvr::test::allocatePort(), pb = nvr::test::allocatePort();
    auto config = [&](const char* role, const char* node, uint16_t self, uint16_t peer) {
      // 피어 REST 도 HTTPS 다 — 서로의 인증서를 시험 인증서(tls.ca)로 검증한다.
      return json{{"api_port", self},
                  {"tls", {{"ca", nvr::test::utf8Path(testCert().cert)}}},
                  {"node", {{"id", node}, {"name", node}}},
                  {"cluster", {{"role", role}, {"peers", {httpsUrl(peer)}}, {"witness", witness}, {"secret", kSecret}}}};
    };
    a_ = std::make_unique<ServerProcess>(tmp_.path() / "a", config("primary", "node-a", pa, pb));
    b_ = std::make_unique<ServerProcess>(tmp_.path() / "b", config("standby", "node-b", pb, pa));
    ASSERT_NO_THROW(a_->start());
    fs::create_directories(b_->dataDir() / "keys");
    fs::copy_file(a_->dataDir() / "keys" / "kek.bin", b_->dataDir() / "keys" / "kek.bin");
    ASSERT_NO_THROW(b_->start());
    json resp;
    admin_a_ = a_->login("admin", kAdminPw, &resp);
    ASSERT_FALSE(admin_a_.empty()) << resp.dump() << "\n" << a_->output();
  }

  json heartbeat(ServerProcess& s) { return http(s.apiPort(), "GET", "/api/v1/cluster/heartbeat", {}, nullptr, kSecretHeader).body; }

  // admin 이 B 로 복제되어 B 에서 로그인할 수 있을 때까지(B 는 admin 을 따로 만들지 않는다)
  std::string waitAdminOnB() {
    std::string t;
    waitUntil([&] { return !(t = b_->login("admin", kAdminPw)).empty(); }, 20s);
    return t;
  }

  nvr::test::TempDir tmp_;
  std::unique_ptr<Witness> witness_;
  std::unique_ptr<ServerProcess> a_, b_;
  std::string admin_a_;
};

}  // namespace

TEST_F(Failover, ReplicatesToStandbyAndPromotesWhenWitnessIsVisible) {
  ASSERT_NO_FATAL_FAILURE(startPair(true));
  const uint16_t pa = a_->apiPort(), pb = b_->apiPort();

  // A 에 지역 · 카메라 · 사용자를 만든다.
  auto region = http(pa, "POST", "/api/v1/regions", admin_a_, {{"name", "본관동"}});
  ASSERT_EQ(region.status, 201) << region.body.dump();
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

  // 로그인 응답의 cluster.nodes 에 두 노드와 역할이 있다.
  json resp;
  ASSERT_TRUE(waitUntil(
      [&] {
        a_->login("admin", kAdminPw, &resp);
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
  EXPECT_EQ(heartbeat(*b_)["role"], "standby");
  EXPECT_EQ(heartbeat(*b_)["epoch"], 1);
  // Standby 는 쓰기를 받지 않는다.
  EXPECT_EQ(http(pb, "POST", "/api/v1/regions", admin_b, {{"name", "별관"}}).code(), "not_active");

  // A 를 죽이면 B 가 증인을 확인하고 epoch 2 로 승격한다.
  a_->kill();
  json hb;
  ASSERT_TRUE(waitUntil([&] { return (hb = heartbeat(*b_))["role"] == "active"; }, 30s)) << hb.dump();
  EXPECT_EQ(hb["epoch"], 2);
  auto health = http(pb, "GET", "/api/v1/system/health", admin_b);
  EXPECT_EQ(health.body["role"], "active");
  EXPECT_EQ(health.body["epoch"], 2);
  auto write = http(pb, "POST", "/api/v1/regions", admin_b, {{"name", "별관"}});
  EXPECT_EQ(write.status, 201) << write.body.dump();
}

TEST_F(Failover, StandbyDoesNotPromoteWithoutWitness) {
  ASSERT_NO_FATAL_FAILURE(startPair(false));
  const std::string admin_b = waitAdminOnB();
  ASSERT_FALSE(admin_b.empty()) << b_->output();
  ASSERT_TRUE(waitUntil([&] { return heartbeat(*b_)["epoch"] == 1; }, 10s));

  a_->kill();
  // 임대(5초) + 연속 실패(3회)를 넉넉히 넘겨도 Standby 로 남는다.
  const auto until = std::chrono::steady_clock::now() + 12s;
  while (std::chrono::steady_clock::now() < until) {
    ASSERT_EQ(heartbeat(*b_)["role"], "standby");
    std::this_thread::sleep_for(500ms);
  }
  EXPECT_EQ(heartbeat(*b_)["epoch"], 1);
  auto write = http(b_->apiPort(), "POST", "/api/v1/regions", admin_b, {{"name", "별관"}});
  EXPECT_EQ(write.status, 503);
  EXPECT_EQ(write.code(), "not_active");
}
