// PRD R17.4 · R21.5 — 실제 nvr-server 프로세스의 Media 포트는 TLS 로만 받는다: 평문 HELLO 는 답 없이 끊기고, TLS 1.2 이상에서만
// HELLO_OK 가 온다. 인증서가 없어도 평문으로 내려가지 않는다(설치판은 시작 거부 ·
// 개발 판은 첫 실행에 자체 서명 — R22.14). MediaServer 단위의 TLS 는 tests/media 가 본다.
#include <gtest/gtest.h>

#include <openssl/err.h>
#include <openssl/ssl.h>

#include <algorithm>

#include "nvrcore/edition.h"
#include "server_env.h"

#include <asio/ssl.hpp>

using namespace itest;

namespace {

using asio::ip::tcp;

struct Probe {
  bool hello_ok = false;  // HELLO_OK 를 받았다
  bool message = false;   // Media 프로토콜 메시지를 하나라도 받았다(ERROR 포함)
  bool closed = false;    // 서버가 연결을 끊었다(시간 초과면 false)
};

// 붙은 스트림에 HELLO 를 보내고 HELLO_OK · 끊김 · 시간 초과(15초) 가운데 먼저 온 것을 본다.
template <class Stream>
Probe helloOver(asio::io_context& io, Stream& s, const std::string& token) {
  Probe out;
  asio::error_code ec;
  asio::write(s, asio::buffer(proto::encodeJson(proto::MsgType::Hello, 0, {{"token", token}, {"client", "nvr-itest/0.1"}})), ec);
  proto::Decoder dec;
  std::vector<uint8_t> buf(16 * 1024);
  std::function<void()> read = [&] {
    s.async_read_some(asio::buffer(buf), [&](asio::error_code rec, size_t n) {
      if (rec) {
        out.closed = true;
        return;
      }
      dec.feed(buf.data(), n);
      while (auto m = dec.next()) {
        out.message = true;
        if (m->header.type == proto::MsgType::HelloOk) out.hello_ok = true;
      }
      if (!out.hello_ok) read();
    });
  };
  read();
  io.restart();
  io.run_for(15s);
  return out;
}

tcp::endpoint loopback(uint16_t port) { return {asio::ip::make_address("127.0.0.1"), port}; }

class MediaTlsServer : public ::testing::Test {
 protected:
  void SetUp() override {
    srv_ = std::make_unique<ServerProcess>(tmp_.path() / "srv");
    ASSERT_NO_THROW(srv_->start());
    ASSERT_TRUE(waitUntil([&] { return !(token_ = srv_->login(kAdminUser, kAdminPw)).empty(); }, 30s)) << srv_->output();
  }

  nvr::test::TempDir tmp_;
  std::unique_ptr<ServerProcess> srv_;
  std::string token_;
};

}  // namespace

TEST_F(MediaTlsServer, PlainHelloIsRefused) {
  asio::io_context io;
  tcp::socket s(io);
  s.connect(loopback(srv_->mediaPort()));
  const Probe p = helloOver(io, s, token_);
  EXPECT_FALSE(p.hello_ok) << "Media 포트가 평문 HELLO 를 받았다";
  EXPECT_FALSE(p.message);  // ERROR 도 평문으로 답하지 않는다
  EXPECT_TRUE(p.closed);
}

TEST_F(MediaTlsServer, HelloWorksOverTls12OrNewerWithServerCertificate) {
  asio::io_context io;
  asio::ssl::context ctx(asio::ssl::context::tls_client);
  ctx.set_verify_mode(asio::ssl::verify_peer);
  ctx.load_verify_file(nvr::test::utf8Path(testCert().cert));
  asio::ssl::stream<tcp::socket> s(io, ctx);
  s.set_verify_callback(asio::ssl::host_name_verification("127.0.0.1"));
  s.next_layer().connect(loopback(srv_->mediaPort()));
  asio::error_code ec;
  s.handshake(asio::ssl::stream_base::client, ec);
  ASSERT_FALSE(ec) << ec.message();
  EXPECT_GE(SSL_version(s.native_handle()), TLS1_2_VERSION);
  EXPECT_TRUE(helloOver(io, s, token_).hello_ok);
}

TEST_F(MediaTlsServer, Tls11ClientIsRefusedByTheServer) {
  asio::io_context io;
  asio::ssl::context ctx(asio::ssl::context::tls_client);
  ctx.set_verify_mode(asio::ssl::verify_none);
  // 클라이언트 쪽이 먼저 거절하지 않게 낮춘다 — 거절은 서버가 보낸 경보여야 한다.
  SSL_CTX_set_security_level(ctx.native_handle(), 0);
  ASSERT_EQ(SSL_CTX_set_min_proto_version(ctx.native_handle(), TLS1_1_VERSION), 1);
  ASSERT_EQ(SSL_CTX_set_max_proto_version(ctx.native_handle(), TLS1_1_VERSION), 1);
  asio::ssl::stream<tcp::socket> s(io, ctx);
  s.next_layer().connect(loopback(srv_->mediaPort()));
  asio::error_code ec;
  s.handshake(asio::ssl::stream_base::client, ec);
  ASSERT_TRUE(ec);
  EXPECT_EQ(ERR_GET_REASON(static_cast<unsigned long>(ec.value())), SSL_R_TLSV1_ALERT_PROTOCOL_VERSION) << ec.message();
}

// 알리는 Media 주소의 호스트는 클라이언트가 쓴 이름이다 — 인증서 SAN 에 있는 이름일 때만(아니면 요청이 닿은 서버 주소).
// 클라이언트는 이 이름이 로그인한 호스트와 같아야 확인한 지문을 Media 에 물려준다.
TEST_F(MediaTlsServer, MediaUrlFollowsTheHostTheClientUsedWhenCertificateCoversIt) {
  auto cam = http(srv_->apiPort(), "POST", "/api/v1/cameras", token_, {{"name", "주소"}, {"host", "127.0.0.1"}});
  ASSERT_EQ(cam.status, 201) << cam.body.dump();
  const std::string id = cam.body["id"];
  auto urls = [&](const httplib::Headers& h) {
    auto one = http(srv_->apiPort(), "GET", "/api/v1/cameras/" + id + "/media-endpoint?mode=live", token_, nullptr, h);
    auto many = http(srv_->apiPort(), "POST", "/api/v1/media-endpoints", token_, {{"mode", "live"}, {"cameras", {id}}}, h);
    EXPECT_EQ(one.status, 200) << one.body.dump();
    EXPECT_EQ(many.status, 200) << many.body.dump();
    const std::string a = one.body["endpoints"][0]["url"], b = many.body["items"][0]["endpoints"][0]["url"];
    EXPECT_EQ(a, b);
    return a;
  };
  const std::string port = ":" + std::to_string(srv_->mediaPort());
  EXPECT_EQ(urls({}), "tls://127.0.0.1" + port);
  EXPECT_EQ(urls({{"Host", "localhost:" + std::to_string(srv_->apiPort())}}), "tls://localhost" + port);
  for (const char* bad : {"evil.example", "evil.example:443", "127.0.0.9", "[::1]"})
    EXPECT_EQ(urls({{"Host", bad}}), "tls://127.0.0.1" + port) << bad;
}

TEST(MediaTlsServerStart, WithoutCertificateNeverFallsBackToPlain) {
  nvr::test::TempDir tmp;
  const fs::path dir = tmp.path() / "srv";
  ServerProcess srv(dir);  // 설정만 쓴다 — start 는 인증서를 넣으므로 부르지 않는다
  std::vector<std::string> args = {"--config", nvr::test::utf8Path(dir / "nvr-server.json")};
  const bool dev = nvr::Edition::current().isDev();
  if (dev) args.insert(args.end(), {"--data-dir", nvr::test::utf8Path(srv.dataDir())});
  nvr::test::Process p(fs::path(NVR_SERVER_EXE), args, dir / "no-cert.out");
  if (!dev) {
    EXPECT_EQ(p.wait(120000), 1);
    const auto lines = srv.logLines();
    EXPECT_TRUE(std::any_of(lines.begin(), lines.end(),
                            [](const json& l) { return l.value("event", "") == "server.tls_no_certificate"; }));
    return;
  }
  asio::io_context io;
  ASSERT_TRUE(waitUntil(
      [&] {
        tcp::socket s(io);
        asio::error_code ec;
        s.connect(loopback(srv.mediaPort()), ec);
        return !ec || !p.running();
      },
      60s));
  ASSERT_TRUE(p.running());
  tcp::socket plain(io);
  plain.connect(loopback(srv.mediaPort()));
  const Probe probe = helloOver(io, plain, "no-such-token");
  EXPECT_FALSE(probe.message);
  EXPECT_TRUE(probe.closed);
  asio::ssl::context ctx(asio::ssl::context::tls_client);
  ctx.set_verify_mode(asio::ssl::verify_none);  // 서버가 방금 만든 자체 서명 인증서다
  asio::ssl::stream<tcp::socket> s(io, ctx);
  s.next_layer().connect(loopback(srv.mediaPort()));
  asio::error_code ec;
  s.handshake(asio::ssl::stream_base::client, ec);
  EXPECT_FALSE(ec) << ec.message();
}
