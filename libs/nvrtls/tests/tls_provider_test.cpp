// TlsProvider 정책 시험(PRD R17.4, 작업 목록 T1 완료 기준).
#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <thread>

#include <asio.hpp>
#include <asio/ssl.hpp>
#include <openssl/ssl.h>

#include <nvrtls/test_pki.h>
#include <nvrtls/tls_provider.h>

#include "tls_test_util.h"

using namespace nvr::tls;
using namespace nvrtls_test;
namespace tpki = nvr::tls::testing;

namespace {

class TlsProviderTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    dir_ = new TempDir();
    pki_ = new tpki::Pki(tpki::makePki(dir_->path() / "pki", {"node-a", "node-b", "node-c"}));
    other_ = new tpki::Pki(tpki::makePki(dir_->path() / "other", {"node-a"}));
  }
  static void TearDownTestSuite() {
    delete other_;
    delete pki_;
    delete dir_;
  }

  // 서버 인증서(SAN localhost)로 mTLS 없는 서버 공급자.
  static std::shared_ptr<TlsProvider> server(bool allow_tls13 = false) {
    auto cfg = tpki::loadConfig(pki_->server, pki_->ca_cert);
    cfg.allow_tls13 = allow_tls13;
    return TlsProvider::create(cfg);
  }
  // node-b 인증서로 mTLS 서버(노드 간 7444 모양).
  static std::shared_ptr<TlsProvider> mtlsServer(std::vector<std::string> allowed = {}) {
    auto cfg = tpki::loadConfig(pki_->nodes.at("node-b"), pki_->ca_cert);
    cfg.mtls = true;
    cfg.allowed_node_ids = std::move(allowed);
    return TlsProvider::create(cfg);
  }
  static CtxPtr serverCtx(TlsProvider& p) {
    auto ctx = newServerCtx();
    EXPECT_TRUE(p.configureServer(ctx.get()));
    return ctx;
  }
  static CtxPtr clientCtx(TlsProvider& p) {
    auto ctx = newClientCtx();
    EXPECT_TRUE(p.configureClient(ctx.get()));
    return ctx;
  }
  // 정책 없는 시험 클라이언트(서버 인증서 검증 안 함) — 버전 · 스위트만 바꿔 서버 정책을 본다.
  static CtxPtr rawClient(int min_version, int max_version, const char* suites) {
    auto ctx = newClientCtx();
    SSL_CTX_set_security_level(ctx.get(), 0);  // TLS 1.1 ClientHello 를 보낼 수 있게
    SSL_CTX_set_min_proto_version(ctx.get(), min_version);
    SSL_CTX_set_max_proto_version(ctx.get(), max_version);
    if (suites) SSL_CTX_set_cipher_list(ctx.get(), suites);
    SSL_CTX_set_verify(ctx.get(), SSL_VERIFY_NONE, nullptr);
    return ctx;
  }
  static std::shared_ptr<TlsProvider> clientWith(const tpki::PemPair* pair, const std::filesystem::path& ca,
                                                 bool mtls) {
    TlsConfig cfg = pair ? tpki::loadConfig(*pair, ca) : TlsConfig{};
    if (!pair) cfg.ca_pem = tpki::loadConfig(pki_->server, ca).ca_pem;
    cfg.mtls = mtls;
    return TlsProvider::create(cfg);
  }

  static TempDir* dir_;
  static tpki::Pki* pki_;
  static tpki::Pki* other_;
};

TempDir* TlsProviderTest::dir_ = nullptr;
tpki::Pki* TlsProviderTest::pki_ = nullptr;
tpki::Pki* TlsProviderTest::other_ = nullptr;

TEST_F(TlsProviderTest, LoopbackHandshakeOverAsio) {
  auto srv = server();
  auto cli = clientWith(nullptr, pki_->ca_cert, false);

  asio::io_context io;
  asio::ip::tcp::acceptor acceptor(io, {asio::ip::make_address("127.0.0.1"), 0});
  const auto port = acceptor.local_endpoint().port();

  TlsSessionInfo server_info;
  std::string received;
  std::thread server_thread([&] {
    asio::ssl::stream<asio::ip::tcp::socket> s(io, srv->asioServerContext());
    acceptor.accept(s.lowest_layer());
    s.handshake(asio::ssl::stream_base::server);
    server_info = TlsProvider::sessionInfo(s.native_handle());
    std::array<char, 4> buf{};
    asio::read(s, asio::buffer(buf));
    received.assign(buf.data(), buf.size());
    asio::write(s, asio::buffer(buf));
  });

  asio::ssl::stream<asio::ip::tcp::socket> c(io, cli->asioClientContext());
  c.lowest_layer().connect({asio::ip::make_address("127.0.0.1"), port});
  SSL_set1_host(c.native_handle(), "localhost");
  c.handshake(asio::ssl::stream_base::client);
  asio::write(c, asio::buffer("ping", 4));
  std::array<char, 4> echo{};
  asio::read(c, asio::buffer(echo));
  const auto client_info = TlsProvider::sessionInfo(c.native_handle());
  server_thread.join();

  EXPECT_EQ(received, "ping");
  EXPECT_EQ(std::string(echo.data(), echo.size()), "ping");
  EXPECT_EQ(server_info.version, "TLSv1.2");
  EXPECT_EQ(server_info.suite, "ECDHE-ECDSA-ARIA256-GCM-SHA384");
  EXPECT_EQ(client_info.suite, server_info.suite);
  EXPECT_FALSE(server_info.peer_node_id.has_value());
  EXPECT_NE(client_info.peer_cert_sha256, (std::array<uint8_t, 32>{}));
}

TEST_F(TlsProviderTest, RejectsTls11Client) {
  auto srv = server();
  auto sctx = serverCtx(*srv);
  auto old = rawClient(TLS1_VERSION, TLS1_1_VERSION, "ALL:@SECLEVEL=0");
  const auto h = handshake(sctx.get(), old.get());
  EXPECT_FALSE(h.ok);
  EXPECT_EQ(h.server_reason, SSL_R_UNSUPPORTED_PROTOCOL);

  // 같은 시험 클라이언트가 1.2 를 허용하면 붙는다 — 거절 이유가 버전이라는 대조군.
  auto ok = rawClient(TLS1_VERSION, TLS1_2_VERSION, "ALL:@SECLEVEL=0");
  EXPECT_TRUE(handshake(sctx.get(), ok.get()).ok);
}

TEST_F(TlsProviderTest, NegotiatesAriaWhenClientPrefersAes) {
  auto srv = server();
  auto sctx = serverCtx(*srv);
  // 클라이언트는 AES-GCM 을 먼저 낸다 — 서버 순서를 따라 ARIA-GCM 이 골라져야 한다.
  auto cli = rawClient(TLS1_2_VERSION, TLS1_2_VERSION,
                       "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-ECDSA-AES128-GCM-SHA256:"
                       "ECDHE-ECDSA-ARIA256-GCM-SHA384:ECDHE-ECDSA-ARIA128-GCM-SHA256");
  const auto h = handshake(sctx.get(), cli.get());
  ASSERT_TRUE(h.ok);
  const auto info = TlsProvider::sessionInfo(h.server.get());
  EXPECT_EQ(info.version, "TLSv1.2");
  EXPECT_EQ(info.suite, "ECDHE-ECDSA-ARIA256-GCM-SHA384");

  // AES-GCM 만 내는 1.2 클라이언트는 AES-GCM 으로 붙는다(같은 순서의 다음 후보).
  auto aes_only = rawClient(TLS1_2_VERSION, TLS1_2_VERSION, "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-ECDSA-AES256-GCM-SHA384");
  const auto h2 = handshake(sctx.get(), aes_only.get());
  ASSERT_TRUE(h2.ok);
  EXPECT_EQ(TlsProvider::sessionInfo(h2.server.get()).suite, "ECDHE-ECDSA-AES256-GCM-SHA384");

  // CBC 스위트만 내는 클라이언트는 거절된다.
  auto cbc = rawClient(TLS1_2_VERSION, TLS1_2_VERSION, "ECDHE-ECDSA-AES128-SHA256:ECDHE-ECDSA-AES256-SHA");
  EXPECT_FALSE(handshake(sctx.get(), cbc.get()).ok);
}

TEST_F(TlsProviderTest, Tls13NotNegotiatedUnlessAllowed) {
  // 1.3 · 1.2 둘 다 내고 1.2 는 AES-GCM · ARIA-GCM 을 낸다(OpenSSL 기본 목록에는 ARIA 가 없다).
  auto modern = rawClient(TLS1_2_VERSION, TLS1_3_VERSION, "ECDHE-ECDSA-AES256-GCM-SHA384:ECDHE-ECDSA-ARIA256-GCM-SHA384");
  {
    auto srv = server();  // allow_tls13 기본 false
    auto sctx = serverCtx(*srv);
    const auto h = handshake(sctx.get(), modern.get());
    ASSERT_TRUE(h.ok);
    const auto info = TlsProvider::sessionInfo(h.server.get());
    EXPECT_EQ(info.version, "TLSv1.2");
    EXPECT_EQ(info.suite, "ECDHE-ECDSA-ARIA256-GCM-SHA384");
    auto only13 = rawClient(TLS1_3_VERSION, TLS1_3_VERSION, nullptr);
    EXPECT_FALSE(handshake(sctx.get(), only13.get()).ok);
  }
  {
    auto srv = server(/*allow_tls13=*/true);
    auto sctx = serverCtx(*srv);
    const auto h = handshake(sctx.get(), modern.get());
    ASSERT_TRUE(h.ok);
    const auto info = TlsProvider::sessionInfo(h.server.get());
    EXPECT_EQ(info.version, "TLSv1.3");
    EXPECT_EQ(info.suite, "TLS_AES_256_GCM_SHA384");
  }
}

TEST_F(TlsProviderTest, MtlsRejectsClientWithoutCertificate) {
  auto srv = mtlsServer();
  auto sctx = serverCtx(*srv);
  auto cli = clientWith(nullptr, pki_->ca_cert, false);
  auto cctx = clientCtx(*cli);
  EXPECT_FALSE(handshake(sctx.get(), cctx.get()).ok);
}

TEST_F(TlsProviderTest, MtlsRejectsClientFromOtherCa) {
  auto srv = mtlsServer();
  auto sctx = serverCtx(*srv);
  // 서버 CA 는 신뢰하지만 자기 인증서는 다른 CA 가 발급했다.
  auto cli = clientWith(&other_->nodes.at("node-a"), pki_->ca_cert, true);
  auto cctx = clientCtx(*cli);
  EXPECT_FALSE(handshake(sctx.get(), cctx.get()).ok);
}

TEST_F(TlsProviderTest, MtlsExtractsNodeIdBothWays) {
  auto srv = mtlsServer();
  auto sctx = serverCtx(*srv);
  auto cli = clientWith(&pki_->nodes.at("node-a"), pki_->ca_cert, true);
  auto cctx = clientCtx(*cli);
  const auto h = handshake(sctx.get(), cctx.get());
  ASSERT_TRUE(h.ok);
  const auto at_server = TlsProvider::sessionInfo(h.server.get());
  const auto at_client = TlsProvider::sessionInfo(h.client.get());
  EXPECT_EQ(at_server.peer_node_id, std::optional<std::string>("node-a"));
  EXPECT_EQ(at_client.peer_node_id, std::optional<std::string>("node-b"));
  EXPECT_NE(at_server.peer_cert_sha256, (std::array<uint8_t, 32>{}));
  EXPECT_NE(at_server.peer_cert_sha256, at_client.peer_cert_sha256);
}

TEST_F(TlsProviderTest, MtlsChecksAllowedNodeIds) {
  auto cli = clientWith(&pki_->nodes.at("node-a"), pki_->ca_cert, true);
  auto cctx = clientCtx(*cli);
  {
    auto srv = mtlsServer({"node-c"});
    auto sctx = serverCtx(*srv);
    EXPECT_FALSE(handshake(sctx.get(), cctx.get()).ok);
  }
  {
    auto srv = mtlsServer({"node-c", "node-a"});
    auto sctx = serverCtx(*srv);
    EXPECT_TRUE(handshake(sctx.get(), cctx.get()).ok);
  }
}

// 노드 등록(Q51 · R22.13): enroll_open 이 참인 동안만 클라이언트 인증서 없는 핸드셰이크를 받는다 — 같은 공급자 · 문맥에서
// 연결마다 다시 묻는다(토큰이 닫히면 바로 다시 막힘). 인증서를 낸 연결은 그동안에도 지금 검증(CA · allowed_node_ids) 그대로.
TEST_F(TlsProviderTest, EnrollOpenAcceptsCertlessClientOnlyWhileOpen) {
  std::atomic<bool> open{false};
  auto cfg = tpki::loadConfig(pki_->nodes.at("node-b"), pki_->ca_cert);
  cfg.mtls = true;
  cfg.allowed_node_ids = {"node-a"};
  cfg.enroll_open = [&] { return open.load(); };
  auto srv = TlsProvider::create(cfg);
  auto sctx = serverCtx(*srv);
  auto certless = clientWith(nullptr, pki_->ca_cert, false);
  auto certless_ctx = clientCtx(*certless);
  auto good = clientWith(&pki_->nodes.at("node-a"), pki_->ca_cert, true);
  auto good_ctx = clientCtx(*good);
  auto foreign = clientWith(&other_->nodes.at("node-a"), pki_->ca_cert, true);
  auto foreign_ctx = clientCtx(*foreign);
  auto unlisted = clientWith(&pki_->nodes.at("node-c"), pki_->ca_cert, true);
  auto unlisted_ctx = clientCtx(*unlisted);

  EXPECT_FALSE(handshake(sctx.get(), certless_ctx.get()).ok) << "토큰 없음";
  open = true;
  {
    const auto h = handshake(sctx.get(), certless_ctx.get());
    ASSERT_TRUE(h.ok) << "토큰이 살아 있는 동안";
    const auto at_server = TlsProvider::sessionInfo(h.server.get());
    EXPECT_FALSE(at_server.peer_node_id.has_value());
    EXPECT_EQ(at_server.peer_cert_sha256, (std::array<uint8_t, 32>{}));
  }
  EXPECT_FALSE(handshake(sctx.get(), foreign_ctx.get()).ok) << "다른 CA 인증서는 열려 있어도 거절";
  EXPECT_FALSE(handshake(sctx.get(), unlisted_ctx.get()).ok) << "피어 목록 밖 인증서는 열려 있어도 거절";
  {
    const auto h = handshake(sctx.get(), good_ctx.get());
    ASSERT_TRUE(h.ok);
    EXPECT_EQ(TlsProvider::sessionInfo(h.server.get()).peer_node_id, std::optional<std::string>("node-a"));
  }
  open = false;
  EXPECT_FALSE(handshake(sctx.get(), certless_ctx.get()).ok) << "토큰이 닫힌 뒤";
  EXPECT_TRUE(handshake(sctx.get(), good_ctx.get()).ok);
}

// 합류(J2): 실행 중에 받을 노드를 늘린다 — 같은 공급자 · 문맥의 다음 핸드셰이크부터 받는다(다시 만들지 않음).
TEST_F(TlsProviderTest, AllowNodeIdTakesEffectOnNextHandshake) {
  auto srv = mtlsServer({"node-c"});
  auto sctx = serverCtx(*srv);
  auto cli = clientWith(&pki_->nodes.at("node-a"), pki_->ca_cert, true);
  auto cctx = clientCtx(*cli);
  EXPECT_FALSE(handshake(sctx.get(), cctx.get()).ok) << "늘리기 전";
  srv->allowNodeId("node-a");
  srv->allowNodeId("node-a");  // 두 번 불러도 같다
  EXPECT_TRUE(handshake(sctx.get(), cctx.get()).ok) << "늘린 뒤";
  auto other = clientWith(&other_->nodes.at("node-a"), pki_->ca_cert, true);
  auto octx = clientCtx(*other);
  EXPECT_FALSE(handshake(sctx.get(), octx.get()).ok) << "목록에 있어도 CA 서명은 그대로 본다";
}

TEST_F(TlsProviderTest, ClientRejectsServerFromOtherCa) {
  auto srv = server();
  auto sctx = serverCtx(*srv);
  auto cli = clientWith(nullptr, other_->ca_cert, false);
  auto cctx = clientCtx(*cli);
  EXPECT_FALSE(handshake(sctx.get(), cctx.get()).ok);
}

// verify_peer=false(카메라 지문 고정 · TOFU): 모르는 CA 의 서버와도 핸드셰이크하고, 판정용 지문이 남는다.
TEST_F(TlsProviderTest, ClientWithoutPeerVerificationExposesFingerprint) {
  auto srv = server();
  auto sctx = serverCtx(*srv);
  TlsConfig cfg;
  cfg.ca_pem = tpki::loadConfig(pki_->server, other_->ca_cert).ca_pem;
  cfg.verify_peer = false;
  auto cli = TlsProvider::create(cfg);
  auto cctx = clientCtx(*cli);
  auto h = handshake(sctx.get(), cctx.get());
  ASSERT_TRUE(h.ok);
  EXPECT_NE(TlsProvider::sessionInfo(h.client.get()).peer_cert_sha256, (std::array<uint8_t, 32>{}));
}

TEST_F(TlsProviderTest, CreateRejectsMismatchedKey) {
  auto cfg = tpki::loadConfig(pki_->server);
  cfg.key_pem = tpki::loadConfig(pki_->nodes.at("node-a")).key_pem;
  EXPECT_THROW(TlsProvider::create(cfg), std::runtime_error);

  auto mtls_without_ca = tpki::loadConfig(pki_->server);
  mtls_without_ca.mtls = true;
  EXPECT_THROW(TlsProvider::create(mtls_without_ca), std::runtime_error);
}

}  // namespace
