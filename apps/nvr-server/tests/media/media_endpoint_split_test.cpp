// 노드를 넘는 재생 endpoint(PRD R7.5 · R7.10 시험 9 · H4-4): media-endpoint?mode=playback 은 녹화 위치 표로 구간을 나눠
// 노드마다 endpoint 를 주고, 티켓은 그 노드의 키로(노드마다 aud 가 다르다, R19.6) 받는다. 겹치는 구간은
// ① 닿는 노드 ② closed ③ 그 시각의 Active ④ node_id 순으로 고르고 나머지는 alternates.
#include <gtest/gtest.h>

#include <set>

#include "media/endpoint_routes.h"
#include "media_env.h"

using namespace mediatest;

namespace {

class MediaEndpointSplitTest : public MediaServerTest {
 protected:
  void SetUp() override {
    MediaServerTest::SetUp();
    api_ = std::make_unique<api::ApiServer>(*auth_);
    media::EndpointOptions o{"tls://a:7081", "node-a", {}, [this] { return auth_->permEpoch(); }};
    o.locations = [this](const std::string& cam, int64_t from, int64_t to) {
      asked_ = {cam, from, to};
      return cam == kCamA ? locations_ : std::vector<media::PlaybackLocation>{};
    };
    o.node_media_url = [](const std::string& node) { return "tls://" + node.substr(5) + ":7081"; };
    o.peer_ticket = [this](const std::string& node, const json& body) -> std::optional<std::string> {
      peer_asked_.push_back({node, body});
      if (!reachable_.count(node)) return std::nullopt;
      return media::issuePeerTicket(body, peer_keys_, 5);  // 그 노드가 자기 키로 낸다
    };
    media::registerEndpointRoutes(*api_, *perms_, tickets_, o);
    ASSERT_TRUE(api_->start("127.0.0.1", nvr::test::allocatePort()));
  }
  void TearDown() override {
    if (api_) api_->stop();
    MediaServerTest::TearDown();
  }

  json playback(int64_t from, int64_t to) {
    httplib::Client http("127.0.0.1", api_->port());
    auto r = http.Get("/api/v1/cameras/" + kCamA + "/media-endpoint?mode=playback&from=" + std::to_string(from) +
                          "&to=" + std::to_string(to),
                      httplib::Headers{{"Authorization", "Bearer " + watcher_}});
    EXPECT_TRUE(r && r->status == 200) << (r ? r->body : "no reply");
    return r ? json::parse(r->body, nullptr, false) : json();
  }

  std::unique_ptr<api::ApiServer> api_;
  std::vector<media::PlaybackLocation> locations_;
  std::set<std::string> reachable_;
  std::vector<std::pair<std::string, json>> peer_asked_;
  std::tuple<std::string, int64_t, int64_t> asked_;
  media::StaticTicketKeys peer_keys_{std::vector<uint8_t>(32, 0x22)};
  const int64_t t0_ = nvr::nowUs() - kHour / 2;  // 재생 제한(2시간) 안
};

TEST_F(MediaEndpointSplitTest, PlaybackEndpointsSplitByLocation) {
  // A 가 Active 로 녹화하다 B 로 넘어갔다(R7.10 시험 9 — A 구간과 B 구간이 섞인 범위)
  locations_ = {{"node-a", t0_, t0_ + 10 * kSec, true, true}, {"node-b", t0_ + 10 * kSec, t0_ + 20 * kSec, true, false}};
  reachable_ = {"node-b"};
  const json r = playback(t0_ - 5 * kSec, t0_ + 25 * kSec);
  EXPECT_EQ(std::get<0>(asked_), kCamA);
  ASSERT_EQ(r["endpoints"].size(), 2u) << r.dump();
  const json& a = r["endpoints"][0];
  const json& b = r["endpoints"][1];
  EXPECT_EQ(a["node_id"], "node-a");
  EXPECT_EQ(a["url"], "tls://a:7081");
  EXPECT_EQ(b["node_id"], "node-b");
  EXPECT_EQ(b["url"], "tls://b:7081");
  // 이어 붙일 수 있게 빈틈 없이 요청 구간을 덮는다(녹화가 없는 틈은 앞 endpoint 에)
  EXPECT_EQ(a["from_us"], t0_ - 5 * kSec);
  EXPECT_EQ(a["to_us"], t0_ + 10 * kSec);
  EXPECT_EQ(b["from_us"], t0_ + 10 * kSec);
  EXPECT_EQ(b["to_us"], t0_ + 25 * kSec);
  EXPECT_TRUE(a["alternates"].empty());
  ASSERT_TRUE(a["ticket"].is_string());
  ASSERT_TRUE(b["ticket"].is_string());
  EXPECT_EQ(r["ticket"], a["ticket"]);  // 옛 클라이언트(맨 위 ticket · 첫 endpoint)도 그대로 붙는다

  // 위치 표가 비면(한 노드 · H4-2 전 녹화) 자기 endpoint 하나 — 지금과 같다
  locations_.clear();
  const json one = playback(t0_, t0_ + 10 * kSec);
  ASSERT_EQ(one["endpoints"].size(), 1u);
  EXPECT_EQ(one["endpoints"][0]["node_id"], "node-a");
  EXPECT_EQ(one["endpoints"][0]["ticket"], one["ticket"]);
}

TEST_F(MediaEndpointSplitTest, OverlapPicksReachableThenClosed) {
  const auto pick = [&](std::vector<media::PlaybackLocation> l) {
    locations_ = std::move(l);
    const json r = playback(t0_, t0_ + 30 * kSec);
    EXPECT_EQ(r["endpoints"].size(), 1u) << r.dump();
    json alts = json::array();
    for (const auto& x : r["endpoints"][0]["alternates"]) {
      EXPECT_TRUE(x["ticket"].is_string());
      EXPECT_EQ(x["url"], "tls://" + x["node_id"].get<std::string>().substr(5) + ":7081");
      alts.push_back(x["node_id"]);
    }
    return std::make_pair(r["endpoints"][0]["node_id"].get<std::string>(), alts);
  };
  const int64_t s = t0_, e = t0_ + 30 * kSec;
  reachable_ = {"node-c"};
  // ① 닿는 노드 — node-b 는 닿지 않는다(alternates 에도 넣지 않는다)
  EXPECT_EQ(pick({{"node-b", s, e, true, true}, {"node-c", s, e, false, false}}), std::make_pair(std::string("node-c"), json::array()));
  // ② 무결성 검증을 통과한 쪽(closed) — 열린(녹화 중) 자기 구간보다 닫힌 다른 노드 구간
  EXPECT_EQ(pick({{"node-a", s, -1, false, true}, {"node-c", s, e, true, false}}), std::make_pair(std::string("node-c"), json{"node-a"}));
  // ③ 그 시각의 Active
  EXPECT_EQ(pick({{"node-a", s, e, true, false}, {"node-c", s, e, true, true}}), std::make_pair(std::string("node-c"), json{"node-a"}));
  // ④ node_id 순
  EXPECT_EQ(pick({{"node-c", s, e, true, false}, {"node-a", s, e, true, false}}), std::make_pair(std::string("node-a"), json{"node-c"}));
  // 닿는 노드가 없는 구간은 고르지 않는다 — 앞 endpoint 가 덮는다(타임라인은 elsewhere)
  locations_ = {{"node-a", s, s + 10 * kSec, true, true}, {"node-b", s + 10 * kSec, e, true, false}};
  const json r = playback(s, e);
  ASSERT_EQ(r["endpoints"].size(), 1u) << r.dump();
  EXPECT_EQ(r["endpoints"][0]["node_id"], "node-a");
  EXPECT_EQ(r["endpoints"][0]["to_us"], e);
}

TEST_F(MediaEndpointSplitTest, TicketAudPerNode) {
  // A · B · A · B 로 오갔다 — 노드마다 한 번만 묻는다
  locations_ = {{"node-a", t0_, t0_ + 10 * kSec, true, true},
                {"node-b", t0_ + 10 * kSec, t0_ + 20 * kSec, true, true},
                {"node-a", t0_ + 20 * kSec, t0_ + 30 * kSec, true, true},
                {"node-b", t0_ + 30 * kSec, t0_ + 40 * kSec, true, true}};
  reachable_ = {"node-b"};
  const json r = playback(t0_, t0_ + 40 * kSec);
  ASSERT_EQ(r["endpoints"].size(), 4u) << r.dump();
  ASSERT_EQ(peer_asked_.size(), 1u);
  EXPECT_EQ(peer_asked_[0].first, "node-b");

  const auto now = nvr::nowUs();
  const std::string ta = r["endpoints"][0]["ticket"], tb = r["endpoints"][1]["ticket"];
  EXPECT_EQ(r["endpoints"][2]["ticket"], ta);
  EXPECT_EQ(r["endpoints"][3]["ticket"], tb);
  // 자기 티켓은 자기 키로만, B 의 티켓은 B 의 키로만 검증된다(aud 가 노드마다 다르다)
  EXPECT_TRUE(media::verifyTicket(ta, tickets_.current(), now));
  EXPECT_FALSE(media::verifyTicket(ta, peer_keys_.current(), now));
  EXPECT_FALSE(media::verifyTicket(tb, tickets_.current(), now));
  const auto b = media::verifyTicket(tb, peer_keys_.current(), now);
  ASSERT_TRUE(b);
  EXPECT_EQ(b->user, "u-watch");
  EXPECT_EQ(b->session, sessionOf(watcher_));
  EXPECT_EQ(b->camera, kCamA);
  EXPECT_EQ(b->ops, perm::PLAYBACK);
  EXPECT_EQ(b->from_us, t0_);
  EXPECT_EQ(b->to_us, t0_ + 40 * kSec);
  EXPECT_EQ(b->rv, 5);  // rv 는 받는 노드의 perm_epoch
  EXPECT_LE(b->exp_us, now + 60 * kSec);

  // 노드 간 요청이 틀리면 티켓을 내지 않는다
  EXPECT_FALSE(media::issuePeerTicket(json{{"u", "x"}}, peer_keys_, 5));
  EXPECT_FALSE(media::issuePeerTicket(json::array(), peer_keys_, 5));
}

}  // namespace
