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
#include <utility>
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
    // 발급처(media-endpoint)와 같이 rv = 지금 perm_epoch 를 싣는다(결정 Q — rv 가 없거나 다르면 지금 권한으로 다시 판정).
    return media::issueTicket({user, cam, ops, from, to, nvr::nowUs() + 60 * kSec, sessionOf(watcher_), auth_->permEpoch()},
                              tickets_.current());
  }
  static bool isError(const proto::Message& m, uint32_t sid) {
    return m.header.type == proto::MsgType::Error && m.json()["stream_id"] == sid;
  }
  // 서버의 C→S 토큰 버킷(초당 100 · 순간 200)을 부하 · 시계 속도와 상관없이 넘지 않게 보낸다.
  // 버킷은 서버가 메시지를 '처리한' 때를 기준으로 채워진다 — 서버가 부하로 멈췄다가 쌓인 것을 몰아 처리하면 보낸 간격과
  // 무관하게 순간 상한을 넘는다(고정 sleep 으로 속도를 맞추던 예전 시험이 동시 실행 때 rate_limited 로 끊긴 까닭).
  // 그래서 묶음 끝에 PING 을 붙여 PONG(= 앞의 것을 서버가 모두 처리했다)을 받은 뒤에만 다음 묶음을 보내고, 남은 토큰은
  // 'PONG 을 받은 뒤 다음 묶음을 보낼 때까지' 흐른 시간으로만 채워 센다. 이 시간은 서버가 두 묶음을 처리한 사이보다
  // 늘 짧으므로 이 셈은 서버 버킷보다 크지 않다.
  class PacedSender {
   public:
    explicit PacedSender(Client& c) : c_(c), acked_(std::chrono::steady_clock::now()) {}

    void send(proto::MsgType t, const json& j) {
      group_.emplace_back(t, j);
      if (group_.size() == kGroup) flush();
    }
    // 보낸 것을 서버가 모두 처리할 때까지 기다리고 그사이 받은 ERROR 들을 돌려준다. PONG 이 오지 않으면(끊김) nullopt.
    std::optional<std::vector<json>> sync() {
      if (!group_.empty()) flush();
      if (!ok_) return std::nullopt;
      return std::exchange(errors_, {});
    }

   private:
    // 서버 상한(200)보다 낮게 센다 — 클라이언트의 자동 PONG(서버 PING 2초마다)도 서버 토큰을 쓴다.
    static constexpr double kRate = 100, kBurst = 180;
    static constexpr size_t kGroup = 20;

    double tokensAt(std::chrono::steady_clock::time_point now) const {
      return std::min(kBurst, tokens_ + std::chrono::duration<double>(now - acked_).count() * kRate);
    }
    void flush() {
      const double need = static_cast<double>(group_.size()) + 1;  // + 묶음 끝 PING
      ok_ = ok_ && waitUntil([&] { return tokensAt(std::chrono::steady_clock::now()) >= need; }, 60s);
      tokens_ = tokensAt(std::chrono::steady_clock::now()) - need;
      for (const auto& [t, j] : group_) c_.send(t, j);
      group_.clear();
      c_.send(proto::MsgType::Ping);
      auto pong = c_.next(
          [&](const proto::Message& m) {
            if (m.header.type == proto::MsgType::Error) errors_.push_back(m.json());
            return m.header.type == proto::MsgType::Pong;
          },
          60s);  // 구독 해제는 구독 스레드를 모두 깨우고 기다리므로 부하에서 느릴 수 있다
      ok_ = ok_ && pong;
      acked_ = std::chrono::steady_clock::now();
    }

    Client& c_;
    std::vector<std::pair<proto::MsgType, json>> group_;
    std::vector<json> errors_;
    double tokens_ = kBurst;  // HELLO_OK 때 서버 버킷은 가득 찬다
    std::chrono::steady_clock::time_point acked_;
    bool ok_ = true;
  };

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
  // 판정에 쓰지 않는 대기 상한 — TLS 연결 · 스트림 스레드 · 재생 세그먼트 읽기가 부하(병렬 ctest · 동시 검사)로
  // 늦어도 조건이 맞으면 곧 돌아온다.
  constexpr auto kWait = 15s;
  Client c(server_->port(), tls());
  // HELLO 티켓은 연결 사용자(u-watch)만 정한다.
  c.send(proto::MsgType::Hello, {{"proto", 1}, {"ticket", ticket("u-watch", kCamA, perm::LIVE)}});
  ASSERT_TRUE(c.next(proto::MsgType::HelloOk, kWait));

  // 관제 프로파일은 카메라 C 에 권한이 없지만, OPEN 마다 그 카메라의 티켓을 실으면 티켓으로 판정한다.
  c.send(proto::MsgType::OpenLive,
         {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}, {"ticket", ticket("u-watch", kCamA, perm::LIVE)}});
  c.send(proto::MsgType::OpenLive,
         {{"stream_id", 2}, {"camera", kCamC}, {"stream", "sub"}, {"ticket", ticket("u-watch", kCamC, perm::LIVE)}});
  // 스트림마다 다른 스레드가 STREAM_INFO 를 보내므로 sid 2 가 먼저 올 수 있다 — 차례와 상관없이 둘 다 기다린다
  // (sid 1 을 차례로 기다리면 먼저 온 sid 2 를 버리고 시간 초과).
  std::set<uint32_t> infos;
  while (infos.size() < 2) {
    auto info = c.next([](const proto::Message& m) {
      return (m.header.type == proto::MsgType::StreamInfo && (m.header.stream_id == 1 || m.header.stream_id == 2)) ||
             m.header.type == proto::MsgType::Error;
    }, kWait);
    ASSERT_TRUE(info) << "받은 STREAM_INFO " << infos.size() << "개";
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
  }, kWait);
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
  PacedSender p(c);
  auto open = [&p](uint32_t sid, bool prefetch) {
    json j{{"stream_id", sid}, {"camera", kCamC}, {"stream", "sub"}};
    if (prefetch) j["prefetch"] = true;
    p.send(proto::MsgType::OpenLive, j);
  };
  open(0x01000000, false);
  // prefetch 는 64 개까지
  for (uint32_t sid = 1; sid <= 65; ++sid) open(sid, true);
  auto errs = p.sync();
  ASSERT_TRUE(errs) << "연결이 닫혔다";
  ASSERT_EQ(errs->size(), 2u) << json(*errs).dump();
  EXPECT_EQ((*errs)[0]["stream_id"], 0x01000000);
  EXPECT_EQ((*errs)[0]["code"], "bad_request");
  EXPECT_EQ((*errs)[1]["stream_id"], 65);
  EXPECT_EQ((*errs)[1]["code"], "stream_limit");
  EXPECT_EQ((*errs)[1]["details"]["limit"], 64);

  // 열린 스트림은 256 개까지 — 257번째는 stream_limit
  for (uint32_t sid = 65; sid <= 257; ++sid) open(sid, false);
  errs = p.sync();
  ASSERT_TRUE(errs) << "연결이 닫혔다";
  ASSERT_EQ(errs->size(), 1u) << json(*errs).dump();  // 앞의 256 개는 오류 없이 열렸다
  EXPECT_EQ((*errs)[0]["stream_id"], 257);
  EXPECT_EQ((*errs)[0]["code"], "stream_limit");
  EXPECT_EQ((*errs)[0]["details"]["limit"], 256);
  EXPECT_EQ((*errs)[0]["fatal"], false);

  // 하나를 닫으면 다시 열 수 있다.
  p.send(proto::MsgType::Close, {{"stream_id", 256}});
  open(257, false);
  errs = p.sync();
  ASSERT_TRUE(errs) << "연결이 닫혔다";
  EXPECT_TRUE(errs->empty()) << json(*errs).dump();
}

TEST_F(MediaTlsTest, ClientMessageFloodIsRateLimited) {
  Client c(server_->port(), tls());
  ASSERT_TRUE(c.hello(admin_));
  // 실제 시계 속도에 기대지 않는다: 순간 상한(200)을 크게 넘는 PING 1000건을 한 번의 쓰기로 묶어 보내 서버가 한꺼번에
  // 읽게 하고, ERROR 나 연결 종료가 올 때까지 되풀이한다(부하로 서버가 느려 버킷이 그새 차도 다음 묶음이 다시 넘긴다).
  std::vector<uint8_t> flood;
  for (int i = 0; i < 1000; ++i) {
    const auto ping = proto::encode(proto::MsgType::Ping, 0, {});
    flood.insert(flood.end(), ping.begin(), ping.end());
  }
  std::optional<proto::Message> e;
  bool closed = false;
  int floods = 0;
  for (const auto end = std::chrono::steady_clock::now() + 60s;
       !e && !closed && std::chrono::steady_clock::now() < end; ++floods) {
    c.sendRaw(flood);  // 끊긴 뒤의 쓰기는 실패해도 된다
    e = c.next(proto::MsgType::Error, 1s);
    closed = c.waitClosed(0ms);
  }
  if (!e) e = c.next(proto::MsgType::Error, 0ms);  // 닫힘을 먼저 보았어도 그 앞에 받아 둔 ERROR 가 있을 수 있다
  // 마지막 ERROR 는 RST 에 밀려 버려질 수 있다(Windows) — 그때는 연결 종료로 판정한다.
  ASSERT_TRUE(e || closed) << "묶음 " << floods << " 번을 보내도 제한되지 않았다";
  if (e) {
    EXPECT_EQ(e->json()["code"], "rate_limited");
    EXPECT_EQ(e->json()["fatal"], true);
    EXPECT_TRUE(c.waitClosed(30s));
  }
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

// H1-a(PRD R7.3 · R13): 노드가 임대를 잃으면(fenced) 새 HELLO 는 ERROR{node_fenced, active_url} fatal, 열린 연결의 새 OPEN 은
// 그 스트림만 node_fenced, 열린 연결은 fenced_media_grace_s 뒤 ERROR{node_fenced} fatal 로 닫는다.
TEST_F(MediaTlsTest, FencedNodeRejectsNewStreamsAndClosesOpenAfterGrace) {
  Client c(server_->port(), tls());
  ASSERT_TRUE(c.hello(admin_));
  server_->setFenced(true, std::chrono::milliseconds(800), "https://node-b:7443");
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamC}, {"stream", "sub"}});
  auto e = c.next([](const proto::Message& m) { return isError(m, 1); });
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["code"], "node_fenced");
  EXPECT_EQ(e->json()["fatal"], false);
  EXPECT_EQ(e->json()["details"]["active_url"], "https://node-b:7443");

  Client late(server_->port(), tls());
  late.send(proto::MsgType::Hello, {{"proto", 1}, {"token", admin_}});
  // HELLO 에 대한 첫 답이 ERROR 여야 한다 — HelloOk 뒤 유예 만료로 닫히는 것(같은 node_fenced fatal)과 가른다.
  auto le = late.next([](const proto::Message&) { return true; });
  ASSERT_TRUE(le);
  ASSERT_EQ(le->header.type, proto::MsgType::Error) << "HELLO 가 받아졌다";
  EXPECT_EQ(le->json()["code"], "node_fenced");
  EXPECT_EQ(le->json()["fatal"], true);
  EXPECT_TRUE(late.waitClosed());

  auto closing = c.next([](const proto::Message& m) { return isError(m, 0); }, std::chrono::seconds(10));
  ASSERT_TRUE(closing);
  EXPECT_EQ(closing->json()["code"], "node_fenced");
  EXPECT_EQ(closing->json()["fatal"], true);
  EXPECT_TRUE(c.waitClosed());
}

// 유예 안에 다시 Active 가 되면(fence 해제) 열린 연결을 닫지 않고, 새 스트림도 다시 받는다.
TEST_F(MediaTlsTest, FenceLiftedWithinGraceKeepsOpenConnection) {
  Client c(server_->port(), tls());
  ASSERT_TRUE(c.hello(admin_));
  server_->setFenced(true, std::chrono::milliseconds(600), "");
  server_->setFenced(false, std::chrono::milliseconds(600), "");
  EXPECT_FALSE(c.next(proto::MsgType::Error, std::chrono::milliseconds(1500)));  // 유예가 지나도 닫히지 않는다
  c.send(proto::MsgType::Ping);
  EXPECT_TRUE(c.next(proto::MsgType::Pong));
  Client again(server_->port(), tls());
  EXPECT_TRUE(again.hello(admin_));
}
