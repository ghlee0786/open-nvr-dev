// 라이브 조인 · prefetch · 라이브 CONTROL(play · pause) · STREAM_INFO.reorder 시험.
// 지연은 넉넉한 상한으로 기능만 본다 — 정밀 수치(100 ms)는 media_perf_test.cpp(라벨 perf)에 둔다.
#include <gtest/gtest.h>

#include <chrono>
#include <string>
#include <vector>

#include "media_env.h"
#include "nvrcore/encoding.h"

using namespace mediatest;

namespace {

constexpr int64_t kFrameUs = 1'000'000 / 30;

// liveFrame 과 같되 key 와 ts 를 정한다 — 캐시된 GOP 의 길이(ts 기준)를 시험이 정하게.
std::shared_ptr<const nvr::Frame> timedFrame(int i, bool key, int64_t base_us, size_t pad = 0) {
  auto f = std::make_shared<nvr::Frame>(*liveFrame(key ? 0 : 1));
  f->ts_us = base_us + i * kFrameUs;
  f->data.resize(f->data.size() + pad, 7);
  return f;
}

std::optional<proto::Message> frameFor(Client& c, uint32_t sid, std::chrono::milliseconds t = 5s) {
  return c.next(
      [sid](const proto::Message& m) { return m.header.type == proto::MsgType::Frame && m.header.stream_id == sid; }, t);
}

int frameIndex(const proto::Message& m, int64_t base_us) {
  return static_cast<int>((proto::decodeFrame(m.header, m.payload)->first.ts_us - base_us) / kFrameUs);
}

uint32_t flagsOf(const proto::Message& m) { return proto::decodeFrame(m.header, m.payload)->first.frame_flags; }

}  // namespace

// 캐시된 GOP 가 3초(상한 2초)면 첫 FRAME 은 KEY 이고 CATCH_UP 이 아니며, 그다음은 다음 KEY 부터 온다.
TEST_F(MediaServerTest, LongGopJoinSendsKeyThenWaitsForNextKey) {
  const int64_t base = nvr::nowUs();
  for (int i = 0; i < 90; ++i) hub_->onFrame(kCamA, 1, timedFrame(i, i == 0, base));
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
  auto first = frameFor(c, 1);
  ASSERT_TRUE(first);
  EXPECT_EQ(frameIndex(*first, base), 0);
  EXPECT_TRUE(flagsOf(*first) & proto::kFrameKey);
  EXPECT_FALSE(flagsOf(*first) & proto::kFrameCatchUp);

  for (int i = 90; i < 125; ++i) hub_->onFrame(kCamA, 1, timedFrame(i, i == 120, base));
  auto next = frameFor(c, 1);
  ASSERT_TRUE(next);
  EXPECT_EQ(frameIndex(*next, base), 120);
  EXPECT_TRUE(flagsOf(*next) & proto::kFrameKey);
  for (int i = 121; i < 125; ++i) {
    auto f = frameFor(c, 1);
    ASSERT_TRUE(f);
    EXPECT_EQ(frameIndex(*f, base), i);
  }
}

// 조인 때 GOP 캐시(CATCH_UP)를 한꺼번에 큐에 넣어도 그 뒤의 실시간 프레임은 버려지지 않는다.
TEST_F(MediaServerTest, JoinBurstDoesNotDropRealtimeFrames) {
  const int64_t base = nvr::nowUs();
  // 29 × 48 KiB ≈ 1.4 MiB — 송신 큐 2 MiB 안이다.
  for (int i = 0; i < 30; ++i) hub_->onFrame(kCamA, 1, timedFrame(i, i == 0, base, 48 * 1024));
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(waitUntil([&] { return ctl_.acq(kCamA, 1) == 1; }));
  for (int i = 30; i < 60; ++i) hub_->onFrame(kCamA, 1, timedFrame(i, false, base));
  std::vector<int> got;
  while (got.size() < 60) {
    auto f = frameFor(c, 1);
    if (!f) break;
    got.push_back(frameIndex(*f, base));
  }
  ASSERT_EQ(got.size(), 60u);
  for (int i = 0; i < 60; ++i) EXPECT_EQ(got[static_cast<size_t>(i)], i);
}

// prefetch 는 채널을 잡고 STREAM_INFO 만 보낸다. play 하면 GOP 캐시의 KEY 부터 곧바로 온다(채널은 놓지 않는다).
TEST_F(MediaServerTest, PrefetchSendsStreamInfoOnlyUntilPlay) {
  nvr::StreamParams params{nvr::Codec::H264, 640, 360, 15, kParams};
  hub_->onStreamInfo(kCamA, 1, params);
  feedGop(kCamA, 1);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 3}, {"camera", kCamA}, {"stream", "sub"}, {"prefetch", true}});
  auto info = c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::StreamInfo || m.header.type == proto::MsgType::Frame;
  });
  ASSERT_TRUE(info);
  ASSERT_EQ(info->header.type, proto::MsgType::StreamInfo);
  EXPECT_EQ(info->json()["width"], 640);
  EXPECT_EQ(ctl_.acq(kCamA, 1), 1);
  feedGop(kCamA, 1, 30);
  EXPECT_FALSE(frameFor(c, 3, 300ms)) << "prefetch 중에는 FRAME 을 보내지 않는다";

  const auto t0 = std::chrono::steady_clock::now();
  c.send(proto::MsgType::Control, {{"stream_id", 3}, {"op", "play"}});
  auto first = frameFor(c, 3);
  ASSERT_TRUE(first);
  EXPECT_LT(std::chrono::steady_clock::now() - t0, 2s);
  EXPECT_TRUE(flagsOf(*first) & proto::kFrameKey);
  EXPECT_EQ(ctl_.acq(kCamA, 1), 1);
  EXPECT_EQ(ctl_.rel(kCamA, 1), 0);
}

// 라이브 CONTROL{pause} 는 오류가 아니다. pause 뒤 play 하면 다시 KEY 부터 받는다. 라이브에 없는 op 은 bad_request.
TEST_F(MediaServerTest, LiveControlPauseAndPlay) {
  feedGop(kCamA, 1);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 4}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(frameFor(c, 4));
  c.send(proto::MsgType::Control, {{"stream_id", 4}, {"op", "pause"}});
  c.send(proto::MsgType::Control, {{"stream_id", 4}, {"op", "seek"}, {"value", 0}});
  auto e = errorFor(c, 4);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["code"], "bad_request");
  EXPECT_NE(e->json()["message"].get<std::string>().find("seek"), std::string::npos) << "pause 가 오류를 냈다";

  c.send(proto::MsgType::Control, {{"stream_id", 4}, {"op", "play"}});
  feedGop(kCamA, 1, 30);
  auto f = c.next([](const proto::Message& m) {
    return m.header.type == proto::MsgType::Frame && m.header.stream_id == 4 && (flagsOf(m) & proto::kFrameKey);
  });
  ASSERT_TRUE(f);
  EXPECT_EQ(ctl_.rel(kCamA, 1), 0);  // 구독을 바꾸는 동안 채널을 놓지 않았다

  c.send(proto::MsgType::Close, {{"stream_id", 4}});
  EXPECT_TRUE(waitUntil([&] { return ctl_.rel(kCamA, 1) == 1; }));
  c.send(proto::MsgType::Control, {{"stream_id", 4}, {"op", "play"}});
  auto nf = errorFor(c, 4);
  ASSERT_TRUE(nf);
  EXPECT_EQ(nf->json()["code"], "not_found");
}

// STREAM_INFO.reorder 는 SPS 의 재정렬 수다. 적혀 있지 않으면 싣지 않는다.
TEST_F(MediaServerTest, StreamInfoCarriesSpsReorder) {
  // libkvazaar gop=8(계층 B) 320x240 — sps_max_num_reorder_pics 7
  const auto vps = *nvr::hexDecode("40010c02ffff0160000003008000000300000300ba000008110240");
  const auto sps = *nvr::hexDecode(
      "4201020160000003008000000300000300ba0000a00a080f16820464932ac04040000003004000000642");
  const auto pps = *nvr::hexDecode("4401c062460a6480");
  std::vector<uint8_t> extradata;
  for (const auto* nal : {&vps, &sps, &pps}) {
    extradata.insert(extradata.end(), {0, 0, 0, 1});
    extradata.insert(extradata.end(), nal->begin(), nal->end());
  }
  hub_->onStreamInfo(kCamA, 1, nvr::StreamParams{nvr::Codec::H265, 320, 240, 25, extradata});
  feedGop(kCamA, 1);
  feedGop(kCamA, 0);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
  c.send(proto::MsgType::OpenLive, {{"stream_id", 2}, {"camera", kCamA}, {"stream", "main"}});
  std::map<uint32_t, json> infos;
  while (infos.size() < 2) {
    auto m = c.next(proto::MsgType::StreamInfo);
    ASSERT_TRUE(m);
    infos[m->header.stream_id] = m->json();
  }
  EXPECT_EQ(infos[1]["reorder"], 7);
  EXPECT_FALSE(infos[2].contains("reorder"));  // 시험 H.264 SPS 에는 VUI 가 없다
}
