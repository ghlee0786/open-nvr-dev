// 합류(J2): 첫 노드를 다시 시작하지 않고 받을 노드를 늘린다(ClusterService::allowPeer) — 늘리기 전에는 TLS 에서 거절,
// 늘린 뒤에는 같은 리스너가 그 노드의 노드 간 요청을 받는다. 다시 시작하면 설정 파일 값(cluster.peers · peer_ids)으로 정해진다.
// 노드 간 공급자 하나를 받는 쪽(peer_api) · 거는 쪽(cfg.tls)이 함께 쓴다 — nvr-server 와 같은 모양.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <memory>

#include "api/api_server.h"
#include "auth/auth.h"
#include "cluster/cluster_service.h"
#include "db/database.h"
#include "peer_test_util.h"
#include "support/test_support.h"

using namespace nvr::server;

namespace {

class AllowPeerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    peertest::ignoreSigpipe();
    ASSERT_EQ(kc_init(), KC_OK);
    peer_port_ = nvr::test::allocatePort();
    dead_ = "https://127.0.0.1:" + std::to_string(nvr::test::allocatePort());  // 띄우지 않는 상대(하트비트는 실패해도 됨)
  }
  void TearDown() override { down(); }

  // 설정 파일의 cluster.peers(= peer_ids)로 띄운다 — 시작 하지 않아도 노드 간 라우트는 생성자가 건다.
  void up(const std::vector<std::string>& peer_ids) {
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth_ = std::make_unique<auth::AuthService>(*db_, auth::AuthOptions{1000});
    auto c = nvr::tls::testing::loadConfig(pki_.pki.nodes.at("node-a"), pki_.pki.ca_cert);
    c.mtls = true;
    c.allowed_node_ids = peer_ids;
    const cluster::PeerTls tls{nvr::tls::TlsProvider::create(c), c.ca_pem};
    api_ = std::make_unique<api::ApiServer>(*auth_, tls.provider);  // 사용자 리스너 자리(열지 않음)
    peer_api_ = std::make_unique<api::ApiServer>(*auth_, tls.provider);
    cluster::ClusterConfig cfg;
    cfg.role = "member";
    cfg.node_id = "node-a";
    cfg.node_name = "node-a";
    cfg.tls = tls;
    for (const auto& id : peer_ids) cfg.peers.push_back({id, dead_});
    svc_ = std::make_unique<cluster::ClusterService>(*db_, *api_, peer_api_.get(), cfg);
    ASSERT_TRUE(peer_api_->start("127.0.0.1", peer_port_));
  }
  void down() {
    if (peer_api_) peer_api_->stop();
    svc_.reset();
    peer_api_.reset();
    api_.reset();
    auth_.reset();
    db_.reset();
  }
  int heartbeatFrom(const std::string& id) {
    return peertest::peerCall(pki_.tls(id), peer_port_, "node-a", "GET", "/api/v1/cluster/heartbeat").status;
  }

  nvr::test::TempDir dir_;
  peertest::Pki pki_{dir_.path() / "pki", {"node-a", "node-b", "node-x"}};
  uint16_t peer_port_ = 0;
  std::string dead_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<api::ApiServer> api_, peer_api_;
  std::unique_ptr<cluster::ClusterService> svc_;
};

TEST_F(AllowPeerTest, AllowedPeerIsAcceptedWithoutRestartAndConfigKeepsItAfterRestart) {
  ASSERT_NO_FATAL_FAILURE(up({"node-b"}));
  EXPECT_EQ(heartbeatFrom("node-b"), 200);
  EXPECT_EQ(heartbeatFrom("node-x"), 0) << "늘리기 전 — TLS 에서 거절";
  svc_->allowPeer("node-x");
  EXPECT_EQ(heartbeatFrom("node-x"), 200) << "늘린 뒤 — 다시 시작 없이 TLS · 라우트 둘 다";
  EXPECT_EQ(heartbeatFrom("node-b"), 200);
  EXPECT_EQ(svc_->peerIds(), (std::vector<std::string>{"node-b", "node-x"}));

  // 다시 시작: 합류 처리기가 설정 파일 cluster.peers 에 남긴 값으로 띄운다.
  down();
  ASSERT_NO_FATAL_FAILURE(up({"node-b", "node-x"}));
  EXPECT_EQ(heartbeatFrom("node-x"), 200) << "다시 시작한 뒤 설정 값으로";
  EXPECT_EQ(heartbeatFrom("node-b"), 200);
}

}  // namespace
