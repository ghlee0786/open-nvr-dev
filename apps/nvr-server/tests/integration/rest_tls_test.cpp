// REST 가 TLS 로만 열리고 요청 상한 · 오류 형식을 지킨다:
// 평문 HTTP 거절 · 2 MiB 본문 413 · 헤더 20 KiB 431 · 정상 HTTPS 로그인 · 오류 응답 code 가 오류 코드 표 안의 값.
#include <gtest/gtest.h>

#include <asio.hpp>
#include <asio/ssl.hpp>

#include "nvrcore/dto.h"
#include "server_env.h"

using namespace itest;

namespace {

// 요청 바이트를 TLS 로 그대로 보내고 서버가 연결을 닫을 때까지(최대 30초) 받은 응답. 핸드셰이크 실패면 "".
std::string rawTls(uint16_t port, const std::string& request) {
  asio::ssl::context ctx(asio::ssl::context::tls_client);
  ctx.load_verify_file(nvr::test::utf8Path(testCert().cert));
  ctx.set_verify_mode(asio::ssl::verify_peer);
  asio::io_context io;
  asio::ssl::stream<asio::ip::tcp::socket> s(io, ctx);
  s.next_layer().connect({asio::ip::make_address("127.0.0.1"), port});
  // 응답이 오지 않아도 시험이 멈추지 않게 받기 시간 제한(30초)을 건다.
#ifdef _WIN32
  const DWORD ms = 30000;
#else
  const timeval ms{30, 0};
#endif
  setsockopt(s.next_layer().native_handle(), SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ms), sizeof ms);
  asio::error_code ec;
  s.handshake(asio::ssl::stream_base::client, ec);
  if (ec) return {};
  asio::write(s, asio::buffer(request), ec);
  std::string out;
  char buf[4096];
  for (;;) {
    const size_t n = s.read_some(asio::buffer(buf), ec);
    out.append(buf, n);
    if (ec) break;
  }
  return out;
}

class RestTls : public ::testing::Test {
 protected:
  void SetUp() override {
    srv_ = std::make_unique<ServerProcess>(tmp_.path() / "srv");
    ASSERT_NO_THROW(srv_->start());
  }

  nvr::test::TempDir tmp_;
  std::unique_ptr<ServerProcess> srv_;
};

}  // namespace

TEST_F(RestTls, PlainHttpIsRefusedAndHttpsLoginWorks) {
  // 같은 포트에 평문 HTTP 로 물으면 TLS 레코드가 아니라 핸드셰이크가 깨지고 응답이 없다.
  httplib::Client plain("127.0.0.1", srv_->apiPort());
  plain.set_connection_timeout(5);
  plain.set_read_timeout(15);
  auto r = plain.Get("/api/v1/system/health");
  EXPECT_FALSE(r && r->status > 0) << (r ? r->body : "");

  json resp;
  const std::string token = srv_->login(kAdminUser, kAdminPw, &resp);
  ASSERT_FALSE(token.empty()) << resp.dump() << "\n" << srv_->output();
  EXPECT_EQ(http(srv_->apiPort(), "GET", "/api/v1/system/health", token).status, 200);
  // 노드 목록 · 로그의 자기 주소도 https 다.
  // 로그는 주 루프가 내보내므로 부하가 크면 늦게 보인다 — 나타날 때까지 기다린다.
  std::string api_url;
  EXPECT_TRUE(waitUntil(
      [&] {
        for (const auto& l : srv_->logLines())
          if (l.value("event", "") == "server.start") api_url = l.value("api", "");
        return !api_url.empty();
      },
      60s));
  EXPECT_EQ(api_url, srv_->url());
}

TEST_F(RestTls, BodyOver1MiBIs413PayloadTooLarge) {
  const std::string head =
      "POST /api/v1/auth/login HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n"
      "Content-Length: " + std::to_string(2 << 20) + "\r\n\r\n";
  // 서버는 Content-Length 만 보고 본문을 읽기 전에 답하고 닫는다. 본문을 쓰는 중에 닫히면 RST 가 받은 응답까지 버리므로
  // (Windows) 헤더만 보내고 응답을 읽는다.
  const std::string resp = rawTls(srv_->apiPort(), head);
  ASSERT_EQ(resp.rfind("HTTP/1.1 413", 0), 0u) << resp.substr(0, 200);
  const auto body = json::parse(resp.substr(resp.find("\r\n\r\n") + 4), nullptr, false);
  ASSERT_TRUE(body.is_object()) << resp;
  EXPECT_EQ(body["error"]["code"], "payload_too_large");
  EXPECT_EQ(body["error"]["details"]["limit"], 1 << 20);

  // 상한 안(1 MiB 바로 아래)은 받는다 — 로그인 본문이 틀렸다는 400/401 이지 413 이 아니다.
  const std::string big(1000 * 1000, ' ');
  auto ok = http(srv_->apiPort(), "POST", "/api/v1/auth/login", {}, {{"user", kAdminUser}, {"password", big}});
  EXPECT_NE(ok.status, 413);
  EXPECT_GT(ok.status, 0);
}

TEST_F(RestTls, Headers20KiBAre431) {
  // httplib 은 한 줄이 8 KiB 를 넘으면 먼저 400 을 내므로 5 KiB 헤더 네 개(합 20 KiB)로 보낸다.
  httplib::Headers h;
  for (int i = 0; i < 4; ++i) h.emplace("X-Pad-" + std::to_string(i), std::string(5 * 1024, 'a'));
  EXPECT_EQ(http(srv_->apiPort(), "GET", "/api/v1/system/health", {}, nullptr, h).status, 431);
  // 상한 안(합 12 KiB)은 통과해 인증 검사까지 간다.
  h.clear();
  for (int i = 0; i < 3; ++i) h.emplace("X-Pad-" + std::to_string(i), std::string(4 * 1024, 'a'));
  EXPECT_EQ(http(srv_->apiPort(), "GET", "/api/v1/system/health", {}, nullptr, h).status, 401);
}

TEST_F(RestTls, ErrorCodesAreFromTheErrorTable) {
  const uint16_t port = srv_->apiPort();
  const std::string admin = srv_->login(kAdminUser, kAdminPw);
  ASSERT_FALSE(admin.empty()) << srv_->output();
  const std::vector<Reply> errors = {
      http(port, "GET", "/api/v1/system/health"),                               // 토큰 없음
      http(port, "GET", "/api/v1/no-such-route", admin),                        // 등록되지 않은 경로
      http(port, "POST", "/api/v1/auth/login", {}, {{"user", kAdminUser}, {"password", "틀림"}}),
      http(port, "GET", "/api/v1/cameras/00000000-0000-4000-8000-000000000000", admin),
      http(port, "POST", "/api/v1/regions", admin, json::array({1, 2})),         // 필드 형식이 틀린 본문
      http(port, "PUT", "/api/v1/system/health", admin),                         // 없는 메서드
  };
  for (const auto& e : errors) {
    EXPECT_GE(e.status, 400) << e.body.dump();
    EXPECT_TRUE(nvr::dto::isErrorCode(e.code())) << e.status << " " << e.body.dump();
  }
}
