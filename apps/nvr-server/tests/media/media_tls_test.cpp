// Media TLS · 연결 상한 · HELLO/OPEN 계약 시험. 시험용 자체 서명 인증서(nvrtls CertStore)로 루프백한다.
// 시간 관련(5초 HELLO 마감 · 6초 무응답 · 60초 차단)은 조건 대기와 넉넉한 상한으로 본다.
#include <gtest/gtest.h>

#include <nvrtls/cert_store.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "media_env.h"

using namespace mediatest;

namespace {

// 자체 서명은 키를 감싸지 않는다 — CertStore 생성자만 채운다.
struct NoWrap : nvr::tls::IKeyWrap {
  std::vector<uint8_t> wrap(std::span<const uint8_t> plain) override { return {plain.begin(), plain.end()}; }
  kcrypto::SecretBytes unwrap(std::span<const uint8_t> wrapped) override {
    kcrypto::SecretBytes out(wrapped.size());
    std::copy(wrapped.begin(), wrapped.end(), out.data());
    return out;
  }
};

uint32_t playbackSubId(uint32_t parent, uint32_t i = 0) { return 0x80000000u + parent * 16 + i; }

class MediaTlsTest : public MediaServerTest {
 protected:
  std::shared_ptr<nvr::tls::TlsProvider> tlsProvider() override {
    NoWrap wrap;
    nvr::tls::CertStore store(dir_.path() / "tls", wrap);
    auto bundle = store.selfSign({"localhost", {"localhost", "127.0.0.1"}}, 30);
    nvr::tls::TlsConfig server_cfg;
    server_cfg.cert_pem = bundle.chain_pem;
    server_cfg.key_pem = std::move(bundle.key_pem);
    nvr::tls::TlsConfig client_cfg;
    client_cfg.ca_pem = bundle.chain_pem;  // 자체 서명 인증서를 그대로 신뢰한다
    client_ = nvr::tls::TlsProvider::create(client_cfg);
    return nvr::tls::TlsProvider::create(server_cfg);
  }
  asio::ssl::context* tls() { return &client_->asioClientContext(); }

  std::string ticket(const std::string& user, const std::string& cam, uint32_t ops, int64_t from = 0, int64_t to = 0) {
    return media::issueTicket({user, cam, ops, from, to, nvr::nowUs() + 60 * kSec}, tickets_.current());
  }
  static bool isError(const proto::Message& m, uint32_t sid) {
    return m.header.type == proto::MsgType::Error && m.json()["stream_id"] == sid;
  }
  // 토큰 버킷(초당 100 · 순간 200)에 걸리지 않게 초당 약 80건으로 보낸다.
  static void paced(Client& c, proto::MsgType t, const json& j) {
    c.send(t, j);
    std::this_thread::sleep_for(12ms);
  }

  std::shared_ptr<nvr::tls::TlsProvider> client_;
};

}  // namespace

TEST_F(MediaTlsTest, TlsLoopbackHelloOkCarriesContractAndStreams) {
  feedGop(kCamA, 1);
  Client c(server_->port(), tls());
  c.send(proto::MsgType::Hello, {{"proto", 1}, {"token", admin_}, {"client", "nvr-test/0.1"}});
  auto ok = c.next(proto::MsgType::HelloOk);
  ASSERT_TRUE(ok);
  const json h = ok->json();
  EXPECT_FALSE(h["session"].get<std::string>().empty());
  EXPECT_EQ(h["proto"], 1);
  EXPECT_EQ(h["node_id"], "node-1");
  EXPECT_EQ(h["epoch"], 7);
  EXPECT_TRUE(h["versions"].is_object());
  EXPECT_EQ(h["limits"]["max_streams"], 256);
  EXPECT_EQ(h["limits"]["max_c2s_payload"], 65536);

  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
  EXPECT_TRUE(c.next(proto::MsgType::StreamInfo));
  auto f = c.next(proto::MsgType::Frame);
  ASSERT_TRUE(f);
  EXPECT_EQ(f->header.stream_id, 1u);

  // 평문 클라이언트는 TLS 서버와 말할 수 없다 — HELLO_OK 없이 끊긴다.
  Client plain(server_->port());
  plain.send(proto::MsgType::Hello, {{"proto", 1}, {"token", admin_}});
  EXPECT_TRUE(plain.waitClosed(15s));
  EXPECT_FALSE(plain.next(proto::MsgType::HelloOk, 0ms));
}

TEST_F(MediaTlsTest, UnsupportedProtoIsFatal) {
  Client c(server_->port(), tls());
  c.send(proto::MsgType::Hello, {{"proto", 2}, {"token", admin_}});
  auto e = c.next(proto::MsgType::Error);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["code"], "unsupported");
  EXPECT_EQ(e->json()["fatal"], true);
  EXPECT_EQ(e->json()["details"]["what"], "proto");
  EXPECT_TRUE(c.waitClosed());
}

TEST_F(MediaTlsTest, NoHelloWithin5sIsDisconnected) {
  const auto t0 = std::chrono::steady_clock::now();
  Client c(server_->port(), tls());
  ASSERT_TRUE(c.waitClosed(20s));
  EXPECT_GE(std::chrono::steady_clock::now() - t0, 4s);
  EXPECT_FALSE(c.next(proto::MsgType::Error, 0ms));  // timeout 은 ERROR 없이 닫는다
}

TEST_F(MediaTlsTest, NinthUnauthenticatedConnectionFromSameIpIsRejected) {
  // TCP 만 붙고 핸드셰이크도 HELLO 도 하지 않는 연결 8개
  asio::io_context io;
  std::vector<std::unique_ptr<asio::ip::tcp::socket>> idle;
  for (int i = 0; i < 8; ++i) {
    idle.push_back(std::make_unique<asio::ip::tcp::socket>(io));
    idle.back()->connect({asio::ip::make_address("127.0.0.1"), server_->port()});
  }
  EXPECT_ANY_THROW(Client(server_->port(), tls()));  // 수락 즉시 닫혀 핸드셰이크가 실패한다

  // 하나를 닫으면 자리가 난다(서버가 닫힘을 알아챌 때까지 기다린다).
  idle.front()->close();
  std::unique_ptr<Client> c;
  ASSERT_TRUE(waitUntil(
      [&] {
        try {
          c = std::make_unique<Client>(server_->port(), tls());
          return true;
        } catch (const std::exception&) {
          return false;
        }
      },
      10s));
  EXPECT_TRUE(c->hello(admin_));
}

TEST_F(MediaTlsTest, OversizedMessagesCloseTheConnection) {
  // 인증 전 4 KiB 상한 — 5 KiB HELLO 는 응답 없이 끊긴다.
  Client pre(server_->port(), tls());
  pre.send(proto::MsgType::Hello, {{"proto", 1}, {"token", std::string(5 * 1024, 'x')}});
  EXPECT_TRUE(pre.waitClosed());
  EXPECT_FALSE(pre.next(proto::MsgType::HelloOk, 0ms));

  // 인증 뒤 64 KiB 상한 — 넘으면 payload_too_large 뒤 끊긴다.
  Client post(server_->port(), tls());
  ASSERT_TRUE(post.hello(admin_));
  post.send(proto::MsgType::Control, {{"stream_id", 1}, {"op", std::string(65 * 1024, 'x')}});
  auto e = post.next(proto::MsgType::Error);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["code"], "payload_too_large");
  EXPECT_EQ(e->json()["fatal"], true);
  EXPECT_EQ(e->json()["details"]["limit"], 65536);
  EXPECT_TRUE(post.waitClosed());
}

TEST_F(MediaTlsTest, OneTicketConnectionOpensTwoCamerasWithPerOpenTickets) {
  const int64_t t0 = nvr::dayStartUs("20261020") + 9 * kHour;
  synth_->write(kCamC, t0, 20);
  feedGop(kCamA, 1);
  feedGop(kCamC, 1);
  Client c(server_->port(), tls());
  // HELLO 티켓은 연결 사용자(u-watch)만 정한다.
  c.send(proto::MsgType::Hello, {{"proto", 1}, {"ticket", ticket("u-watch", kCamA, perm::LIVE)}});
  ASSERT_TRUE(c.next(proto::MsgType::HelloOk));

  // 관제 프로파일은 카메라 C 에 권한이 없지만, OPEN 마다 그 카메라의 티켓을 실으면 티켓으로 판정한다.
  c.send(proto::MsgType::OpenLive,
         {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}, {"ticket", ticket("u-watch", kCamA, perm::LIVE)}});
  c.send(proto::MsgType::OpenLive,
         {{"stream_id", 2}, {"camera", kCamC}, {"stream", "sub"}, {"ticket", ticket("u-watch", kCamC, perm::LIVE)}});
  // 두 스트림은 서로 다른 구독 스레드가 보내므로 STREAM_INFO 순서는 정해져 있지 않다.
  std::set<uint32_t> infos;
  while (infos.size() < 2) {
    auto info = c.next([](const proto::Message& m) {
      return (m.header.type == proto::MsgType::StreamInfo && (m.header.stream_id == 1 || m.header.stream_id == 2)) ||
             m.header.type == proto::MsgType::Error;
    });
    ASSERT_TRUE(info) << infos.size();
    ASSERT_EQ(info->header.type, proto::MsgType::StreamInfo) << info->json().dump();
    infos.insert(info->header.stream_id);
  }

  // 재생은 tickets{cam} 으로
  c.send(proto::MsgType::OpenPlayback,
         {{"stream_id", 3},
          {"cameras", {kCamC}},
          {"start_us", t0 + kSec},
          {"tickets", {{kCamC, ticket("u-watch", kCamC, perm::PLAYBACK, t0, t0 + 20 * kSec)}}}});
  auto pinfo = c.next([](const proto::Message& m) {
    return (m.header.type == proto::MsgType::StreamInfo && m.header.stream_id == playbackSubId(3)) ||
           m.header.type == proto::MsgType::Error;
  });
  ASSERT_TRUE(pinfo);
  ASSERT_EQ(pinfo->header.type, proto::MsgType::StreamInfo) << pinfo->json().dump();
}

TEST_F(MediaTlsTest, OpenWithOtherUsersOrForgedTicketIsRejected) {
  feedGop(kCamA, 1);
  Client c(server_->port(), tls());
  ASSERT_TRUE(c.hello(watcher_));
  c.send(proto::MsgType::OpenLive,
         {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}, {"ticket", ticket("u-admin", kCamA, perm::LIVE)}});
  auto e1 = c.next([](const proto::Message& m) { return isError(m, 1); });
  ASSERT_TRUE(e1);
  EXPECT_EQ(e1->json()["code"], "forbidden");
  EXPECT_EQ(e1->json()["fatal"], false);

  std::string forged = ticket("u-watch", kCamA, perm::LIVE);
  forged.back() = forged.back() == 'A' ? 'B' : 'A';
  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamA}, {"stream", "sub"}, {"ticket", forged}});
  auto e2 = c.next([](const proto::Message& m) { return isError(m, 2); });
  ASSERT_TRUE(e2);
  EXPECT_EQ(e2->json()["code"], "unauthorized");
  EXPECT_EQ(e2->json()["fatal"], false);

  // 스트림 오류일 뿐 연결은 그대로다 — 티켓 없는 OPEN 은 연결 사용자의 권한으로 열린다.
  c.send(proto::MsgType::OpenLive, {{"stream_id", 3}, {"camera", kCamA}, {"stream", "sub"}});
  auto info = c.next([](const proto::Message& m) {
    return (m.header.type == proto::MsgType::StreamInfo && m.header.stream_id == 3) ||
           m.header.type == proto::MsgType::Error;
  });
  ASSERT_TRUE(info);
  EXPECT_EQ(info->header.type, proto::MsgType::StreamInfo) << info->json().dump();
}

TEST_F(MediaTlsTest, StreamIdRangeAndStreamLimits) {
  Client c(server_->port(), tls());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 0x01000000}, {"camera", kCamC}, {"stream", "sub"}});
  auto bad = c.next([](const proto::Message& m) { return isError(m, 0x01000000); });
  ASSERT_TRUE(bad);
  EXPECT_EQ(bad->json()["code"], "bad_request");

  // prefetch 는 64 개까지
  for (uint32_t sid = 1; sid <= 64; ++sid)
    paced(c, proto::MsgType::OpenLive, {{"stream_id", sid}, {"camera", kCamC}, {"stream", "sub"}, {"prefetch", true}});
  paced(c, proto::MsgType::OpenLive, {{"stream_id", 65}, {"camera", kCamC}, {"stream", "sub"}, {"prefetch", true}});
  auto pe = c.next([](const proto::Message& m) { return m.header.type == proto::MsgType::Error; });
  ASSERT_TRUE(pe);
  EXPECT_EQ(pe->json()["stream_id"], 65);
  EXPECT_EQ(pe->json()["code"], "stream_limit");
  EXPECT_EQ(pe->json()["details"]["limit"], 64);

  // 열린 스트림은 256 개까지 — 257번째는 stream_limit
  for (uint32_t sid = 65; sid <= 256; ++sid)
    paced(c, proto::MsgType::OpenLive, {{"stream_id", sid}, {"camera", kCamC}, {"stream", "sub"}});
  paced(c, proto::MsgType::OpenLive, {{"stream_id", 257}, {"camera", kCamC}, {"stream", "sub"}});
  auto le = c.next([](const proto::Message& m) { return m.header.type == proto::MsgType::Error; }, 15s);
  ASSERT_TRUE(le);
  EXPECT_EQ(le->json()["stream_id"], 257);  // 앞의 256 개는 오류 없이 열렸다
  EXPECT_EQ(le->json()["code"], "stream_limit");
  EXPECT_EQ(le->json()["details"]["limit"], 256);
  EXPECT_EQ(le->json()["fatal"], false);

  // 하나를 닫으면 다시 열 수 있다. 구독 해제는 구독 스레드 256개를 깨우고 하나를 기다리므로 부하에서 느릴 수 있다.
  paced(c, proto::MsgType::Close, {{"stream_id", 256}});
  paced(c, proto::MsgType::OpenLive, {{"stream_id", 257}, {"camera", kCamC}, {"stream", "sub"}});
  paced(c, proto::MsgType::Ping, nullptr);
  auto after = c.next(
      [](const proto::Message& m) {
        return m.header.type == proto::MsgType::Error || m.header.type == proto::MsgType::Pong;
      },
      15s);
  ASSERT_TRUE(after) << "연결이 닫혔나: " << c.waitClosed(0ms);
  EXPECT_EQ(after->header.type, proto::MsgType::Pong) << after->json().dump();
}

TEST_F(MediaTlsTest, ClientMessageFloodIsRateLimited) {
  Client c(server_->port(), tls());
  ASSERT_TRUE(c.hello(admin_));
  // 순간 200건을 넘긴다. 끊긴 뒤의 쓰기는 실패해도 된다. 바쁜 PC 에서는 보내는 속도가 초당 보충량(100)에 가까워질
  // 수 있으므로 끊길 때까지 넉넉히 보낸다.
  int sent = 0;
  for (; sent < 10000 && !c.waitClosed(0ms); ++sent) c.send(proto::MsgType::Ping);
  int pongs = 0;
  auto e = c.next([&](const proto::Message& m) {
    pongs += m.header.type == proto::MsgType::Pong;
    return m.header.type == proto::MsgType::Error;
  });
  ASSERT_TRUE(e) << "sent " << sent << " pongs " << pongs;
  EXPECT_EQ(e->json()["code"], "rate_limited");
  EXPECT_EQ(e->json()["fatal"], true);
  EXPECT_TRUE(c.waitClosed());
}

TEST_F(MediaTlsTest, SilentClientIsDisconnectedAfter6sButPongKeepsAlive) {
  Client alive(server_->port(), tls());
  ASSERT_TRUE(alive.hello(admin_));
  Client silent(server_->port(), tls());
  ASSERT_TRUE(silent.hello(admin_));
  silent.setAutoPong(false);
  const auto t0 = std::chrono::steady_clock::now();

  EXPECT_TRUE(silent.next(proto::MsgType::Ping, 10s));  // 서버는 2초마다 PING 을 보낸다
  ASSERT_TRUE(silent.waitClosed(30s));
  EXPECT_GE(std::chrono::steady_clock::now() - t0, 5s);

  // PONG 으로 답한 연결은 같은 시간이 지나도 살아 있다.
  alive.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
  alive.send(proto::MsgType::Ping);
  auto pong = alive.next(proto::MsgType::Pong);
  EXPECT_TRUE(pong);
}

TEST_F(MediaTlsTest, RepeatedHelloFailuresBlockTheIp) {
  for (int i = 0; i < 10; ++i) {
    Client c(server_->port(), tls());
    c.send(proto::MsgType::Hello, {{"proto", 1}, {"token", "not-a-token"}});
    auto e = c.next(proto::MsgType::Error);
    ASSERT_TRUE(e) << i;
    EXPECT_EQ(e->json()["code"], "unauthorized");
    EXPECT_EQ(e->json()["fatal"], true);
    ASSERT_TRUE(c.waitClosed()) << i;
  }
  // 1분 안 10회 — 그 IP 의 새 연결은 60초 동안 수락 즉시 닫힌다(올바른 토큰이어도).
  EXPECT_ANY_THROW(Client(server_->port(), tls()));
}
