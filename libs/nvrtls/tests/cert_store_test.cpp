// CertStore 시험(PRD R17.4 · R12.5, 작업 목록 T1 완료 기준 "CSR → 서명 → staged → activate").
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <stdexcept>

#include <openssl/pkcs12.h>

#include <nvrtls/cert_store.h>
#include <nvrtls/test_pki.h>
#include <nvrtls/tls_provider.h>

#include "ossl.h"
#include "tls_test_util.h"

using namespace nvr::tls;
using namespace nvrtls_test;
namespace tpki = nvr::tls::testing;
namespace fs = std::filesystem;

namespace {

// 시험용 감싸기: 표식 + XOR. 디스크에 평문 PEM 이 남지 않는지 · 풀기를 거치는지만 본다(운영은 KEK).
struct XorWrap : IKeyWrap {
  int unwraps = 0;
  std::vector<uint8_t> wrap(std::span<const uint8_t> plain) override {
    std::vector<uint8_t> out{'W', '1'};
    for (uint8_t b : plain) out.push_back(b ^ 0x5A);
    return out;
  }
  kcrypto::SecretBytes unwrap(std::span<const uint8_t> wrapped) override {
    if (wrapped.size() < 2 || wrapped[0] != 'W' || wrapped[1] != '1') throw std::runtime_error("unwrap 실패");
    ++unwraps;
    kcrypto::SecretBytes out(wrapped.size() - 2);
    for (size_t i = 2; i < wrapped.size(); ++i) out.data()[i - 2] = wrapped[i] ^ 0x5A;
    return out;
  }
};

int64_t nowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::system_clock::now().time_since_epoch())
      .count();
}

bool hasSan(const CertInfo& info, const std::string& san) {
  return std::find(info.san.begin(), info.san.end(), san) != info.san.end();
}

std::span<const uint8_t> bytes(const std::string& s) { return {reinterpret_cast<const uint8_t*>(s.data()), s.size()}; }

TEST(CertStore, CsrSignStageActivate) {
  TempDir dir;
  XorWrap wrap;
  CertStore ca_node(dir.path() / "ca-node", wrap);  // 클러스터 첫 노드
  CertStore node_b(dir.path() / "node-b", wrap);
  ca_node.createClusterCa("NVR Cluster CA");
  ASSERT_TRUE(ca_node.clusterCa().has_value());
  EXPECT_TRUE(ca_node.clusterCa()->self_signed);

  node_b.generateKey();
  const std::string csr = node_b.makeCsr({"node-b", {"nvr-b.local"}});
  EXPECT_NE(csr.find("BEGIN CERTIFICATE REQUEST"), std::string::npos);
  const std::string chain = ca_node.issueNodeCert(csr, "node-b");
  node_b.trustClusterCa(ca_node.clusterCaPem());

  const auto staged = node_b.stage(node_b.importPem(chain));
  EXPECT_TRUE(hasSan(staged, "URI:urn:nvr:node:node-b"));
  EXPECT_FALSE(hasSan(staged, "DNS:nvr-b.local"));  // 신원은 CA 가 정한다
  EXPECT_FALSE(staged.self_signed);
  EXPECT_TRUE(node_b.staged().has_value());
  EXPECT_FALSE(node_b.active().has_value());
  EXPECT_FALSE(node_b.expiry().has_value());
  EXPECT_FALSE(fs::exists(dir.path() / "node-b" / "pending.pem"));  // 대기 키 사본을 남기지 않는다

  const auto active = node_b.activate();
  EXPECT_EQ(active.sha256, staged.sha256);
  EXPECT_FALSE(node_b.staged().has_value());
  ASSERT_TRUE(node_b.active().has_value());
  EXPECT_EQ(node_b.active()->sha256, staged.sha256);
  ASSERT_TRUE(node_b.expiry().has_value());
  const int64_t day_us = 86400LL * 1000000;
  EXPECT_NEAR(static_cast<double>(*node_b.expiry() - nowUs()), 365.0 * day_us, 2.0 * day_us);

  // 디스크에는 감싼 키만 있다.
  const std::string file = detail::readFile(dir.path() / "node-b" / "active.pem");
  EXPECT_EQ(file.find("PRIVATE KEY"), std::string::npos);
  EXPECT_NE(file.find("NVR WRAPPED KEY"), std::string::npos);

  // active 로 mTLS 서버를 띄우고 같은 CA 가 발급한 node-a 가 붙는다.
  auto server_cfg = node_b.loadActive();
  server_cfg.mtls = true;
  auto server = TlsProvider::create(server_cfg);

  CertStore node_a(dir.path() / "node-a", wrap);
  node_a.generateKey();
  node_a.trustClusterCa(ca_node.clusterCaPem());
  node_a.stage(node_a.importPem(ca_node.issueNodeCert(node_a.makeCsr({"node-a", {}}), "node-a")));
  node_a.activate();
  auto client_cfg = node_a.loadActive();
  client_cfg.mtls = true;
  client_cfg.allowed_node_ids = {"node-b"};
  auto client = TlsProvider::create(client_cfg);

  auto sctx = newServerCtx();
  auto cctx = newClientCtx();
  ASSERT_TRUE(server->configureServer(sctx.get()));
  ASSERT_TRUE(client->configureClient(cctx.get()));
  const auto h = handshake(sctx.get(), cctx.get());
  ASSERT_TRUE(h.ok);
  EXPECT_EQ(TlsProvider::sessionInfo(h.server.get()).peer_node_id, std::optional<std::string>("node-a"));
  EXPECT_EQ(TlsProvider::sessionInfo(h.client.get()).peer_node_id, std::optional<std::string>("node-b"));
}

TEST(CertStore, SelfSignedServerCertificate) {
  TempDir dir;
  XorWrap wrap;
  CertStore store(dir.path(), wrap);
  EXPECT_THROW(store.selfSign({"nvr", {"nvr.local"}}, 826), std::runtime_error);
  EXPECT_THROW(store.loadActive(), std::runtime_error);
  EXPECT_THROW(store.activate(), std::runtime_error);

  const auto staged = store.stage(store.selfSign({"nvr", {"nvr.local", "127.0.0.1"}}, 825));
  EXPECT_TRUE(staged.self_signed);
  EXPECT_TRUE(hasSan(staged, "DNS:nvr.local"));
  EXPECT_TRUE(hasSan(staged, "IP:127.0.0.1"));
  EXPECT_EQ(staged.subject, "CN=nvr");
  store.activate();

  const int before = wrap.unwraps;
  auto cfg = store.loadActive();
  EXPECT_GT(wrap.unwraps, before);
  EXPECT_TRUE(cfg.ca_pem.empty());
  auto provider = TlsProvider::create(cfg);
  auto sctx = newServerCtx();
  EXPECT_TRUE(provider->configureServer(sctx.get()));
}

TEST(CertStore, ImportRejectsMismatchedOrInvalidCertificates) {
  TempDir dir;
  XorWrap wrap;
  CertStore store(dir.path(), wrap);
  const auto other = store.selfSign({"other", {"other.local"}}, 30);

  // 대기 키가 없거나 대기 키와 짝이 아닌 인증서.
  EXPECT_THROW(store.importPem(other.chain_pem), std::runtime_error);
  store.generateKey();
  EXPECT_THROW(store.importPem(other.chain_pem), std::runtime_error);
  EXPECT_THROW(store.importPem("not a pem"), std::runtime_error);

  // 만료된 인증서는 staged 로 가지 않는다.
  auto key = detail::generateP256();
  auto old = detail::makeCert(key.get(), "old", {"old.local"}, nullptr, key.get(), 1, detail::CertKind::Leaf,
                              3 * 86400);
  const auto key_pem = detail::keyToPem(key.get());
  const auto bundle = store.importPem(detail::certToPem(old.get()), key_pem.span());
  EXPECT_THROW(store.stage(bundle), std::runtime_error);
  EXPECT_FALSE(store.staged().has_value());

  // 클러스터 CA 가 없으면 노드 인증서를 발급하지 못하고, 잘못된 node_id 도 거절한다.
  const auto csr = store.makeCsr({"x", {}});
  EXPECT_THROW(store.issueNodeCert(csr, "node-x"), std::runtime_error);
  store.createClusterCa("CA");
  EXPECT_THROW(store.issueNodeCert(csr, "bad,id"), std::runtime_error);
  EXPECT_NO_THROW(store.issueNodeCert(csr, "node-x"));
}

TEST(CertStore, ImportPkcs12) {
  TempDir dir;
  XorWrap wrap;
  const auto pki = tpki::makePki(dir.path() / "pki");
  const auto cfg = tpki::loadConfig(pki.server);

  // 시험 PKI 의 서버 인증서 · 키를 PKCS#12(OpenSSL 3 기본: AES-256-CBC · PBKDF2)로 묶는다.
  auto certs = detail::readCerts(cfg.cert_pem);
  auto key = detail::readKey(cfg.key_pem.span());
  STACK_OF(X509)* cas = sk_X509_new_null();
  for (size_t i = 1; i < certs.size(); ++i) sk_X509_push(cas, certs[i].get());
  PKCS12* p12 = PKCS12_create("p12-pass", "server", key.get(), certs[0].get(), cas, 0, 0, 0, 0, 0);
  sk_X509_free(cas);
  ASSERT_NE(p12, nullptr);
  unsigned char* der = nullptr;
  const int len = i2d_PKCS12(p12, &der);
  PKCS12_free(p12);
  ASSERT_GT(len, 0);
  const std::vector<uint8_t> blob(der, der + len);
  OPENSSL_free(der);

  CertStore store(dir.path() / "store", wrap);
  EXPECT_THROW(store.importPkcs12(blob, "wrong"), std::runtime_error);
  const auto staged = store.stage(store.importPkcs12(blob, "p12-pass"));
  EXPECT_TRUE(hasSan(staged, "DNS:localhost"));
  EXPECT_EQ(staged.sha256, detail::certSha256(certs[0].get()));
  store.activate();
  EXPECT_NO_THROW(TlsProvider::create(store.loadActive()));
}

TEST(CertStore, CorruptWrappedKeyIsRejected) {
  TempDir dir;
  XorWrap wrap;
  CertStore store(dir.path(), wrap);
  store.stage(store.selfSign({"nvr", {"nvr.local"}}, 30));
  store.activate();
  // 감싼 키 블록을 다른 내용으로 바꾸면 unwrap 이 거절한다.
  std::string file = detail::readFile(dir.path() / "active.pem");
  const auto pos = file.find("-----BEGIN NVR WRAPPED KEY-----\n");
  ASSERT_NE(pos, std::string::npos);
  file[pos + 32] = file[pos + 32] == 'A' ? 'B' : 'A';  // base64 첫 글자(표식 'W1')
  detail::writeFileAtomic(dir.path() / "active.pem", file);
  EXPECT_THROW(store.loadActive(), std::runtime_error);
}

}  // namespace
