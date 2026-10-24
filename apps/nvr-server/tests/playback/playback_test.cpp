#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

#include "nvrcore/media_protocol.h"
#include "nvrcore/time.h"
#include "playback/playback_session.h"
#include "playback/synth.h"
#include "support/test_support.h"

using namespace nvr::server;
using namespace std::chrono_literals;
namespace media = nvr::media;
using nvr::test::frameTs;
using nvr::test::kSec;

namespace {

constexpr uint32_t kSid = 7;
// 하위 stream_id = 0x80000000 + 부모 × 16 + 카메라 순번(PRD R13.3)
constexpr uint32_t kSub = 0x80000070u;
constexpr uint32_t kSub2 = kSub + 1;
const std::string kCam = "0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10";
const std::string kCam2 = "5d1e2f3a-0000-4000-8000-00000000abcd";

// 세션이 내보낸 메시지를 받은 시각과 함께 모은다.
struct Received {
  media::Message msg;
  std::chrono::steady_clock::time_point at;
  bool isFrame() const { return msg.header.type == media::MsgType::Frame; }
  media::FrameMeta meta() const { return media::decodeFrame(msg.header, msg.payload)->first; }
};

class Collector {
 public:
  playback::PlaybackSession::Emit emit() {
    return [this](std::vector<uint8_t> bytes) {
      media::Decoder d;
      d.feed(bytes.data(), bytes.size());
      auto m = d.next();
      ASSERT_TRUE(m);
      std::lock_guard lk(mu_);
      got_.push_back({std::move(*m), std::chrono::steady_clock::now()});
      cv_.notify_all();
    };
  }
  std::vector<Received> snapshot() {
    std::lock_guard lk(mu_);
    return got_;
  }
  void clear() {
    std::lock_guard lk(mu_);
    got_.clear();
  }
  // pred 를 만족하는 메시지가 올 때까지 기다린다.
  bool waitFor(std::function<bool(const Received&)> pred, std::chrono::milliseconds timeout = 30s) {
    std::unique_lock lk(mu_);
    return cv_.wait_for(lk, timeout, [&] { return std::any_of(got_.begin(), got_.end(), pred); });
  }

 private:
  std::mutex mu_;
  std::condition_variable cv_;
  std::vector<Received> got_;
};

bool isType(const Received& r, media::MsgType t) { return r.msg.header.type == t; }

std::vector<Received> framesOf(const std::vector<Received>& all, uint32_t sub = kSub) {
  std::vector<Received> out;
  for (const auto& r : all)
    if (r.isFrame() && r.msg.header.stream_id == sub) out.push_back(r);
  return out;
}

// 고정 시간 쉬는 대신 프레임이 n 장을 넘을 때까지 기다린다 — 다른 빌드와 겹친 PC 에서는 재생 스레드가 늦게 돈다.
bool waitFrames(Collector& col, size_t n, uint32_t sub = kSub) {
  return nvr::test::waitUntil([&] { return framesOf(col.snapshot(), sub).size() > n; });
}

// 3분 녹화, 60~80초는 공백
class PlaybackTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    synth_ = std::make_unique<nvr::test::SynthStore>(dir_.path());
    rec_ = synth_->write(kCam, start_, 180, 60, 20);
  }

  std::unique_ptr<playback::PlaybackSession> open(int64_t start_us, double speed, std::vector<int64_t> floors = {},
                                                  std::vector<std::string> cams = {kCam}) {
    playback::PlaybackSession::Options o;
    o.stream_id = kSid;
    o.cameras = std::move(cams);
    o.floor_us = std::move(floors);
    o.start_us = start_us;
    o.speed = speed;
    auto s = std::make_unique<playback::PlaybackSession>(synth_->index(), synth_->keys(), o, col_.emit());
    s->start();
    return s;
  }

  nvr::test::TempDir dir_;
  const int64_t start_ = nvr::dayStartUs("20261020") + 10 * 3600 * kSec;
  std::unique_ptr<nvr::test::SynthStore> synth_;
  nvr::test::SynthRecording rec_;
  Collector col_;
};

}  // namespace

TEST_F(PlaybackTest, SynthRecordingIsIndexed) {
  auto segs = synth_->index().segments(kCam, 0, start_, start_ + 200 * kSec);
  ASSERT_EQ(segs.size(), 15u + 25u);
  EXPECT_EQ(segs[0].keyframes.size(), 4u);
  EXPECT_EQ(rec_.gap_from_us, frameTs(start_, 60 * 30 - 1));
  EXPECT_EQ(rec_.gap_to_us, start_ + 80 * kSec);
  EXPECT_EQ(synth_->index().spans(kCam, 0, start_, start_ + 200 * kSec).size(), 2u);
}

TEST_F(PlaybackTest, StreamInfoThenFramesPacedAtOneX) {
  auto s = open(start_ + 10 * kSec, 1.0);
  ASSERT_TRUE(col_.waitFor([](const Received& r) { return r.isFrame(); }));
  waitFrames(col_, 60);  // 약 2초 분량 — 아래 wall_s > 1.5 와 속도 비교가 뜻을 갖는 길이
  s->stop();
  auto all = col_.snapshot();
  ASSERT_TRUE(isType(all.front(), media::MsgType::StreamInfo));
  const auto info = all.front().msg.json();
  EXPECT_EQ(info["stream_id"], kSub);
  EXPECT_EQ(info["parent_stream_id"], kSid);
  EXPECT_EQ(info["camera"], kCam);
  EXPECT_EQ(info["codec"], "h264");
  EXPECT_EQ(info["width"], 640);
  EXPECT_EQ(info["display_from_us"], start_ + 10 * kSec);
  EXPECT_FALSE(info["extradata"].get<std::string>().empty());

  auto frames = framesOf(all);
  ASSERT_GT(frames.size(), 40u);
  EXPECT_TRUE(frames.front().meta().frame_flags & media::kFrameKey);
  EXPECT_EQ(frames.front().meta().ts_us, start_ + 10 * kSec);
  for (size_t i = 1; i < frames.size(); ++i) EXPECT_EQ(frames[i].meta().ts_us, frameTs(start_, 300 + i));
  // ts 간격과 실제 경과가 ±20% 안에서 맞다.
  const double media_s = static_cast<double>(frames.back().meta().ts_us - frames.front().meta().ts_us) / 1e6;
  const double wall_s = std::chrono::duration<double>(frames.back().at - frames.front().at).count();
  EXPECT_GT(wall_s, 1.5);
  EXPECT_NEAR(media_s / wall_s, 1.0, 0.2) << "media " << media_s << "s, wall " << wall_s << "s";
}

TEST_F(PlaybackTest, EightXSendsOnlyKeyframesAtMostFifteenPerSecond) {
  for (double speed : {8.0, 32.0}) {
    col_.clear();
    auto s = open(start_ + 5 * kSec, speed);
    waitFrames(col_, 15);  // 16장 이상 — 아래 "1초에 15장 이하" 검사가 뜻을 갖는 수
    s->stop();
    auto frames = framesOf(col_.snapshot());
    ASSERT_GT(frames.size(), 8u) << speed;
    for (size_t i = 0; i < frames.size(); ++i) {
      EXPECT_TRUE(frames[i].meta().frame_flags & media::kFrameKey);
      if (i) EXPECT_GT(frames[i].meta().ts_us, frames[i - 1].meta().ts_us);
    }
    // 어느 1초 구간에서도 15장 이하
    for (size_t i = 0; i < frames.size(); ++i) {
      size_t n = 0;
      for (size_t k = i; k < frames.size() && frames[k].at - frames[i].at < 1s; ++k) ++n;
      EXPECT_LE(n, 15u) << "speed " << speed;
    }
  }
}

TEST_F(PlaybackTest, SeekStartsFromPrecedingIdrWithDisplayFrom) {
  auto s = open(start_ + 12 * kSec + 300'000, 1.0);
  ASSERT_TRUE(col_.waitFor([](const Received& r) { return r.isFrame(); }));
  auto frames = framesOf(col_.snapshot());
  EXPECT_EQ(frames.front().meta().ts_us, start_ + 12 * kSec);
  EXPECT_TRUE(frames.front().meta().frame_flags & media::kFrameKey);

  col_.clear();
  const int64_t target = start_ + 30 * kSec + 500'000;
  s->seek(target);
  ASSERT_TRUE(col_.waitFor([&](const Received& r) { return r.isFrame() && r.meta().ts_us >= target; }));
  s->stop();
  auto all = col_.snapshot();
  // seek 앞에 이미 떠난 프레임이 섞일 수 있으므로 STREAM_INFO 뒤부터 본다.
  auto info = std::find_if(all.begin(), all.end(), [](const Received& r) {
    return isType(r, media::MsgType::StreamInfo);
  });
  ASSERT_NE(info, all.end());
  EXPECT_EQ(info->msg.json()["display_from_us"], target);
  auto first = std::find_if(info, all.end(), [](const Received& r) { return r.isFrame(); });
  ASSERT_NE(first, all.end());
  EXPECT_EQ(first->meta().ts_us, start_ + 30 * kSec);
  EXPECT_TRUE(first->meta().frame_flags & media::kFrameKey);
}

TEST_F(PlaybackTest, ReverseOneXSendsGopsBackwardWithFlags) {
  auto s = open(start_ + 20 * kSec + 500'000, -1.0);
  // GOP 는 한 번에 통째로 나가므로 END 가 셋 붙을 때까지 기다리면 GOP 가 셋 이상 온전히 모인다.
  nvr::test::waitUntil([&] {
    auto f = framesOf(col_.snapshot());
    return f.size() > 40 && std::count_if(f.begin(), f.end(), [](const Received& r) {
                              return (r.meta().frame_flags & media::kFrameReverseGopEnd) != 0;
                            }) >= 3;
  });
  s->stop();
  auto frames = framesOf(col_.snapshot());
  ASSERT_GT(frames.size(), 40u);
  // GOP 단위로 나눈다: BEGIN … END
  std::vector<std::vector<media::FrameMeta>> gops;
  for (const auto& f : frames) {
    auto m = f.meta();
    if (m.frame_flags & media::kFrameReverseGopBegin) gops.emplace_back();
    ASSERT_FALSE(gops.empty()) << "첫 프레임에 REVERSE_GOP_BEGIN 이 있어야 한다";
    gops.back().push_back(m);
  }
  ASSERT_GE(gops.size(), 3u);
  EXPECT_EQ(gops[0].front().ts_us, start_ + 20 * kSec);
  EXPECT_LE(gops[0].back().ts_us, start_ + 20 * kSec + 500'000);
  for (size_t g = 0; g < gops.size(); ++g) {
    EXPECT_TRUE(gops[g].front().frame_flags & media::kFrameKey);
    EXPECT_TRUE(gops[g].back().frame_flags & media::kFrameReverseGopEnd);
    for (size_t i = 1; i < gops[g].size(); ++i) EXPECT_GT(gops[g][i].ts_us, gops[g][i - 1].ts_us);
    if (g) {
      EXPECT_EQ(gops[g].front().ts_us, gops[g - 1].front().ts_us - kSec);  // GOP 순서는 역순
      EXPECT_EQ(gops[g].size(), 30u);
    }
  }
}

TEST_F(PlaybackTest, ReverseEightXSendsKeyframesDescending) {
  auto s = open(start_ + 50 * kSec, -8.0);
  waitFrames(col_, 5);
  s->stop();
  auto frames = framesOf(col_.snapshot());
  ASSERT_GT(frames.size(), 5u);
  EXPECT_EQ(frames.front().meta().ts_us, start_ + 50 * kSec);
  for (size_t i = 0; i < frames.size(); ++i) {
    EXPECT_TRUE(frames[i].meta().frame_flags & media::kFrameKey);
    if (i) EXPECT_LT(frames[i].meta().ts_us, frames[i - 1].meta().ts_us);
  }
}

TEST_F(PlaybackTest, GapCarriesNextRecordingAndEndSendsEos) {
  auto s = open(start_ + 56 * kSec, 4.0);
  ASSERT_TRUE(col_.waitFor([](const Received& r) { return isType(r, media::MsgType::Gap); }));
  ASSERT_TRUE(col_.waitFor([&](const Received& r) { return r.isFrame() && r.meta().ts_us >= rec_.gap_to_us; }));
  auto all = col_.snapshot();
  auto gap = std::find_if(all.begin(), all.end(), [](const Received& r) { return isType(r, media::MsgType::Gap); });
  const auto gj = gap->msg.json();
  EXPECT_EQ(gj["stream_id"], kSub);
  EXPECT_EQ(gj["from_us"], rec_.gap_from_us);
  EXPECT_EQ(gj["next_us"], rec_.gap_to_us);
  // 공백 뒤 첫 프레임은 다음 녹화의 IDR 이고, 공백 20초를 기다리지 않는다.
  auto after = std::find_if(gap, all.end(), [](const Received& r) { return r.isFrame(); });
  ASSERT_NE(after, all.end());
  EXPECT_EQ(after->meta().ts_us, rec_.gap_to_us);
  EXPECT_TRUE(after->meta().frame_flags & media::kFrameKey);
  EXPECT_LT(after->at - gap->at, 1s);

  col_.clear();
  s->seek(start_ + 176 * kSec);
  ASSERT_TRUE(col_.waitFor([](const Received& r) {
    return isType(r, media::MsgType::Eos) && r.msg.header.stream_id == kSid;
  }));
  s->stop();
  all = col_.snapshot();
  auto end_gap = std::find_if(all.begin(), all.end(), [](const Received& r) { return isType(r, media::MsgType::Gap); });
  ASSERT_NE(end_gap, all.end());
  EXPECT_EQ(end_gap->msg.json()["from_us"], rec_.end_us);
  EXPECT_TRUE(end_gap->msg.json()["next_us"].is_null());
  // 카메라 EOS(하위 id) 다음에 세션 EOS(부모 id)
  std::vector<uint32_t> eos;
  for (const auto& r : all)
    if (isType(r, media::MsgType::Eos)) eos.push_back(r.msg.json()["stream_id"].get<uint32_t>());
  EXPECT_EQ(eos, (std::vector<uint32_t>{kSub, kSid}));
}

TEST_F(PlaybackTest, StartInsideGapSendsGapFirst) {
  auto s = open(start_ + 70 * kSec, 1.0);
  ASSERT_TRUE(col_.waitFor([](const Received& r) { return r.isFrame(); }));
  s->stop();
  auto all = col_.snapshot();
  ASSERT_GE(all.size(), 3u);
  EXPECT_TRUE(isType(all[0], media::MsgType::StreamInfo));
  ASSERT_TRUE(isType(all[1], media::MsgType::Gap));
  EXPECT_EQ(all[1].msg.json()["from_us"], start_ + 70 * kSec);
  EXPECT_EQ(all[1].msg.json()["next_us"], rec_.gap_to_us);
  EXPECT_EQ(framesOf(all).front().meta().ts_us, rec_.gap_to_us);
}

TEST_F(PlaybackTest, CeilingEndsPlayback) {
  // 미디어 티켓의 to(상한)보다 늦은 프레임은 보내지 않고 GAP(null) + EOS 로 끝낸다.
  playback::PlaybackSession::Options o;
  o.stream_id = kSid;
  o.cameras = {kCam};
  o.start_us = start_ + 14 * kSec;
  o.speed = 4.0;
  o.ceil_us = {start_ + 15 * kSec};
  playback::PlaybackSession s(synth_->index(), synth_->keys(), o, col_.emit());
  s.start();
  ASSERT_TRUE(col_.waitFor([](const Received& r) {
    return isType(r, media::MsgType::Eos) && r.msg.header.stream_id == kSid;
  }));
  s.stop();
  auto all = col_.snapshot();
  auto frames = framesOf(all);
  ASSERT_FALSE(frames.empty());
  for (const auto& f : frames) EXPECT_LE(f.meta().ts_us, start_ + 15 * kSec);
  EXPECT_EQ(frames.back().meta().ts_us, start_ + 15 * kSec);
  auto gap = std::find_if(all.begin(), all.end(), [](const Received& r) { return isType(r, media::MsgType::Gap); });
  ASSERT_NE(gap, all.end());
  EXPECT_EQ(gap->msg.json()["from_us"], start_ + 15 * kSec);
  EXPECT_TRUE(gap->msg.json()["next_us"].is_null());
}

TEST_F(PlaybackTest, FloorIsNeverCrossed) {
  // 하한 30.5초 · 시작 30.7초 — 앞 IDR(30초)이 하한보다 이르므로 하한 뒤 첫 IDR(31초)부터
  auto s = open(start_ + 30'700'000, 1.0, {start_ + 30'500'000});
  ASSERT_TRUE(col_.waitFor([](const Received& r) { return r.isFrame(); }));
  s->stop();
  EXPECT_EQ(framesOf(col_.snapshot()).front().meta().ts_us, start_ + 31 * kSec);

  // 역방향은 하한에 닿으면 GAP(null) + EOS
  col_.clear();
  auto r = open(start_ + 33 * kSec, -4.0, {start_ + 30'500'000});
  ASSERT_TRUE(col_.waitFor([](const Received& m) {
    return isType(m, media::MsgType::Eos) && m.msg.header.stream_id == kSid;
  }));
  r->stop();
  for (const auto& f : framesOf(col_.snapshot())) EXPECT_GE(f.meta().ts_us, start_ + 30'500'000);
}

TEST_F(PlaybackTest, AuthFailedRecordIsSkipped) {
  // 40초 IDR 레코드의 암호문 한 바이트를 바꾼다.
  auto seg = synth_->index().segmentAtOrBefore(kCam, 0, start_ + 40 * kSec);
  ASSERT_TRUE(seg);
  ASSERT_EQ(seg->keyframes[0].first, start_ + 40 * kSec);
  auto file = synth_->index().fileById(seg->file_id);
  ASSERT_TRUE(file);
  {
    std::fstream f(std::filesystem::path(std::u8string(file->path.begin(), file->path.end())),
                   std::ios::in | std::ios::out | std::ios::binary);
    ASSERT_TRUE(f);
    const auto off = static_cast<std::streamoff>(seg->keyframes[0].second) + 32 + 40;
    f.seekg(off);
    const char c = static_cast<char>(f.get());
    f.seekp(off);
    f.put(static_cast<char>(c ^ 0x5a));
  }
  auto s = open(start_ + 39 * kSec, 4.0);
  ASSERT_TRUE(col_.waitFor([&](const Received& r) { return r.isFrame() && r.meta().ts_us >= start_ + 41 * kSec; }));
  s->stop();
  auto frames = framesOf(col_.snapshot());
  bool saw_after = false;
  for (const auto& f : frames) {
    EXPECT_NE(f.meta().ts_us, start_ + 40 * kSec);
    saw_after |= f.meta().ts_us == frameTs(start_, 40 * 30 + 1);
  }
  EXPECT_TRUE(saw_after) << "인증 실패 레코드 다음 프레임부터 이어 가야 한다";
}

TEST_F(PlaybackTest, StepForwardAndBackwardWhilePaused) {
  auto s = open(start_ + 10 * kSec, 1.0);
  s->pause();
  ASSERT_TRUE(col_.waitFor([](const Received& r) { return r.isFrame(); }));
  std::this_thread::sleep_for(100ms);
  auto before = framesOf(col_.snapshot());
  const int64_t pos = before.back().meta().ts_us;

  col_.clear();
  s->step(+1);
  ASSERT_TRUE(col_.waitFor([](const Received& r) { return r.isFrame(); }));
  std::this_thread::sleep_for(100ms);
  auto next = framesOf(col_.snapshot());
  ASSERT_EQ(next.size(), 1u);
  const int64_t i = ((pos - start_) * 30 + kSec - 1) / kSec;  // pos 의 프레임 번호
  EXPECT_EQ(next[0].meta().ts_us, frameTs(start_, i + 1));

  col_.clear();
  s->step(-1);
  // GOP 처음부터 pos 까지 다시 보내므로 pos 가 올 때까지 기다리고, 그 뒤로 더 오지 않는지 잠깐 더 본다.
  ASSERT_TRUE(col_.waitFor([&](const Received& r) { return r.isFrame() && r.meta().ts_us >= pos; }));
  std::this_thread::sleep_for(100ms);
  s->stop();
  auto all = col_.snapshot();
  ASSERT_TRUE(isType(all.front(), media::MsgType::StreamInfo));
  EXPECT_EQ(all.front().msg.json()["display_from_us"], pos);  // 이전 프레임 = step 전 위치
  auto back = framesOf(all);
  EXPECT_TRUE(back.front().meta().frame_flags & media::kFrameKey);  // GOP 처음부터 다시 디코딩
  EXPECT_EQ(back.back().meta().ts_us, pos);
}

TEST_F(PlaybackTest, TwoCamerasShareOneClock) {
  synth_->write(kCam2, start_ + 2 * kSec, 60);
  auto s = open(start_ + 4 * kSec, 1.0, {}, {kCam, kCam2});
  waitFrames(col_, 20, kSub);
  waitFrames(col_, 20, kSub2);
  s->stop();
  auto all = col_.snapshot();
  auto a = framesOf(all, kSub), b = framesOf(all, kSub2);
  ASSERT_GT(a.size(), 20u);
  ASSERT_GT(b.size(), 20u);
  // 같은 시각의 프레임은 거의 같은 때에 나간다.
  for (const auto& fb : b) {
    auto fa = std::find_if(a.begin(), a.end(), [&](const Received& r) { return r.meta().ts_us >= fb.meta().ts_us; });
    if (fa == a.end()) break;
    EXPECT_LT(std::chrono::abs(fa->at - fb.at), 100ms);
  }
}

TEST_F(PlaybackTest, FullSendQueuePausesWithoutLoss) {
  std::atomic<bool> writable{true};
  playback::PlaybackSession::Options o;
  o.stream_id = kSid;
  o.cameras = {kCam};
  o.start_us = start_ + 10 * kSec;
  o.speed = 2.0;
  playback::PlaybackSession s(synth_->index(), synth_->keys(), o, col_.emit(), [&] { return writable.load(); });
  s.start();
  ASSERT_TRUE(col_.waitFor([](const Received& r) { return r.isFrame(); }));
  std::this_thread::sleep_for(300ms);
  writable = false;  // 송신 큐가 2MB 를 넘은 상태
  std::this_thread::sleep_for(100ms);
  const size_t blocked_at = framesOf(col_.snapshot()).size();
  std::this_thread::sleep_for(700ms);
  EXPECT_LE(framesOf(col_.snapshot()).size(), blocked_at + 1) << "막힌 동안은 보내지 않는다";
  writable = true;
  waitFrames(col_, blocked_at + 10);
  s.stop();
  auto frames = framesOf(col_.snapshot());
  EXPECT_GT(frames.size(), blocked_at + 10);
  // 멈췄던 자리에서 빠짐없이 이어 간다.
  for (size_t i = 1; i < frames.size(); ++i) EXPECT_EQ(frames[i].meta().ts_us, frameTs(start_, 300 + i));
}

TEST(PlaybackSessionOptions, RejectsTooManyCamerasAndBadSpeed) {
  ASSERT_EQ(kc_init(), KC_OK);
  nvr::test::TempDir dir;
  nvr::test::SynthStore synth(dir.path());
  playback::PlaybackSession::Options o;
  o.cameras.assign(17, kCam);
  EXPECT_THROW(playback::PlaybackSession(synth.index(), synth.keys(), o, [](std::vector<uint8_t>) {}),
               std::invalid_argument);
  o.cameras.assign(16, kCam);
  o.speed = 0;
  EXPECT_THROW(playback::PlaybackSession(synth.index(), synth.keys(), o, [](std::vector<uint8_t>) {}),
               std::invalid_argument);
  EXPECT_TRUE(playback::validSpeed(-32));
  EXPECT_FALSE(playback::validSpeed(64));
  EXPECT_EQ(playback::modeFor(0.5), playback::Mode::Forward);
  EXPECT_EQ(playback::modeFor(6), playback::Mode::KeyForward);
  EXPECT_EQ(playback::modeFor(-4), playback::Mode::ReverseGop);
  EXPECT_EQ(playback::modeFor(-6), playback::Mode::KeyReverse);
}
