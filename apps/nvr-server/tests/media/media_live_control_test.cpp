// 라이브 조인 · prefetch · 라이브 CONTROL(play · pause) · STREAM_INFO.reorder 시험.
// 병렬 ctest · 다른 빌드와 겹쳐도 흔들리지 않게 고정 sleep · "N ms 동안 안 왔다" 식의 부정 대기를 쓰지 않는다.
// 기다림은 모두 넉넉한 마감(kWait)이 있는 조건 대기이고, 프레임이 새지 않았음은 받은 프레임 번호(ts)로 본다.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <map>
#include <string>
#include <vector>

#include "media_env.h"
#include "nvrcore/encoding.h"

using namespace mediatest;

namespace {

constexpr int64_t kFrameUs = 1'000'000 / 30;
constexpr auto kWait = 15s;  // 부하에서도 넉넉한 마감 — 판정에는 쓰지 않는다

// liveFrame 과 같되 key 와 ts 를 정한다 — 캐시된 GOP 의 길이(ts 기준)와 프레임 번호를 시험이 정하게.
std::shared_ptr<const nvr::Frame> timedFrame(int i, bool key, int64_t base_us, size_t pad = 0) {
  auto f = std::make_shared<nvr::Frame>(*liveFrame(key ? 0 : 1));
  f->ts_us = base_us + i * kFrameUs;
  f->data.resize(f->data.size() + pad, 7);
  return f;
}

std::optional<proto::Message> frameFor(Client& c, uint32_t sid, std::chrono::milliseconds t = kWait) {
  return c.next(
      [sid](const proto::Message& m) { return m.header.type == proto::MsgType::Frame && m.header.stream_id == sid; }, t);
}

std::optional<proto::Message> infoFor(Client& c, uint32_t sid) {
  return c.next(
      [sid](const proto::Message& m) {
        return m.header.type == proto::MsgType::StreamInfo && m.header.stream_id == sid;
      },
      kWait);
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
    EXPECT_FALSE(flagsOf(*f) & proto::kFrameCatchUp);
  }
}

// 조인 때 GOP 캐시(CATCH_UP)를 한꺼번에 큐에 넣어도 그 뒤의 실시간 프레임은 버려지지 않는다.
TEST_F(MediaServerTest, JoinBurstDoesNotDropRealtimeFrames) {
  const int64_t base = nvr::nowUs();
  // 29 × 8 KiB ≈ 230 KiB — 송신 큐 2 MiB 보다 넉넉히 작다. 부하로 쓰기가 느려져도 실시간 프레임이 300 ms 판정에
  // 걸리지 않을 만큼 작게 두되, 루프백 소켓 버퍼(64 KiB 안팎)를 넘겨 실시간 프레임이 CATCH_UP 뒤에 줄 서게 한다.
  for (int i = 0; i < 30; ++i) hub_->onFrame(kCamA, 1, timedFrame(i, i == 0, base, 8 * 1024));
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 1}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(waitUntil([&] { return ctl_.acq(kCamA, 1) == 1; }, kWait));
  for (int i = 30; i < 60; ++i) hub_->onFrame(kCamA, 1, timedFrame(i, false, base));
  std::vector<int> got;
  std::vector<bool> catch_up;
  while (got.size() < 60) {
    auto f = frameFor(c, 1);
    if (!f) break;
    got.push_back(frameIndex(*f, base));
    catch_up.push_back(flagsOf(*f) & proto::kFrameCatchUp);
  }
  ASSERT_EQ(got.size(), 60u);
  for (int i = 0; i < 60; ++i) {
    EXPECT_EQ(got[static_cast<size_t>(i)], i);
    EXPECT_EQ(catch_up[static_cast<size_t>(i)], i < 29) << i;  // 캐시의 마지막(29)부터 표시용
  }
}

// prefetch 는 채널을 잡고 STREAM_INFO 만 보낸다. play 하면 그때의 GOP 캐시 KEY 부터 온다(채널은 놓지 않는다).
TEST_F(MediaServerTest, PrefetchSendsStreamInfoOnlyUntilPlay) {
  const int64_t base = nvr::nowUs();
  nvr::StreamParams params{nvr::Codec::H264, 640, 360, 15, kParams};
  hub_->onStreamInfo(kCamA, 1, params);
  for (int i = 0; i < 30; ++i) hub_->onFrame(kCamA, 1, timedFrame(i, i == 0, base));
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 3}, {"camera", kCamA}, {"stream", "sub"}, {"prefetch", true}});
  auto info = c.next(
      [](const proto::Message& m) {
        return m.header.type == proto::MsgType::StreamInfo || m.header.type == proto::MsgType::Frame;
      },
      kWait);
  ASSERT_TRUE(info);
  ASSERT_EQ(info->header.type, proto::MsgType::StreamInfo);
  EXPECT_EQ(info->json()["width"], 640);
  EXPECT_EQ(ctl_.acq(kCamA, 1), 1);
  // 다음 GOP(30~59). prefetch 구독이 프레임을 보냈다면 play 뒤 첫 FRAME 보다 앞서 0~59 가 와 있다.
  for (int i = 30; i < 60; ++i) hub_->onFrame(kCamA, 1, timedFrame(i, i == 30, base));

  c.send(proto::MsgType::Control, {{"stream_id", 3}, {"op", "play"}});
  auto first = frameFor(c, 3);
  ASSERT_TRUE(first);
  EXPECT_EQ(frameIndex(*first, base), 30) << "prefetch 중에 FRAME 을 보냈거나 GOP 캐시 KEY 부터가 아니다";
  EXPECT_TRUE(flagsOf(*first) & proto::kFrameKey);
  EXPECT_EQ(ctl_.acq(kCamA, 1), 1);
  EXPECT_EQ(ctl_.rel(kCamA, 1), 0);
}

// prefetch → CONTROL{play} → 첫 FRAME 이 100 ms 안이다. 판정은 시험 클라이언트가 play 를 보낸 시각과 FRAME 을 받은
// 시각의 차이고, 표본 가운데 가장 빠른 것으로 본다. 병렬 ctest 전체(시작 직후 수십 개 프로세스가 겹친다)에서는
// 연달아 뽑은 표본 5개가 한 번의 부하 덩어리에 함께 밀린 일이 있어(가장 빠른 값 115 ms), 표본 수를 정하지 않고
// 100 ms 안의 표본이 나올 때까지 kWait 동안 계속 뽑는다 — 부하가 걷히면 곧 끝나는 조건 대기다.
// 스트림마다 새 sid 로 열고 닫아 열린 스트림 · prefetch 상한에 걸리지 않게 한다.
TEST_F(MediaServerTest, PrefetchPlayFirstFrameWithin100ms) {
  feedGop(kCamA, 1);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  std::vector<int64_t> ms;
  const auto deadline = std::chrono::steady_clock::now() + kWait;
  for (uint32_t sid = 1; ms.empty() || (*std::min_element(ms.begin(), ms.end()) >= 100 &&
                                        std::chrono::steady_clock::now() < deadline);
       ++sid) {
    c.send(proto::MsgType::OpenLive, {{"stream_id", sid}, {"camera", kCamA}, {"stream", "sub"}, {"prefetch", true}});
    ASSERT_TRUE(infoFor(c, sid)) << sid;
    const auto t0 = std::chrono::steady_clock::now();
    c.send(proto::MsgType::Control, {{"stream_id", sid}, {"op", "play"}});
    auto f = frameFor(c, sid);
    const auto t1 = std::chrono::steady_clock::now();
    ASSERT_TRUE(f) << sid;
    EXPECT_TRUE(flagsOf(*f) & proto::kFrameKey);
    ms.push_back(std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count());
    c.send(proto::MsgType::Close, {{"stream_id", sid}});
  }
  const int64_t best = *std::min_element(ms.begin(), ms.end());
  RecordProperty("prefetch_play_samples", std::to_string(ms.size()));
  RecordProperty("prefetch_play_best_ms", std::to_string(best));
  EXPECT_LT(best, 100);
}

// 라이브 CONTROL{pause} 는 오류가 아니다. pause 뒤 play 하면 다시 KEY 부터 받는다. 라이브에 없는 op 은 bad_request.
TEST_F(MediaServerTest, LiveControlPauseAndPlay) {
  feedGop(kCamA, 1);
  Client c(server_->port());
  ASSERT_TRUE(c.hello(admin_));
  c.send(proto::MsgType::OpenLive, {{"stream_id", 4}, {"camera", kCamA}, {"stream", "sub"}});
  ASSERT_TRUE(frameFor(c, 4));
  // pause 가 오류를 냈다면 seek 의 오류보다 먼저 온다(같은 io 스레드가 차례로 처리한다).
  c.send(proto::MsgType::Control, {{"stream_id", 4}, {"op", "pause"}});
  c.send(proto::MsgType::Control, {{"stream_id", 4}, {"op", "seek"}, {"value", 0}});
  auto e = c.next(
      [](const proto::Message& m) { return m.header.type == proto::MsgType::Error && m.json()["stream_id"] == 4; },
      kWait);
  ASSERT_TRUE(e);
  EXPECT_EQ(e->json()["code"], "bad_request");
  EXPECT_NE(e->json()["message"].get<std::string>().find("seek"), std::string::npos) << "pause 가 오류를 냈다";

  c.send(proto::MsgType::Control, {{"stream_id", 4}, {"op", "play"}});
  feedGop(kCamA, 1, 30);
  auto f = c.next(
      [](const proto::Message& m) {
        return m.header.type == proto::MsgType::Frame && m.header.stream_id == 4 && (flagsOf(m) & proto::kFrameKey);
      },
      kWait);
  ASSERT_TRUE(f);
  EXPECT_EQ(ctl_.rel(kCamA, 1), 0);  // 구독을 바꾸는 동안 채널을 놓지 않았다

  c.send(proto::MsgType::Close, {{"stream_id", 4}});
  EXPECT_TRUE(waitUntil([&] { return ctl_.rel(kCamA, 1) == 1; }, kWait));
  c.send(proto::MsgType::Control, {{"stream_id", 4}, {"op", "play"}});
  auto nf = c.next(
      [](const proto::Message& m) { return m.header.type == proto::MsgType::Error && m.json()["stream_id"] == 4; },
      kWait);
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
  // 두 구독은 서로 다른 스레드가 보내므로 STREAM_INFO 차례는 정해져 있지 않다.
  std::map<uint32_t, json> infos;
  while (infos.size() < 2) {
    auto m = c.next(proto::MsgType::StreamInfo, kWait);
    ASSERT_TRUE(m);
    infos[m->header.stream_id] = m->json();
  }
  EXPECT_EQ(infos[1]["reorder"], 7);
  EXPECT_FALSE(infos[2].contains("reorder"));  // 시험 H.264 SPS 에는 VUI 가 없다
}
