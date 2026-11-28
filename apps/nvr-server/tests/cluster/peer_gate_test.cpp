// 노드 간 리스너(7444)의 피어 문 한 곳(Q51 · R17.4 · Q17): 인증서 없는 연결(조인 토큰이 살아 있어 TLS 가 받은 것)은
// 문에 적은 등록 경로 하나만 통과하고, 나머지 라우트는 라우트가 requirePeer 를 하든 안 하든 403 이다. 인증서를 낸 연결은 그대로.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <memory>

#include <httplib.h>

#include "api/api_server.h"
#include "auth/auth.h"
#include "db/database.h"
#include "peer_test_util.h"
#include "support/test_support.h"

using namespace nvr::server;

namespace {

constexpr const char* kJoin = "/api/v1/cluster/join";

class PeerGateTest : public ::testing::Test {
 protected:
  void SetUp() override {
    peertest::ignoreSigpipe();
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth_ = std::make_unique<auth::AuthService>(*db_, auth::AuthOptions{1000});
    auto c = nvr::tls::testing::loadConfig(pki_.pki.nodes.at("node-a"), pki_.pki.ca_cert);
    c.mtls = true;
    c.allowed_node_ids = {"node-b"};
    c.enroll_open = [this] { return open_.load(); };
    api_ = std::make_unique<api::ApiServer>(*auth_, nvr::tls::TlsProvider::create(c));
    api_->requirePeerCert({std::string("POST ") + kJoin});
    // 라우트가 스스로 노드를 보지 않는 것(빠뜨린 것)도 문이 막아야 한다.
    api_->publicRoute("GET", "/api/v1/cluster/heartbeat", [](const httplib::Request&, httplib::Response& res) {
      res.set_content("{}", "application/json");
    });
    api_->publicRoute("POST", "/api/v1/cluster/oplog", [](const httplib::Request&, httplib::Response& res) {
      res.set_content("{}", "application/json");
    });
    api_->publicRoute("POST", kJoin, [](const httplib::Request&, httplib::Response& res) {
      res.set_content("{\"joined\":true}", "application/json");
    });
    port_ = nvr::test::allocatePort();
    ASSERT_TRUE(api_->start("127.0.0.1", port_));
  }
  void TearDown() override {
    if (api_) api_->stop();
  }

  // 클라이언트 인증서 없이 거는 쪽(합류 노드 — 서버 확인은 토큰 안 CA 지문으로 따로 한다, 여기서는 안 본다).
  int certless(const std::string& method, const std::string& path) {
    httplib::SSLClient cli("127.0.0.1", port_);
    cli.enable_server_certificate_verification(false);
    cli.set_connection_timeout(5, 0);
    cli.set_read_timeout(10, 0);
    auto r = method == "GET" ? cli.Get(path) : cli.Post(path, "{}", "application/json");
    return r ? r->status : 0;  // 0 = TLS 에서 끊김
  }

  nvr::test::TempDir dir_;
  peertest::Pki pki_{dir_.path() / "pki", {"node-a", "node-b"}};
  std::atomic<bool> open_{false};
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<api::ApiServer> api_;
  uint16_t port_ = 0;
};

TEST_F(PeerGateTest, CertlessConnectionReachesOnlyTheEnrollRoute) {
  EXPECT_EQ(certless("POST", kJoin), 0) << "토큰 없음 — TLS 에서 끊김";
  open_ = true;
  EXPECT_EQ(certless("POST", kJoin), 200);
  EXPECT_EQ(certless("GET", "/api/v1/cluster/heartbeat"), 403);
  EXPECT_EQ(certless("POST", "/api/v1/cluster/oplog"), 403);
  EXPECT_EQ(certless("GET", kJoin), 403) << "등록 경로도 적은 메서드만";
  EXPECT_EQ(certless("GET", "/api/v1/nope"), 403) << "없는 경로도 404 가 아니라 403(경로 목록을 내주지 않음)";
  open_ = false;
  EXPECT_EQ(certless("POST", kJoin), 0) << "토큰이 닫힌 뒤";
}

TEST_F(PeerGateTest, NodeCertificateConnectionIsUnchanged) {
  open_ = true;
  auto as = pki_.tls("node-b");
  EXPECT_EQ(peertest::peerCall(as, port_, "node-a", "GET", "/api/v1/cluster/heartbeat").status, 200);
  EXPECT_EQ(peertest::peerCall(as, port_, "node-a", "POST", "/api/v1/cluster/oplog", "{}").status, 200);
}

}  // namespace
