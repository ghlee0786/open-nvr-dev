// 노드 간 연결의 거는 쪽(PRD R7.9 · R17.4): 상대 서버 인증서가 클러스터 CA 서명 · 유효 기간 안 · 서버 용도이고 node_id 가 기대한
// 것일 때만 요청을 보낸다. 나쁜 서버는 모두 같은 node_id 를 주장한다 — node_id 비교만으로는 걸러지지 않는 것들이다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <thread>

#include <openssl/x509v3.h>

#include "cluster/peer_link.h"
#include "ossl.h"
#include "peer_test_util.h"
#include "support/test_support.h"

using namespace nvr::server;
namespace det = nvr::tls::detail;

namespace {

constexpr const char* kNodeUri = "URI:urn:nvr:node:node-a";
constexpr long kDay = 86400;

// 준 인증서로 여는 TLS 서버 — 받은 요청 수를 센다(거절했으면 요청이 닿으면 안 된다).
class Server {
 public:
  explicit Server(const nvr::tls::TlsConfig& cfg) : tls_(nvr::tls::TlsProvider::create(cfg)) {
    svr_ = std::make_unique<httplib::SSLServer>([this](httplib::tls::ctx_t ctx) { return tls_->configureServer(ctx); });
    svr_->Get("/ping", [this](const httplib::Request&, httplib::Response& res) {
      ++hits;
      res.set_content("pong", "text/plain");
    });
    port = static_cast<uint16_t>(svr_->bind_to_any_port("127.0.0.1"));
    thread_ = std::thread([this] { svr_->listen_after_bind(); });
    svr_->wait_until_ready();
  }
  ~Server() {
    svr_->stop();
    thread_.join();
  }
  uint16_t port = 0;
  std::atomic<int> hits{0};

 private:
  std::shared_ptr<nvr::tls::TlsProvider> tls_;
  std::unique_ptr<httplib::SSLServer> svr_;
  std::thread thread_;
};

class PeerLinkTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    peertest::ignoreSigpipe();
    ca_key_ = det::readKey(secretOf(det::readFile(pki_.pki.ca_key)).span());
    ca_ = std::move(det::readCerts(det::readFile(pki_.pki.ca_cert))[0]);
  }

  static kcrypto::SecretBytes secretOf(const std::string& s) {
    return kcrypto::SecretBytes(reinterpret_cast<const uint8_t*>(s.data()), s.size());
  }
  // node-a 를 주장하는 서버 인증서. self 면 자체 서명.
  nvr::tls::TlsConfig leaf(int days, long backdate, bool self = false, const char* eku = nullptr) {
    const auto key = det::generateP256();
    auto cert = det::makeCert(key.get(), "node-a", {kNodeUri, "IP:127.0.0.1"}, self ? nullptr : ca_.get(),
                              self ? key.get() : ca_key_.get(), days, det::CertKind::NodeLeaf, backdate);
    if (eku) {  // 확장 키 용도만 바꿔 다시 서명한다
      X509_EXTENSION_free(X509_delete_ext(cert.get(), X509_get_ext_by_NID(cert.get(), NID_ext_key_usage, -1)));
      X509_EXTENSION* ext = X509V3_EXT_conf_nid(nullptr, nullptr, NID_ext_key_usage, eku);
      EXPECT_NE(ext, nullptr);
      X509_add_ext(cert.get(), ext, -1);
      X509_EXTENSION_free(ext);
      EXPECT_GT(X509_sign(cert.get(), ca_key_.get(), EVP_sha256()), 0);
    }
    nvr::tls::TlsConfig c;
    c.cert_pem = det::certToPem(cert.get()) + (self ? "" : det::certToPem(ca_.get()));
    const auto pem = det::keyToPem(key.get());
    c.key_pem = kcrypto::SecretBytes(pem.data(), pem.size());
    return c;
  }
  cluster::PeerReply call(const Server& s, const std::string& expect = "node-a") {
    return cluster::peerRequest(pki_.tls("node-b"), "https://127.0.0.1:" + std::to_string(s.port), expect, "GET", "/ping",
                                {}, 5000, 5000);
  }

  nvr::test::TempDir dir_;
  peertest::Pki pki_{dir_.path() / "pki", {"node-a", "node-b"}};
  det::PkeyPtr ca_key_;
  det::X509Ptr ca_;
};

}  // namespace

TEST_F(PeerLinkTest, ReachesServerWithGoodNodeCertificate) {
  Server s(leaf(30, kDay));
  const auto r = call(s);
  EXPECT_EQ(r.status, 200);
  EXPECT_EQ(r.body, "pong");
}

TEST_F(PeerLinkTest, RejectsServerWhoseCertificateIsNotValidForThisCluster) {
  const peertest::Pki other(dir_.path() / "other", {"node-a"});
  const std::pair<const char*, nvr::tls::TlsConfig> bad[] = {
      {"다른 CA", nvr::tls::testing::loadConfig(other.pki.nodes.at("node-a"))},
      {"자체 서명", leaf(30, kDay, true)},
      {"만료", leaf(1, 2 * kDay)},
      {"아직 유효하지 않음", leaf(30, -kDay)},
      {"서버 용도 아님", leaf(30, kDay, false, "clientAuth")},
  };
  for (const auto& [name, cfg] : bad) {
    SCOPED_TRACE(name);
    Server s(cfg);
    EXPECT_EQ(call(s).status, 0);
    EXPECT_EQ(s.hits, 0);  // 요청을 보내기 전에 끊는다
  }
}

TEST_F(PeerLinkTest, RejectsServerWithOtherNodeId) {
  Server s(leaf(30, kDay));
  EXPECT_EQ(call(s, "node-c").status, 0);
  EXPECT_EQ(s.hits, 0);
}
