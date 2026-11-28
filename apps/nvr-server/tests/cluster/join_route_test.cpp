// 7444 등록 처리기 POST /api/v1/cluster/join(PRD R17.4 예외 · Q51 「가」 · J2): 살아 있는 조인 토큰이 있는 동안 인증서 없는
// 연결이 들어와 토큰 비밀 · CSR 을 내면, 첫 노드가 클러스터 CA 로 노드 인증서를 발급하고(끝 인증서 + CA + 클러스터 정보) 그 노드를
// 받는 노드로 늘린다(on_joined → ClusterService::allowPeer · 설정 기록). 토큰 없음 · 모름 · 재사용 · 만료는 403 이고 감사
// cluster.join 에 거부 사유가 남는다. 토큰 비밀은 감사 · 응답에 없다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <memory>
#include <mutex>

#include <httplib.h>

#include "api/api_server.h"
#include "auth/auth.h"
#include "cluster/join_token.h"
#include "db/database.h"
#include "nvrtls/cert_store.h"
#include "peer_test_util.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;

namespace {

struct NoWrap : nvr::tls::IKeyWrap {
  std::vector<uint8_t> wrap(std::span<const uint8_t> p) override { return {p.begin(), p.end()}; }
  kcrypto::SecretBytes unwrap(std::span<const uint8_t> w) override { return {w.data(), w.size()}; }
};

class JoinRouteTest : public ::testing::Test {
 protected:
  void SetUp() override {
    peertest::ignoreSigpipe();
    ASSERT_EQ(kc_init(), KC_OK);
    db_ = db::Database::open(dir_.path() / "nvr.db");
    auth_ = std::make_unique<auth::AuthService>(*db_, auth::AuthOptions{1000});
    certs_ = std::make_unique<nvr::tls::CertStore>(dir_.path() / "node-certs", wrap_);
    certs_->createClusterCa("cluster-a");
    store_ = std::make_unique<cluster::JoinTokenStore>(*db_, [this] { return now_.load(); });
    auto c = nvr::tls::testing::loadConfig(pki_.pki.nodes.at("node-a"), pki_.pki.ca_cert);
    c.mtls = true;
    c.allowed_node_ids = {"node-b"};
    c.enroll_open = [this] { return store_->anyLive(); };
    api_ = std::make_unique<api::ApiServer>(*auth_, nvr::tls::TlsProvider::create(c));
    api_->requirePeerCert({"POST /api/v1/cluster/join"});
    cluster::JoinRouteDeps d;
    d.store = store_.get();
    d.certs = certs_.get();
    d.cluster_info = [] { return json{{"node_id", "node-a"}, {"peers", json::array()}}; };
    d.on_joined = [this](const std::string& id, const std::string& url, const std::string& role) {
      std::lock_guard lk(mu_);
      joined_.push_back({id, url, role});
    };
    d.audit = [this](const auth::AuditEvent& e) {
      std::lock_guard lk(mu_);
      audits_.push_back(e);
    };
    cluster::registerJoinRoute(*api_, d);
    port_ = nvr::test::allocatePort();
    ASSERT_TRUE(api_->start("127.0.0.1", port_));
  }
  void TearDown() override {
    if (api_) api_->stop();
  }

  std::string csr(const std::string& node_id) {
    nvr::tls::CertStore joiner(dir_.path() / ("joiner-" + node_id), wrap_);
    joiner.generateKey();
    return joiner.makeCsr({node_id, {}});
  }

  // 인증서 없이(합류 노드). 0 = TLS 에서 끊김.
  std::pair<int, json> join(const json& body) {
    httplib::SSLClient cli("127.0.0.1", port_);
    cli.enable_server_certificate_verification(false);
    cli.set_connection_timeout(5, 0);
    cli.set_read_timeout(10, 0);
    auto r = cli.Post("/api/v1/cluster/join", body.dump(), "application/json");
    if (!r) return {0, json()};
    return {r->status, json::parse(r->body, nullptr, false)};
  }

  json body(const std::string& secret, const std::string& node_id = "node-c") {
    return {{"secret", secret}, {"node_id", node_id}, {"url", "https://nvr-c:7444"}, {"role", "member"}, {"csr", csr(node_id)}};
  }

  nvr::test::TempDir dir_;
  peertest::Pki pki_{dir_.path() / "pki", {"node-a", "node-b"}};
  NoWrap wrap_;
  std::atomic<int64_t> now_{1'800'000'000'000'000};
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::AuthService> auth_;
  std::unique_ptr<nvr::tls::CertStore> certs_;
  std::unique_ptr<cluster::JoinTokenStore> store_;
  std::unique_ptr<api::ApiServer> api_;
  uint16_t port_ = 0;
  std::mutex mu_;
  std::vector<std::tuple<std::string, std::string, std::string>> joined_;
  std::vector<auth::AuditEvent> audits_;
};

}  // namespace

// 토큰이 하나도 없으면 TLS 에서 끊긴다(enroll_open). 살아 있는 토큰의 비밀로 한 번 등록하면 노드 인증서(URI SAN
// urn:nvr:node:node-c, 클러스터 CA 가 서명)와 CA 를 받고, 첫 노드는 그 노드를 늘린다. 같은 비밀은 다시 쓸 수 없다.
TEST_F(JoinRouteTest, OneShotTokenIssuesANodeCertificateAndAllowsThePeer) {
  EXPECT_EQ(join(body("x")).first, 0) << "토큰이 없는데 인증서 없는 연결을 받았다";
  const auto t = store_->issue("https://nvr-a:7444", cluster::caFingerprint(certs_->clusterCaPem()));
  auto [st, r] = join(body(t.secret));
  ASSERT_EQ(st, 200) << r.dump();
  const auto info = nvr::tls::CertStore::describe(r["chain_pem"].get<std::string>());
  EXPECT_NE(std::find(info.san.begin(), info.san.end(), "URI:urn:nvr:node:node-c"), info.san.end());
  EXPECT_TRUE(cluster::caFingerprintMatches(r["ca_pem"].get<std::string>(), t.ca_fp));
  EXPECT_EQ(r["cluster"]["node_id"], "node-a");
  EXPECT_EQ(r.dump().find(t.secret), std::string::npos);
  {
    std::lock_guard lk(mu_);
    ASSERT_EQ(joined_.size(), 1u);
    EXPECT_EQ(std::get<0>(joined_[0]), "node-c");
    EXPECT_EQ(std::get<1>(joined_[0]), "https://nvr-c:7444");
    EXPECT_EQ(std::get<2>(joined_[0]), "member");
  }
  // 쓴 토큰 하나뿐이었으니 등록 문이 닫혔다 — 같은 비밀로 다시 오면 TLS 에서 끊긴다
  EXPECT_EQ(join(body(t.secret)).first, 0);
}

// 살아 있는 다른 토큰이 있어 문이 열린 동안: 비밀 없음 · 모르는 비밀 · 쓴 비밀 · 지난 비밀은 403 과 거부 사유, 감사 cluster.join
// failed(사유) — 감사에 비밀이 없다. 형식이 틀린 요청(노드 id · CSR 없음)은 400.
TEST_F(JoinRouteTest, RefusedJoinsAreAuditedWithTheReason) {
  const auto used = store_->issue("https://nvr-a:7444", "fp");
  ASSERT_EQ(join(body(used.secret)).first, 200);
  const auto old = store_->issue("https://nvr-a:7444", "fp", std::chrono::hours(1));  // 만료는 짧은 값으로 본다(U-051 — 기본 1년)
  now_ += 3601LL * 1'000'000;
  const auto live = store_->issue("https://nvr-a:7444", "fp");  // 문을 열어 두는 토큰
  for (const auto& [secret, reason] : std::vector<std::pair<std::string, std::string>>{
           {"", "token_missing"}, {"bm9wZQ", "token_unknown"}, {used.secret, "token_used"}, {old.secret, "token_expired"}}) {
    auto [st, r] = join(body(secret, "node-d"));
    EXPECT_EQ(st, 403) << reason << " " << r.dump();
    EXPECT_EQ(r["error"]["details"]["reason"], reason) << r.dump();
  }
  json bad = body(live.secret);
  bad.erase("csr");
  EXPECT_EQ(join(bad).first, 400);
  std::lock_guard lk(mu_);
  int failed = 0, ok = 0;
  for (const auto& e : audits_) {
    EXPECT_EQ(e.action, "cluster.join");
    const std::string all = e.detail.dump() + e.reason + e.target;
    for (const auto& s : {used.secret, old.secret, live.secret}) EXPECT_EQ(all.find(s), std::string::npos) << "감사에 토큰 비밀";
    (e.result == "ok" ? ok : failed) += 1;
  }
  EXPECT_EQ(ok, 1);
  EXPECT_EQ(failed, 4);
  EXPECT_EQ(joined_.size(), 1u);
}
