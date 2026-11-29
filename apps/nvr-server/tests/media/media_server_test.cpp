#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <mutex>
#include <thread>

#include "media/endpoint_routes.h"
#include "media_env.h"
#include "nvrcore/encoding.h"

using namespace mediatest;

TEST_F(MediaServerTest, WrongTokenIsUnauthorizedAndDisconnected) {
  Client c(server_->port());
  c.send(proto::MsgType::Hello, {{"token", "not-a-token"}, {"client", "nvr-test/0.1"}});
  auto e = c.next(proto::MsgType::Error);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["code"], "unauthorized");
  EXPECT_TRUE(c.waitClosed());

  Client early(server_->port());
  early.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "auto"}});
  auto e2 = early.next(proto::MsgType::Error);
  ASSERT_TRUE(e2);
  EXPECT_EQ(e2->json()["code"], "unauthorized");
  EXPECT_TRUE(early.waitClosed());
}

TEST_F(MediaServerTest, OpenLiveReceivesStreamInfoThenFramesFromLiveHub) {
  nvr::StreamParams params{nvr::Codec::H264, 640, 360, 15, kParams};
  hub_->onStreamInfo(kCamA, 1, params);
  feedGop(kCamA, 1);

  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "auto"}});
  auto info = c.next([](const proto::Message& m) { return m.header.type != proto::MsgType::Ping; });
  ASSERT_TRUE(info);
  ASSERT_EQ(info->header.type, proto::MsgType::StreamInfo);
  EXPECT_EQ(info->header.stream_id, 1u);
  auto ij = info->json();
  EXPECT_EQ(ij["stream_id"], 1);
  EXPECT_EQ(ij["camera"], kCamA);
  EXPECT_EQ(ij["codec"], "h264");
  EXPECT_EQ(ij["width"], 640);
  auto first = c.next(proto::MsgType::Frame);
  ASSERT_TRUE(first);
  auto fm = proto::decodeFrame(first->header, first->payload);
  ASSERT_TRUE(fm);
  EXPECT_TRUE(fm->first.frame_flags & proto::kFrameKey);
  EXPECT_EQ(fm->first.codec, nvr::Codec::H264);
  EXPECT_EQ(std::vector<uint8_t>(fm->second.begin(), fm->second.begin() + kParams.size()), kParams);
  // 라이브 FRAME 은 rx_us · tx_us 확장을 싣고, GOP 캐시의 오래된 프레임은 catch_up 이다.
  ASSERT_TRUE(fm->first.times);
  EXPECT_GT(fm->first.times->first, 0);
  EXPECT_GE(fm->first.times->second, fm->first.times->first);
  EXPECT_TRUE(fm->first.frame_flags & proto::kFrameCatchUp);
  EXPECT_EQ(ctl_.acq(kCamA, 1), 1);  // auto 는 sub(1)

  // 캐시의 마지막 프레임과 구독 뒤에 넣은 프레임은 catch_up 이 아니다.
  hub_->onFrame(kCamA, 1, liveFrame(30));
  std::vector<bool> catch_up{true};
  while (auto f = c.next(proto::MsgType::Frame, 2s)) {
    catch_up.push_back(proto::decodeFrame(f->header, f->payload)->first.frame_flags & proto::kFrameCatchUp);
    if (catch_up.size() == 31) break;
  }
  ASSERT_EQ(catch_up.size(), 31u);
  for (size_t i = 0; i < 29; ++i) EXPECT_TRUE(catch_up[i]) << i;
  EXPECT_FALSE(catch_up[29]);
  EXPECT_FALSE(catch_up[30]);

  // main 은 stream 0(녹화 채널)을 구독한다. StreamParams 가 없으면 key 프레임의 SPS/PPS 로 채운다.
  feedGop(kCamA, 0);
  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamA}, {"stream", "main"}});
  auto info2 = c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::StreamInfo && m.header.stream_id == 2;
  });
  ASSERT_TRUE(info2);
  EXPECT_FALSE(info2->json()["extradata"].get<std::string>().empty());
  EXPECT_TRUE(c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::Frame && m.header.stream_id == 2;
  }));
  EXPECT_EQ(ctl_.acq(kCamA, 0), 1);

  c.send(proto::MsgType::Close, {{"stream_id", 1}});
  EXPECT_TRUE(waitUntil([&] { return ctl_.rel(kCamA, 1) == 1; }));
  EXPECT_EQ(ctl_.rel(kCamA, 0), 0);

  c.send(proto::MsgType::Ping);
  EXPECT_TRUE(c.next(proto::MsgType::Pong));
}

TEST_F(MediaServerTest, LivePermissionFollowsProfileRegionInheritanceAndDeny) {
  feedGop(kCamA, 1);
  feedGop(kCamB, 1);
  feedGop(kCamC, 1);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));

  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamB}, {"stream", "auto"}});
  auto eb = errorFor(c, 2);
  ASSERT_TRUE(eb);
  EXPECT_EQ(eb->json()["code"], "forbidden");  // 지역으로 허용돼도 카메라 deny 가 이긴다

  c.send(proto::MsgType::OpenLive, {{"stream_id", 3}, {"camera", kCamC}, {"stream", "sub"}});
  auto ec = errorFor(c, 3);
  ASSERT_TRUE(ec);
  EXPECT_EQ(ec->json()["code"], "forbidden");  // 규칙 없음

  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "auto"}});
  auto ok = c.next([](const proto::Message& m) {
    return m.header.stream_id == 1 || m.header.type == proto::MsgType::Error;
  });
  ASSERT_TRUE(ok);
  EXPECT_EQ(ok->header.type, proto::MsgType::StreamInfo);  // 상위 지역 A 의 규칙을 하위 B 가 물려받는다
  EXPECT_TRUE(c.next(proto::MsgType::Frame));
  EXPECT_EQ(ctl_.acq(kCamB, 1), 0);
  EXPECT_EQ(ctl_.acq(kCamC, 1), 0);
}

TEST_F(MediaServerTest, PlaybackChecksPermissionAndPlaybackLimit) {
  const int64_t now = nvr::nowUs();
  synth_->write(kCamA, now - 2 * kHour + 60 * kSec, 120);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(watcher_));

  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 5}, {"cameras", {kCamA}}, {"start_us", now - 3 * kHour}, {"speed", 1.0}});
  auto lim = errorFor(c, 5);
  ASSERT_TRUE(lim);
  EXPECT_EQ(lim->json()["code"], "playback_limit");

  c.send(proto::MsgType::OpenPlayback,
         {{"stream_id", 6}, {"cameras", {kCamA, kCamB}}, {"start_us", now - kHour}, {"speed", 1.0}});
  auto fb = errorFor(c, 6);
  ASSERT_TRUE(fb);
  EXPECT_EQ(fb->json()["code"], "forbidden");

  const int64_t start = now - 2 * kHour + 70 * kSec;
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 7}, {"cameras", {kCamA}}, {"start_us", start}, {"speed", 1.0}});
  auto info = c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::StreamInfo || m.header.type == proto::MsgType::Error;
  });
  ASSERT_TRUE(info);
  ASSERT_EQ(info->header.type, proto::MsgType::StreamInfo);
  EXPECT_EQ(info->json()["stream_id"], 0x80000070u);  // 0x80000000 + 7 × 16 + 0
  EXPECT_EQ(info->json()["parent_stream_id"], 7);
  EXPECT_EQ(info->json()["camera"], kCamA);
  EXPECT_EQ(info->json()["display_from_us"], start);
  auto f = c.next(proto::MsgType::Frame);
  ASSERT_TRUE(f);
  EXPECT_EQ(f->header.stream_id, 0x80000070u);
  auto fm = proto::decodeFrame(f->header, f->payload);
  ASSERT_TRUE(fm);
  EXPECT_FALSE(fm->first.times);  // 재생 FRAME 은 시각 확장이 없다
  EXPECT_TRUE(fm->first.frame_flags & proto::kFrameKey);
  EXPECT_LE(fm->first.ts_us, start);
  EXPECT_GT(fm->first.ts_us, start - kSec);

  c.send(proto::MsgType::Control, {{"stream_id", 7}, {"op", "seek"}, {"value", now - 5 * kHour}});
  auto sl = errorFor(c, 7);
  ASSERT_TRUE(sl);
  EXPECT_EQ(sl->json()["code"], "playback_limit");

  c.send(proto::MsgType::Control, {{"stream_id", 7}, {"op", "speed"}, {"value", 8.0}});
  c.send(proto::MsgType::Control, {{"stream_id", 9}, {"op", "play"}});
  auto nf = errorFor(c, 9);
  ASSERT_TRUE(nf);
  EXPECT_EQ(nf->json()["code"], "not_found");
}

TEST_F(MediaServerTest, AdminPlaybackRunsToEndOfRecording) {
  const int64_t t0 = nvr::dayStartUs("20261020") + 9 * kHour;
  synth_->write(kCamA, t0, 12);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {kCamA}}, {"start_us", t0 + 8 * kSec}, {"speed", 4.0}});
  auto gap = c.next(proto::MsgType::Gap);
  ASSERT_TRUE(gap);
  EXPECT_TRUE(gap->json()["next_us"].is_null());
  auto eos = c.next([](const proto::Message& m) { return m.header.type == proto::MsgType::Eos && m.header.stream_id == 3; });
  ASSERT_TRUE(eos);
}

// ---------------------------------------------------------------- 미디어 티켓(PRD R19.5)

namespace {

std::string tamperLastChar(std::string s) {
  s.back() = s.back() == 'A' ? 'B' : 'A';
  return s;
}

// 앞부분(JSON)만 바꾸고 원래 서명을 붙인다.
std::string swapBody(const std::string& ticket, const std::string& other) {
  return other.substr(0, other.find('.')) + ticket.substr(ticket.find('.'));
}

}  // namespace

TEST(MediaTicket, IssueVerifyRoundTripAndErrors) {
  ASSERT_EQ(kc_init(), KC_OK);
  const std::vector<uint8_t> key(32, 0x11), other_key(32, 0x22);
  const int64_t now = nvr::nowUs();
  media::MediaTicket t{"u1", kCamA, perm::LIVE | perm::PLAYBACK, now - kHour, now, now + 60 * kSec, "s1"};
  const auto s = media::issueTicket(t, key);
  EXPECT_EQ(s.find_first_of("+/="), std::string::npos);  // base64url, 채움 없음
  std::string err;
  auto v = media::verifyTicket(s, key, now, &err);
  ASSERT_TRUE(v) << err;
  EXPECT_EQ(v->user, "u1");
  EXPECT_EQ(v->camera, kCamA);
  EXPECT_EQ(v->ops, perm::LIVE | perm::PLAYBACK);
  EXPECT_EQ(v->from_us, now - kHour);
  EXPECT_EQ(v->to_us, now);
  EXPECT_EQ(v->session, "s1");

  EXPECT_FALSE(media::verifyTicket(tamperLastChar(s), key, now, &err));
  EXPECT_TRUE(err == "bad_signature" || err == "malformed") << err;
  t.camera = kCamC;
  EXPECT_FALSE(media::verifyTicket(swapBody(s, media::issueTicket(t, key)), key, now, &err));
  EXPECT_EQ(err, "bad_signature");
  EXPECT_FALSE(media::verifyTicket(s, other_key, now, &err));
  EXPECT_EQ(err, "bad_signature");
  EXPECT_FALSE(media::verifyTicket(s, key, now + 61 * kSec, &err));
  EXPECT_EQ(err, "expired");
  EXPECT_FALSE(media::verifyTicket("garbage", key, now, &err));
  EXPECT_EQ(err, "malformed");
}

// sid 가 없는 옛 형식 티켓은 서명이 맞아도 받지 않는다(R19.6).
TEST(MediaTicket, TicketWithoutSessionIsRejected) {
  ASSERT_EQ(kc_init(), KC_OK);
  const std::vector<uint8_t> key(32, 0x11);
  const int64_t now = nvr::nowUs();
  auto b64url = [](std::span<const uint8_t> d) {
    std::string s = nvr::base64Encode(d);
    while (!s.empty() && s.back() == '=') s.pop_back();
    for (char& c : s) c = c == '+' ? '-' : c == '/' ? '_' : c;
    return s;
  };
  for (json extra : {json::object(), json{{"sid", ""}}, json{{"sid", 7}}}) {
    json body{{"u", "u1"}, {"cam", kCamA}, {"ops", perm::LIVE}, {"from", 0}, {"to", 0}, {"exp", now + 60 * kSec}};
    body.update(extra);
    const std::string text = body.dump();
    const std::string head = b64url({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
    uint8_t sig[32];
    ASSERT_EQ(kc_hmac_sha256(key.data(), key.size(), reinterpret_cast<const uint8_t*>(head.data()), head.size(), sig), KC_OK);
    std::string err;
    EXPECT_FALSE(media::verifyTicket(head + "." + b64url(sig), key, now, &err)) << text;
    EXPECT_EQ(err, "no_session") << text;
  }
}

TEST_F(MediaServerTest, TicketHelloRejectsForgedExpiredAndOtherCamera) {
  const int64_t now = nvr::nowUs();
  const auto key = tickets_.current();
  media::MediaTicket live{"u-watch", kCamA, perm::LIVE, 0, 0, now + 60 * kSec, sessionOf(watcher_)};
  const auto good = media::issueTicket(live, key);

  auto expectRejected = [&](const std::string& ticket) {
    Client c(server_->port());
    c.send(proto::MsgType::Hello, {{"ticket", ticket}, {"client", "nvr-test/0.1"}});
    auto e = c.next(proto::MsgType::Error);
    ASSERT_TRUE(e);
    EXPECT_EQ(e->json()["code"], "unauthorized");
    EXPECT_TRUE(c.waitClosed());
  };
  expectRejected(tamperLastChar(good));  // 서명 위조
  media::MediaTicket other = live;
  other.camera = kCamC;
  expectRejected(swapBody(good, media::issueTicket(other, key)));            // 본문 바꿔치기
  expectRejected(media::issueTicket(live, std::vector<uint8_t>(32, 0x33)));  // 다른 키
  media::MediaTicket expired = live;
  expired.exp_us = now - 1;
  expectRejected(media::issueTicket(expired, key));  // 만료

  feedGop(kCamA, 1);
  Client c(server_->port());
  c.send(proto::MsgType::Hello, {{"ticket", good}, {"client", "nvr-test/0.1"}});
  ASSERT_TRUE(c.next(proto::MsgType::HelloOk));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamC}, {"stream", "auto"}});
  auto ec = errorFor(c, 2);
  ASSERT_TRUE(ec);
  EXPECT_EQ(ec->json()["code"], "forbidden");  // 티켓의 카메라가 아니다
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {kCamA}}, {"start_us", now - kHour}});
  auto ep = errorFor(c, 3);
  ASSERT_TRUE(ep);
  EXPECT_EQ(ep->json()["code"], "forbidden");  // 티켓 ops 에 PLAYBACK 이 없다
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "auto"}});
  auto info = c.next([](const proto::Message& m) {
    return m.header.stream_id == 1 || m.header.type == proto::MsgType::Error;
  });
  ASSERT_TRUE(info);
  EXPECT_EQ(info->header.type, proto::MsgType::StreamInfo);
}

TEST_F(MediaServerTest, TicketPlaybackRangeIsEnforced) {
  const int64_t t0 = nvr::dayStartUs("20261020") + 9 * kHour;
  synth_->write(kCamA, t0, 40);
  // 재생 제한이 없는 사용자 — 지금 권한보다 좁은 티켓의 구간이 걸리는지 본다(HELLO 티켓은 좁히기만 한다).
  const auto admin = auth_->validate(admin_);
  ASSERT_TRUE(admin);
  media::MediaTicket pb{admin->user_id, kCamA, perm::PLAYBACK, t0 + 10 * kSec, t0 + 20 * kSec, nvr::nowUs() + 60 * kSec, admin->session_id};
  Client c(server_->port());
  c.send(proto::MsgType::Hello, {{"ticket", media::issueTicket(pb, tickets_.current())}});
  ASSERT_TRUE(c.next(proto::MsgType::HelloOk));
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 4}, {"cameras", {kCamA}}, {"start_us", t0 + 5 * kSec}});
  auto lim = errorFor(c, 4);
  ASSERT_TRUE(lim);
  EXPECT_EQ(lim->json()["code"], "playback_limit");

  c.send(proto::MsgType::OpenPlayback,
         {{"stream_id", 5}, {"cameras", {kCamA}}, {"start_us", t0 + 18 * kSec}, {"speed", 4.0}});
  auto gap = c.next(proto::MsgType::Gap);
  ASSERT_TRUE(gap);
  EXPECT_EQ(gap->json()["from_us"], t0 + 20 * kSec);  // 티켓의 to 에서 끝난다
  EXPECT_TRUE(gap->json()["next_us"].is_null());
  c.send(proto::MsgType::Control, {{"stream_id", 5}, {"op", "seek"}, {"value", t0 + 30 * kSec}});
  auto sl = errorFor(c, 5);
  ASSERT_TRUE(sl);
  EXPECT_EQ(sl->json()["code"], "playback_limit");
}

TEST_F(MediaServerTest, MediaEndpointIssuesTicketReflectingPermissions) {
  api::ApiServer api(*auth_);
  const std::string media_url = "tcp://127.0.0.1:" + std::to_string(server_->port());
  media::registerEndpointRoutes(api, *perms_, tickets_, {media_url, "node-1"});
  ASSERT_TRUE(api.start("127.0.0.1", nvr::test::allocatePort()));
  httplib::Client http("127.0.0.1", api.port());
  const httplib::Headers h{{"Authorization", "Bearer " + watcher_}};
  auto get = [&](const std::string& path) {
    auto r = http.Get(path, h);
    return std::make_pair(r ? r->status : 0, r ? json::parse(r->body, nullptr, false) : json());
  };

  auto [st, live] = get("/api/v1/cameras/" + kCamA + "/media-endpoint?mode=live");
  ASSERT_EQ(st, 200) << live.dump();
  ASSERT_EQ(live["endpoints"].size(), 1u);
  EXPECT_EQ(live["endpoints"][0]["node_id"], "node-1");
  EXPECT_EQ(live["endpoints"][0]["url"], media_url);
  auto lt = media::verifyTicket(live["ticket"].get<std::string>(), tickets_.current(), nvr::nowUs());
  ASSERT_TRUE(lt);
  EXPECT_EQ(lt->user, "u-watch");
  EXPECT_EQ(lt->camera, kCamA);
  EXPECT_EQ(lt->session, sessionOf(watcher_));
  EXPECT_EQ(lt->ops, perm::LIVE);
  EXPECT_LE(lt->exp_us, nvr::nowUs() + 60 * kSec);

  EXPECT_EQ(get("/api/v1/cameras/" + kCamC + "/media-endpoint?mode=live").first, 403);
  EXPECT_EQ(get("/api/v1/cameras/" + kCamB + "/media-endpoint?mode=playback").first, 403);
  EXPECT_EQ(get("/api/v1/cameras/" + kCamA + "/media-endpoint?mode=x").first, 400);

  // 재생: 제한(2시간) 이전은 잘라 내고, 구간 전체가 제한 이전이면 playback_limit
  const int64_t now = nvr::nowUs();
  auto [st2, pb] = get("/api/v1/cameras/" + kCamA + "/media-endpoint?mode=playback&from=" +
                       std::to_string(now - 5 * kHour) + "&to=" + std::to_string(now));
  ASSERT_EQ(st2, 200) << pb.dump();
  auto pt = media::verifyTicket(pb["ticket"].get<std::string>(), tickets_.current(), nvr::nowUs());
  ASSERT_TRUE(pt);
  EXPECT_EQ(pt->ops, perm::PLAYBACK);
  EXPECT_GE(pt->from_us, now - 2 * kHour);
  EXPECT_EQ(pt->to_us, now);
  EXPECT_EQ(pb["endpoints"][0]["from_us"], pt->from_us);
  auto [st3, old] = get("/api/v1/cameras/" + kCamA + "/media-endpoint?mode=playback&from=" +
                        std::to_string(now - 5 * kHour) + "&to=" + std::to_string(now - 3 * kHour));
  EXPECT_EQ(st3, 403);
  EXPECT_EQ(old["error"]["code"], "playback_limit");

  // 발급받은 티켓으로 Media 에 붙는다.
  feedGop(kCamA, 1);
  Client c(server_->port());
  c.send(proto::MsgType::Hello, {{"ticket", live["ticket"]}});
  ASSERT_TRUE(c.next(proto::MsgType::HelloOk));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "auto"}});
  EXPECT_TRUE(c.next(proto::MsgType::StreamInfo));
  api.stop();
}

// ---------------------------------------------------------------- 스트림 사다리(PRD R20)

namespace {

// p0 1080p(녹화) · p1 720p · p2 360p(라이브) · p3 180p · j0 MJPEG(사다리에서 뺀다)
dto::Camera ladderCamera(const std::string& id, std::optional<int> max_sessions = std::nullopt) {
  dto::Camera c;
  c.id = id;
  c.name = id;
  c.host = "10.0.0.9";
  c.region_id = "B";
  c.media_profiles = {{"p0", "main", "h264", 1920, 1080, 30, 4000},
                      {"p1", "mid", "h265", 1280, 720, 30, 2000},
                      {"p2", "sub", "h264", 640, 360, 15, 500},
                      {"p3", "tiny", "h264", 320, 180, 10, 150},
                      {"j0", "jpeg", "mjpeg", 2560, 1440, 1, 100}};
  c.record_profile = "p0";
  c.live_profile = "p2";
  c.max_sessions = max_sessions;  // R20.2 ① 관리자 값
  return c;
}

}  // namespace

TEST(StreamLadder, PicksSmallestStepAtLeastTileHeight) {
  const auto cam = ladderCamera("c");
  const auto l = live::ladderOf(cam);
  ASSERT_EQ(l.steps.size(), 4u);
  EXPECT_EQ(l.max_sessions, 3);
  EXPECT_EQ(live::streamForProfile(cam, "p0"), 0);
  EXPECT_EQ(live::streamForProfile(cam, "p2"), 1);
  EXPECT_EQ(live::streamForProfile(cam, "p1"), 3);
  EXPECT_EQ(live::streamForProfile(cam, "p3"), 5);
  EXPECT_EQ(live::profileForStream(cam, 5), "p3");
  auto pick = [&](int h) { return live::pickStep(l, h, {})->profile; };
  EXPECT_EQ(pick(100), "p3");
  EXPECT_EQ(pick(180), "p3");
  EXPECT_EQ(pick(270), "p2");
  EXPECT_EQ(pick(700), "p1");
  EXPECT_EQ(pick(1000), "p0");
  EXPECT_EQ(pick(2160), "p0");  // 없으면 가장 큰 것
  // 한도 3(녹화 포함): 녹화 · p3 · p1 이 열려 있으면 p2 대신 높이가 가장 가까운 열린 단계
  EXPECT_EQ(live::pickStep(l, 300, {5, 3})->profile, "p3");
  EXPECT_EQ(live::pickStep(l, 300, {5})->profile, "p2");     // 아직 한도 아래
  EXPECT_EQ(live::pickStep(l, 700, {5, 3})->profile, "p1");  // 이미 열린 단계는 그대로
}

// N3 · PRD R20.2 한도 max_sessions: ① 관리자 값 ② 실측 rtsp_cache.observed_max_sessions ③ 기본 3. ONVIF 인코더 인스턴스 수 ·
// capabilities 의 값은 세션 수가 아니라 쓰지 않는다 — 라이브 사다리도 세션 예산과 같은 한도로 고른다.
TEST(StreamLadder, SessionLimitFollowsBudgetOrder) {
  auto cam = ladderCamera("c");
  EXPECT_EQ(live::ladderOf(cam).max_sessions, 3);
  cam.rtsp_cache = {{"observed_max_sessions", 2}};
  EXPECT_EQ(live::ladderOf(cam).max_sessions, 2);
  cam.max_sessions = 5;
  EXPECT_EQ(live::ladderOf(cam).max_sessions, 5);
  cam.max_sessions.reset();
  cam.rtsp_cache = json::object();
  cam.capabilities = {{"max_sessions", 6}, {"encoder_instances", 8}};
  EXPECT_EQ(live::ladderOf(cam).max_sessions, 3);
}

// N3 · R20.2 「세는 단위 = 모든 노드의 세션 합」: 다른 노드가 그 카메라에 연 세션(하트비트 camera_sessions — 이중 녹화 · 그 노드의
// 라이브 단계)만큼 이 노드가 새로 열 수 있는 라이브 단계가 줄고, 한도에 닿으면 열린 단계(녹화 채널 팬아웃 포함)를 준다.
TEST_F(MediaServerTest, LadderCountsSessionsOtherNodesHoldOnCamera) {
  db::CameraRepo(*db_).put(ladderCamera(kCamA, 4), std::nullopt);
  int peer = 0;
  live::DbLadderSource src(*db_, [&](const std::string& cam) { return cam == kCamA ? peer : 0; });
  EXPECT_EQ(src.ladder(kCamA)->max_sessions, 4);
  EXPECT_EQ(live::pickStep(*src.ladder(kCamA), 300, {5})->profile, "p2");  // 녹화 · p3 = 2 < 4 — 새로 연다
  peer = 2;
  EXPECT_EQ(src.ladder(kCamA)->max_sessions, 2);
  EXPECT_EQ(live::pickStep(*src.ladder(kCamA), 300, {5})->profile, "p3");  // 녹화 · p3 로 한도 — 열린 p3
  peer = 9;
  EXPECT_EQ(src.ladder(kCamA)->max_sessions, 1);                          // 녹화 채널 하나는 남는다
  EXPECT_EQ(live::pickStep(*src.ladder(kCamA), 300, {})->profile, "p0");  // 녹화 채널 팬아웃
}

TEST_F(MediaServerTest, OpenLiveWithTilePxChoosesLadderStepWithinSessionLimit) {
  db::CameraRepo(*db_).put(ladderCamera(kCamA), std::nullopt);
  for (int stream : {0, 1, 3, 5}) feedGop(kCamA, stream);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  auto open = [&](uint32_t sid, int h) {
    c.send(proto::MsgType::OpenLive,
           {{"stream_id", sid}, {"camera", kCamA}, {"stream", "auto"}, {"tile_px", {{"w", h * 16 / 9}, {"h", h}}}});
    auto m = c.next([sid](const proto::Message& m) {
      return (m.header.type == proto::MsgType::StreamInfo && m.header.stream_id == sid) ||
             m.header.type == proto::MsgType::Error;
    });
    return m ? m->json() : json();
  };
  auto a = open(1, 100);
  EXPECT_EQ(a["profile"], "p3");
  EXPECT_EQ(a["width"], 320);
  EXPECT_EQ(a["height"], 180);
  EXPECT_EQ(ctl_.acq(kCamA, 5), 1);
  auto b = open(2, 700);
  EXPECT_EQ(b["profile"], "p1");
  EXPECT_EQ(b["height"], 720);
  // 녹화 + p3 + p1 = 한도 3 — 360p 요청은 열린 단계 중 가장 가까운 p3 를 받는다.
  auto d = open(3, 300);
  EXPECT_EQ(d["profile"], "p3");
  EXPECT_EQ(ctl_.acq(kCamA, 1), 0);
  // 큰 타일은 녹화 채널(p0)을 공유한다 — 세션을 더 만들지 않는다.
  auto e = open(4, 1080);
  EXPECT_EQ(e["profile"], "p0");
  EXPECT_EQ(e["height"], 1080);

  // 한도가 4 인 카메라는 p2 를 새로 연다.
  db::CameraRepo(*db_).put(ladderCamera(kCamA, 4), std::nullopt);
  auto f = open(5, 300);
  EXPECT_EQ(f["profile"], "p2");
  EXPECT_EQ(ctl_.acq(kCamA, 1), 1);
}

// U-054 K7 덧(ui2 S6 · PRD 1847) — 사다리 없이 연 라이브(stream main · sub, tile_px 없음)와 재생의 STREAM_INFO 에도 그 스트림의
// 프로파일 토큰 profile 을 싣는다 — main(녹화 채널 0) = record_profile, sub(라이브 채널 1) = live_profile, 재생 = 녹화 채널 0.
TEST_F(MediaServerTest, StreamInfoCarriesProfileWithoutLadderStep) {
  db::CameraRepo(*db_).put(ladderCamera(kCamA), std::nullopt);
  for (int stream : {0, 1}) feedGop(kCamA, stream);
  const int64_t now = nvr::nowUs();
  synth_->write(kCamA, now - kHour, 60);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  auto info = [&](uint32_t sid) {
    auto m = c.next([sid](const proto::Message& m) {
      return (m.header.type == proto::MsgType::StreamInfo && (m.header.stream_id == sid || m.json().value("parent_stream_id", 0u) == sid)) ||
             m.header.type == proto::MsgType::Error;
    });
    return m ? m->json() : json();
  };
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "main"}});
  EXPECT_EQ(info(1).value("profile", ""), "p0");
  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamA}, {"stream", "sub"}});
  EXPECT_EQ(info(2).value("profile", ""), "p2");
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {kCamA}}, {"start_us", now - kHour + 5 * kSec}, {"speed", 1.0}});
  EXPECT_EQ(info(3).value("profile", ""), "p0");
}

// ---------------------------------------------------------------- 서버 내부 지연(PRD R18)

// 지연이 기록되는지만 본다 — 표본 수 · 통계 필드 · 단조 시각. p99 상한(성능 기준)은 MediaServerPerf 가 따로 본다
// (media_perf_test.cpp, ctest 라벨 perf).
TEST_F(MediaServerTest, LiveLatencyP99IsRecorded) {
  const size_t n = 300;
  const int64_t mono_from = nvr::monotonicUs();
  const auto times = collectLiveTimes(n);
  const int64_t mono_to = nvr::monotonicUs();
  ASSERT_EQ(times.size(), n);
  for (size_t i = 0; i < times.size(); ++i) {
    const auto [rx, tx] = times[i];
    // rx · tx 는 같은 단조 시계로, 시험 앞뒤의 monotonicUs() 사이에 있고 프레임 순서대로 줄지 않는다.
    EXPECT_GE(rx, mono_from) << i;
    EXPECT_GE(tx, rx) << i;
    EXPECT_LE(tx, mono_to) << i;
    if (i) {
      EXPECT_GE(rx, times[i - 1].first) << i;
      EXPECT_GE(tx, times[i - 1].second) << i;
    }
  }
  const auto s = server_->liveLatency();
  EXPECT_GE(s.count, n);
  EXPECT_GE(s.p50_us, 0);
  EXPECT_LE(s.p50_us, s.p99_us);
  EXPECT_LE(s.p99_us, s.max_us);
}

// PRD R13.3.1 · R18.4 — rx_us 는 수집이 채운 Frame::rx_us(단조 시계)가 그대로 나가고, tx_us 도 같은 시계다.
// 시험에서 시스템 시계를 실제로 바꾸지는 않는다(관리자 권한이 필요하고 같은 PC 의 다른 작업을 흔든다). 대신 rx · tx 가
// 시험 앞뒤의 nvr::monotonicUs() 사이에 있음을 본다 — 벽시계(nowUs)를 쓰면 이 범위를 벗어난다.
TEST_F(MediaServerTest, InjectedRxUsDrivesLiveLatencyDistribution) {
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(waitUntil([&] { return ctl_.acq(kCamA, 1) == 1; }));
  // 프레임마다 마지막 RTP 수신이 10 · 50 · 90 ms 전이었다고 주입한다. ts_us(= kTs0 + i)로 프레임을 찾는다.
  constexpr int64_t kAge[] = {10'000, 50'000, 90'000};
  constexpr int64_t kTs0 = 1'000'000;
  const int64_t mono_from = nvr::monotonicUs();
  std::mutex mu;
  std::map<int64_t, int64_t> injected;  // ts_us → rx_us
  std::atomic<bool> enough{false};
  std::thread feeder([&] {
    const auto end = std::chrono::steady_clock::now() + 60s;
    for (int i = 0; !enough && std::chrono::steady_clock::now() < end; ++i) {
      auto f = std::make_shared<nvr::Frame>(*liveFrame(i));
      f->ts_us = kTs0 + i;
      f->rx_us = nvr::monotonicUs() - kAge[i % 3];
      {
        std::lock_guard lk(mu);
        injected[f->ts_us] = f->rx_us;
      }
      hub_->onFrame(kCamA, 1, f);
      std::this_thread::sleep_for(5ms);
    }
  });
  std::vector<int64_t> lat;
  auto take = [&](const proto::Message& m) {
    auto d = proto::decodeFrame(m.header, m.payload);
    ASSERT_TRUE(d && d->first.times);
    const auto [rx, tx] = *d->first.times;
    const int64_t i = d->first.ts_us - kTs0;
    {
      std::lock_guard lk(mu);
      ASSERT_TRUE(injected.count(d->first.ts_us));
      EXPECT_EQ(rx, injected[d->first.ts_us]);  // 허브가 도착 시각으로 덮어쓰지 않는다
    }
    EXPECT_GE(tx, rx);
    EXPECT_GE(tx - rx, kAge[i % 3]);
    EXPECT_GE(rx, mono_from - kAge[2]);
    EXPECT_LE(tx, nvr::monotonicUs());
    lat.push_back(tx - rx);
  };
  while (lat.size() < 150) {
    c.keepAlive();
    auto f = c.next(proto::MsgType::Frame, 5s);
    if (!f) break;
    take(*f);
  }
  enough = true;
  feeder.join();
  ASSERT_EQ(lat.size(), 150u);
  // 서버가 기록한 표본 = 소켓에 넘긴 FRAME 이다. 나머지가 다 올 때까지(최대 30초) 받는다.
  const auto drain_end = std::chrono::steady_clock::now() + 30s;
  while (std::chrono::steady_clock::now() < drain_end) {
    c.keepAlive();
    if (auto f = c.next(proto::MsgType::Frame, 500ms)) {
      take(*f);
    } else if (server_->liveLatency().count == lat.size()) {
      break;
    }
  }
  // liveLatency() 의 분포는 주입한 rx_us 로 클라이언트가 계산한 값과 같다(같은 표본 · 같은 백분위 정의).
  std::sort(lat.begin(), lat.end());
  auto at = [&](double q) { return lat[std::min(lat.size() - 1, static_cast<size_t>(q * static_cast<double>(lat.size())))]; };
  const auto s = server_->liveLatency();
  EXPECT_EQ(s.count, lat.size());
  EXPECT_EQ(s.p50_us, at(0.50));
  EXPECT_EQ(s.p99_us, at(0.99));
  EXPECT_EQ(s.max_us, lat.back());
  EXPECT_GE(lat.front(), kAge[0]);
  EXPECT_GE(s.max_us, kAge[2]);
  // p95 도 같은 정의다(S7-06 구간표의 p95 칸).
  EXPECT_EQ(s.p95_us, at(0.95));
  // 카메라별 분포 — 이 시험은 kCamA 만 보냈으니 전체와 같고, 보내지 않은 카메라는 표본이 없다(진단 화면 server_latency).
  const auto sa = server_->liveLatency(kCamA);
  EXPECT_EQ(sa.count, lat.size());
  EXPECT_EQ(sa.p50_us, at(0.50));
  EXPECT_EQ(sa.p95_us, at(0.95));
  EXPECT_EQ(sa.p99_us, at(0.99));
  EXPECT_EQ(sa.max_us, lat.back());
  EXPECT_EQ(server_->liveLatency(kCamB).count, 0u);
  const nlohmann::json j = media::latencyJson(sa);
  EXPECT_EQ(j["count"], lat.size());
  EXPECT_EQ(j["p50_us"], at(0.50));
  EXPECT_EQ(j["p95_us"], at(0.95));
  EXPECT_EQ(j["p99_us"], at(0.99));
  EXPECT_EQ(j["max_us"], lat.back());
}

// PRD R18.1 · R18.4 · S7-06 — 라이브 시작 표본(서버 구간: OPEN_LIVE 수신 → 첫 표시용 FRAME 송신)을 카메라별로 모은다.
// 첫 표시 프레임이 OPEN_LIVE 전에 허브에 와 있었으면(GOP 캐시) 따뜻함, 뒤에 왔으면(채널을 새로 열고 기다림) 차가움.
// prefetch 로 열었다가 play 한 것은 라이브 시작이 아니다(순환 탭 전환 — 따로 잰다).
TEST_F(MediaServerTest, LiveStartSamplesSplitWarmAndCold) {
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  auto firstShown = [&](uint32_t sid) {
    return c.next([sid](const proto::Message& m) {
      if (m.header.type != proto::MsgType::Frame || m.header.stream_id != sid) return false;
      auto d = proto::decodeFrame(m.header, m.payload);
      return d && !(d->first.frame_flags & proto::kFrameCatchUp);
    });
  };
  // 차가움 — 허브에 아무것도 없을 때 열고, 연 뒤에 GOP 가 온다
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(waitUntil([&] { return ctl_.acq(kCamA, 1) == 1; }));
  std::this_thread::sleep_for(20ms);
  feedGop(kCamA, 1);
  ASSERT_TRUE(firstShown(1));
  ASSERT_TRUE(waitUntil([&] { return server_->liveStart(kCamA).cold.count == 1; }));
  EXPECT_EQ(server_->liveStart(kCamA).warm.count, 0u);
  EXPECT_GE(server_->liveStart(kCamA).cold.p50_us, 20'000);  // 연 뒤 GOP 가 올 때까지 기다린 시간이 들어간다
  // 따뜻함 — GOP 캐시가 있을 때 연다
  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(firstShown(2));
  ASSERT_TRUE(waitUntil([&] { return server_->liveStart(kCamA).warm.count == 1; }));
  EXPECT_EQ(server_->liveStart(kCamA).cold.count, 1u);
  // prefetch → play 는 세지 않는다
  c.send(proto::MsgType::OpenLive, {{"stream_id", 3}, {"camera", kCamA}, {"stream", "sub"}, {"prefetch", true}});
  ASSERT_TRUE(c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::StreamInfo && m.header.stream_id == 3;
  }));
  c.send(proto::MsgType::Control, {{"stream_id", 3}, {"op", "play"}});
  ASSERT_TRUE(firstShown(3));
  std::this_thread::sleep_for(100ms);
  const auto s = server_->liveStart(kCamA);
  EXPECT_EQ(s.warm.count, 1u);
  EXPECT_EQ(s.cold.count, 1u);
  EXPECT_EQ(server_->liveStart(kCamB).warm.count + server_->liveStart(kCamB).cold.count, 0u);
  const nlohmann::json j = media::liveStartJson(s);
  EXPECT_EQ(j["warm"]["count"], 1);
  EXPECT_EQ(j["cold"]["count"], 1);
  EXPECT_EQ(j["cold"]["p95_us"], s.cold.p95_us);
}

// PRD R13.3 — 재생 하위 stream_id 는 0x80000000 + 부모 × 16 + 순번이라 클라이언트 번호(라이브 1001)와 겹치지 않는다.
TEST_F(MediaServerTest, LiveSid1001AndPlaybackSid1DoNotMix) {
  const int64_t t0 = nvr::dayStartUs("20261020") + 9 * kHour;
  synth_->write(kCamA, t0, 20);
  constexpr uint32_t kLive = 1001, kPbSub = 0x80000010u;
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", kLive}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(waitUntil([&] { return ctl_.acq(kCamA, 1) == 1; }));
  c.send(proto::MsgType::OpenPlayback, {{"stream_id", 1}, {"cameras", {kCamA}}, {"start_us", t0}, {"speed", 1.0}});
  std::atomic<bool> done{false};
  std::thread feeder([&] {
    for (int i = 0; !done; ++i) {
      auto f = std::make_shared<nvr::Frame>(*liveFrame(i));
      f->ts_us = 1000 + i;  // 녹화 시각(t0 이후)과 겹치지 않게
      hub_->onFrame(kCamA, 1, f);
      std::this_thread::sleep_for(10ms);
    }
  });
  int live = 0, pb = 0;
  bool live_info = false, pb_info = false;
  const auto end = std::chrono::steady_clock::now() + 30s;
  while ((live < 30 || pb < 30) && std::chrono::steady_clock::now() < end) {
    c.keepAlive();
    auto m = c.next([](const proto::Message&) { return true; }, 1s);
    if (!m) continue;
    const uint32_t sid = m->header.stream_id;
    if (m->header.type == proto::MsgType::Frame) {
      auto d = proto::decodeFrame(m->header, m->payload);
      ASSERT_TRUE(d);
      if (sid == kLive) {
        ++live;
        EXPECT_TRUE(d->first.times);
        EXPECT_LT(d->first.ts_us, t0);
      } else if (sid == kPbSub) {
        ++pb;
        EXPECT_FALSE(d->first.times);
        EXPECT_GE(d->first.ts_us, t0);
      } else {
        ADD_FAILURE() << "모르는 stream_id 의 FRAME: " << sid;
      }
    } else if (m->header.type == proto::MsgType::StreamInfo) {
      const auto j = m->json();
      EXPECT_EQ(j["stream_id"], sid);
      EXPECT_EQ(j["camera"], kCamA);
      if (sid == kLive) {
        live_info = true;
        EXPECT_FALSE(j.contains("parent_stream_id"));
      } else if (sid == kPbSub) {
        pb_info = true;
        EXPECT_EQ(j["parent_stream_id"], 1);
      } else {
        ADD_FAILURE() << "모르는 stream_id 의 STREAM_INFO: " << sid;
      }
    }
  }
  done = true;
  feeder.join();
  EXPECT_GE(live, 30);
  EXPECT_GE(pb, 30);
  EXPECT_TRUE(live_info);
  EXPECT_TRUE(pb_info);
}

// TLS 공급자 없이는 열지 않는다(PRD R13.1 · R17.4) — 조립에서 공급자가 빠져도 조용히 평문으로 뜨지 않게. 개발 빌드
// (NVR_INSECURE_DEV)도 같다(결정 H — 개발 평문은 7080 REST 만). 시험만 allow_plain 으로 연다.
TEST_F(MediaServerTest, RefusesToListenWithoutTlsProvider) {
  media::MediaDeps deps{*auth_, *perms_, *hub_, synth_->index(), synth_->keys(), &tickets_, ladder_.get()};
  media::MediaServer plain(deps);
  EXPECT_FALSE(plain.start("127.0.0.1", 0));
  EXPECT_EQ(plain.port(), 0);
  std::string detail;
  EXPECT_FALSE(plain.selfTest(&detail));
}

// 열린 영상 스트림(S12-07): 사용자의 연결 · 스트림을 io 스레드에서 읽어 온다 — 라이브 스트림 id · 카메라 · 종류.
TEST_F(MediaServerTest, UserStreamsListsOpenLiveStreams) {
  nvr::StreamParams params{nvr::Codec::H264, 640, 360, 15, kParams};
  hub_->onStreamInfo(kCamA, 1, params);
  feedGop(kCamA, 1);
  const auto who = auth_->validate(admin_);
  ASSERT_TRUE(who);
  EXPECT_TRUE(server_->userStreams(who->user_id).empty());
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 7}, {"camera", kCamA}, {"stream", "auto"}});
  ASSERT_TRUE(c.next(proto::MsgType::StreamInfo));
  const auto list = server_->userStreams(who->user_id);
  ASSERT_EQ(list.size(), 1u) << list.dump();
  EXPECT_EQ(list[0]["stream_id"], 7);
  EXPECT_EQ(list[0]["kind"], "live");
  EXPECT_EQ(list[0]["cameras"], json::array({kCamA}));
  EXPECT_EQ(list[0]["token_hash"], auth::AuthService::tokenHash(admin_));
}
