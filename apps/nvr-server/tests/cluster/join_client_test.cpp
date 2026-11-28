// 합류 쪽(J3 · PRD R17.4 예외 ④ · Q51 「가」): 합류 노드는 아직 클러스터 CA 가 없으므로 첫 노드를 토큰 안 지문으로 고정
// 확인한다 — TLS 핸드셰이크 직후 서버 끝 인증서 지문이 node_fp 와 같을 때만 요청(토큰 비밀 포함)을 보내고, 응답의 CA 지문이
// ca_fp 와 같을 때만 노드 인증서 · CA 를 저장한다. --probe-peer 는 고정 확인만 하고 토큰을 쓰지 않는다. 체인 검증을 끄는
// TlsConfig(verify_peer=false)는 이 길과 카메라 지문 고정(R15)에만 있다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <fstream>
#include <memory>
#include <regex>
#include <set>
#include <thread>

#include <httplib.h>

#include "api/api_server.h"
#include "auth/auth.h"
#include "cluster/join_token.h"
#include "db/database.h"
#include "nvrcore/encoding.h"
#include "nvrtls/cert_store.h"
#include "peer_test_util.h"
#include "support/test_support.h"

using namespace nvr::server;
namespace fs = std::filesystem;
using nlohmann::json;

namespace {

struct NoWrap : nvr::tls::IKeyWrap {
  std::vector<uint8_t> wrap(std::span<const uint8_t> p) override { return {p.begin(), p.end()}; }
  kcrypto::SecretBytes unwrap(std::span<const uint8_t> w) override { return {w.data(), w.size()}; }
};

class JoinClientTest : public ::testing::Test {
 protected:
  void SetUp() override {
    peertest::ignoreSigpipe();
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth_ = std::make_unique<auth::AuthService>(*db_, auth::AuthOptions{1000});
    issuer_ = std::make_unique<nvr::tls::CertStore>(dir_.path() / "issuer", wrap_);
    issuer_->createClusterCa("cluster-a");
    store_ = std::make_unique<cluster::JoinTokenStore>(*db_);
    auto c = nvr::tls::testing::loadConfig(pki_.pki.nodes.at("node-a"), pki_.pki.ca_cert);
    node_fp_ = cluster::caFingerprint(c.cert_pem);  // 끝 인증서(체인 첫 인증서)의 지문
    c.mtls = true;
    c.allowed_node_ids = {"node-b"};
    c.enroll_open = [this] { return store_->anyLive(); };
    api_ = std::make_unique<api::ApiServer>(*auth_, nvr::tls::TlsProvider::create(c));
    api_->requirePeerCert({"POST /api/v1/cluster/join"});
    cluster::JoinRouteDeps d;
    d.store = store_.get();
    d.certs = issuer_.get();
    d.cluster_info = [] { return json{{"node_id", "node-a"}}; };
    cluster::registerJoinRoute(*api_, d);
    port_ = nvr::test::allocatePort();
    ASSERT_TRUE(api_->start("127.0.0.1", port_));
  }
  void TearDown() override {
    if (api_) api_->stop();
  }

  cluster::JoinToken token(const std::string& node_fp, const std::string& ca_fp) {
    auto t = store_->issue("https://127.0.0.1:" + std::to_string(port_), ca_fp);
    t.node_fp = node_fp;
    return t;
  }

  nvr::test::TempDir dir_;
  peertest::Pki pki_{dir_.path() / "pki", {"node-a", "node-b"}};
  NoWrap wrap_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<nvr::tls::CertStore> issuer_;
  std::unique_ptr<cluster::JoinTokenStore> store_;
  std::unique_ptr<api::ApiServer> api_;
  std::string node_fp_;
  uint16_t port_ = 0;
};

// 가짜 첫 노드(다른 인증서) — 받은 요청 수를 센다.
struct FakeServer {
  explicit FakeServer(const fs::path& dir, NoWrap& w) {
    nvr::tls::CertStore s(dir, w);
    auto b = s.selfSign({"impostor", {"127.0.0.1"}}, 1);
    cert = dir / "cert.pem";
    key = dir / "key.pem";
    std::ofstream(cert, std::ios::binary) << b.chain_pem;
    std::ofstream(key, std::ios::binary).write(reinterpret_cast<const char*>(b.key_pem.data()),
                                                static_cast<std::streamsize>(b.key_pem.size()));
    svr = std::make_unique<httplib::SSLServer>(cert.string().c_str(), key.string().c_str());
    svr->set_pre_routing_handler([this](const httplib::Request& req, httplib::Response&) {
      ++requests;
      bytes += req.body.size();
      return httplib::Server::HandlerResponse::Unhandled;
    });
    svr->Post(".*", [](const httplib::Request&, httplib::Response& res) { res.set_content("{}", "application/json"); });
    port = nvr::test::allocatePort();
    th = std::thread([this] { svr->listen("127.0.0.1", port); });
    svr->wait_until_ready();
  }
  ~FakeServer() {
    svr->stop();
    th.join();
  }
  fs::path cert, key;
  std::unique_ptr<httplib::SSLServer> svr;
  std::atomic<int> requests{0};
  std::atomic<size_t> bytes{0};
  uint16_t port = 0;
  std::thread th;
};

}  // namespace

// 지문이 맞으면 등록 — 합류 노드의 저장소에 노드 인증서(URI SAN node-c)가 활성으로, 클러스터 CA 가 신뢰로 들어간다.
TEST_F(JoinClientTest, PinnedJoinStoresTheNodeCertificateAndClusterCa) {
  const auto t = token(node_fp_, cluster::caFingerprint(issuer_->clusterCaPem()));
  nvr::tls::CertStore joiner(dir_.path() / "joiner", wrap_);
  const auto r = cluster::joinCluster(t, "node-c", "https://nvr-c:7444", "member", joiner);
  ASSERT_TRUE(r.ok) << r.reason;
  EXPECT_EQ(r.cluster["node_id"], "node-a");
  ASSERT_TRUE(joiner.active());
  EXPECT_NE(std::find(joiner.active()->san.begin(), joiner.active()->san.end(), "URI:urn:nvr:node:node-c"),
            joiner.active()->san.end());
  ASSERT_TRUE(joiner.clusterCa());
  EXPECT_EQ(nvr::hexEncode(joiner.clusterCa()->sha256), t.ca_fp);
}

// ① 서버 끝 인증서 지문이 다르면(가짜 첫 노드) 요청을 보내지 않는다 — 가짜 서버가 받은 요청 · 본문 바이트 0, 저장도 없다.
TEST_F(JoinClientTest, WrongNodeFingerprintSendsNothingToTheImpostor) {
  FakeServer fake(dir_.path() / "fake", wrap_);
  auto t = token(node_fp_, cluster::caFingerprint(issuer_->clusterCaPem()));
  t.url = "https://127.0.0.1:" + std::to_string(fake.port);
  nvr::tls::CertStore joiner(dir_.path() / "joiner", wrap_);
  const auto r = cluster::joinCluster(t, "node-c", "https://nvr-c:7444", "member", joiner);
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.reason, "node_fp_mismatch");
  EXPECT_EQ(fake.requests.load(), 0);
  EXPECT_EQ(fake.bytes.load(), 0u);
  EXPECT_FALSE(joiner.active());
  EXPECT_FALSE(joiner.clusterCa());
  EXPECT_FALSE(fs::exists(dir_.path() / "joiner" / "pending.pem")) << "실패한 합류의 대기 키가 남았다(리뷰 bcfc MINOR)";
  const auto p = cluster::probePeer(t);
  EXPECT_EQ(p.reason, "node_fp_mismatch");
  EXPECT_EQ(fake.requests.load(), 0);
}

// ③ 응답의 클러스터 CA 지문이 토큰의 것과 다르면 아무것도 저장하지 않는다.
TEST_F(JoinClientTest, WrongCaFingerprintStoresNothing) {
  const auto t = token(node_fp_, std::string(64, '0'));
  nvr::tls::CertStore joiner(dir_.path() / "joiner", wrap_);
  const auto r = cluster::joinCluster(t, "node-c", "https://nvr-c:7444", "member", joiner);
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.reason, "ca_fp_mismatch");
  EXPECT_FALSE(joiner.active());
  EXPECT_FALSE(joiner.staged());
  EXPECT_FALSE(joiner.clusterCa());
  EXPECT_FALSE(fs::exists(dir_.path() / "joiner" / "pending.pem")) << "실패한 합류의 대기 키가 남았다(리뷰 bcfc MINOR)";
}

// --probe-peer: 고정 확인만 — 맞으면 ok 이고 토큰은 그대로 살아 있다(요청을 보내지 않으니 쓰지 않는다).
TEST_F(JoinClientTest, ProbeChecksThePinWithoutUsingTheToken) {
  const auto t = token(node_fp_, cluster::caFingerprint(issuer_->clusterCaPem()));
  const auto p = cluster::probePeer(t);
  EXPECT_TRUE(p.ok) << p.reason;
  EXPECT_TRUE(store_->anyLive());
  EXPECT_EQ(store_->consume(t.secret), cluster::JoinCheck::Ok);
}

// ② 체인 검증을 끄는 설정(verify_peer 를 바꾸는 줄)은 제품 코드에서 카메라 TLS(R15 지문 고정)와 조인 클라이언트에만 있다.
TEST(JoinClientSource, VerifyPeerIsOnlyRelaxedForCamerasAndTheJoinClient) {
  const fs::path src = fs::path(__FILE__).parent_path().parent_path().parent_path() / "src";
  ASSERT_TRUE(fs::is_directory(src)) << src;
  std::set<std::string> files;
  const std::regex assign(R"(verify_peer\s*=[^=])");
  for (const auto& e : fs::recursive_directory_iterator(src)) {
    if (!e.is_regular_file() || (e.path().extension() != ".cpp" && e.path().extension() != ".h")) continue;
    std::ifstream f(e.path(), std::ios::binary);
    const std::string body((std::istreambuf_iterator<char>(f)), {});
    if (std::regex_search(body, assign)) files.insert(e.path().filename().string());
  }
  EXPECT_EQ(files, (std::set<std::string>{"camera_tls.cpp", "join_token.cpp"}));
}
