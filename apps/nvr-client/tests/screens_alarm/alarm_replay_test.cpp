// 알람 반복 재생(S16-02 왼쪽 칸 · AlarmReplay) 시험 — 가짜 Media 서버(listen(0))와 맞물려
// 엔드포인트(이벤트 −5초 ~ 구간 끝) → 티켓 HELLO → OPEN_PLAYBACK {start_us: 이벤트 −5초} → 프레임 = 재생 중
// → 구간 끝을 넘은 프레임 = seek(처음) · EOS = 같은 연결에서 다시 OPEN_PLAYBACK(반복) · 같은 알람이면 다시 열지 않음
// · 엔드포인트 403 = 권한 없음 · 404 = 서버 준비 중 · 프레임 없이 EOS = 녹화 없음 · 서버 ERROR 를 본다. 모두 조건 대기.
#include <optional>

#include <QTest>
#include <gtest/gtest.h>

#include "screens/alarm/alarm_logic.h"
#include "screens/alarm/alarm_replay.h"
#include "support/fake_media_server.h"
#include "support/qt_test_util.h"
#include "support/sample_video.h"

using namespace nvr::client;
using namespace nvr::client::screens::alarm;
using nvr::client::test::FakeMediaServer;
using nvr::client::test::waitUntil;
using nlohmann::json;
using State = AlarmReplay::State;
namespace proto = nvr::media;

namespace {

constexpr int kWaitMs = 15000;
constexpr qint64 kSec = 1'000'000;
constexpr qint64 kEvent = 1'800'000'000LL * kSec;  // 알람 이벤트 시각
constexpr qint64 kFrameUs = 33'333;

class AlarmReplayTest : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_TRUE(server_.listen()); }

  AlarmReplay::EndpointFn endpoint() {
    return [this](const QString& camera, const QString& event, qint64 from, qint64 to, AlarmReplay::EndpointDone done) {
      asked_.push_back({camera, event, from, to});
      if (error_) return done(std::nullopt, *error_);
      net::MediaEndpoint ep;
      ep.host = QStringLiteral("127.0.0.1");
      ep.port = server_.port();
      ep.ticket = QStringLiteral("alarm-ticket");
      ep.to_us = server_to_;
      done(ep, {});
    };
  }

  bool waitReceived(proto::MsgType type, size_t n) {
    return waitUntil([&] { return server_.receivedOf(type).size() >= n; }, kWaitMs);
  }
  uint32_t lastSid() const { return server_.receivedOf(proto::MsgType::OpenPlayback).back().json.value("stream_id", 0u); }
  void sendInfo(uint32_t sid) {
    server_.sendJson(proto::MsgType::StreamInfo, sid,
                     {{"stream_id", sid}, {"camera", "c1"}, {"codec", "h264"}, {"width", 320}, {"height", 180}, {"extradata", ""}});
  }
  void sendFrames(uint32_t sid, qint64 ts0, int count) {
    static const auto frames = test::makeSampleStream(nvr::Codec::H264, 320, 180, 10, 5);
    for (int i = 0; i < count && i < static_cast<int>(frames.size()); ++i) {
      const EncodedFrame& f = frames[static_cast<size_t>(i)];
      const proto::FrameMeta meta{ts0 + i * kFrameUs, f.key ? uint32_t{proto::kFrameKey} : 0u, nvr::Codec::H264};
      server_.sendRaw(FakeMediaServer::frameMessage(sid, meta, *f.data));
    }
  }

  struct Ask {
    QString camera, event;
    qint64 from, to;
  };
  FakeMediaServer server_;
  std::vector<Ask> asked_;
  std::optional<net::ApiError> error_;
  qint64 server_to_ = 0;
};

}  // namespace

// 이벤트 5초 전부터 · 티켓 HELLO · OPEN_PLAYBACK → 프레임이 오면 재생 중
TEST_F(AlarmReplayTest, OpensFiveSecondsBeforeWithTicketAndPlays) {
  AlarmReplay r(endpoint());
  EXPECT_EQ(r.state(), State::Idle);
  r.start(QStringLiteral("c1"), QStringLiteral("e1"), kEvent);
  EXPECT_EQ(r.state(), State::Connecting);
  EXPECT_EQ(r.message(), QStringLiteral("재생 준비 중…"));
  ASSERT_EQ(asked_.size(), 1u);
  EXPECT_EQ(asked_[0].camera, QStringLiteral("c1"));
  EXPECT_EQ(asked_[0].event, QStringLiteral("e1"));
  EXPECT_EQ(asked_[0].from, kEvent - 5 * kSec);
  EXPECT_EQ(asked_[0].to, kEvent + 30 * kSec);  // 서버가 구간을 모르면 이벤트 뒤 30초
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  const auto hello = server_.receivedOf(proto::MsgType::Hello);
  ASSERT_EQ(hello.size(), 1u);
  EXPECT_EQ(hello[0].json.value("ticket", ""), "alarm-ticket");
  const json open = server_.receivedOf(proto::MsgType::OpenPlayback)[0].json;
  EXPECT_EQ(open["cameras"], json::array({"c1"}));
  EXPECT_EQ(open.value("start_us", 0LL), kEvent - 5 * kSec);
  EXPECT_DOUBLE_EQ(open.value("speed", 0.0), 1.0);

  const uint32_t sid = lastSid();
  sendInfo(sid);
  sendFrames(sid, kEvent - 5 * kSec, 5);
  ASSERT_TRUE(waitUntil([&] { return r.state() == State::Playing; }, kWaitMs));
  EXPECT_TRUE(r.message().isEmpty());
  EXPECT_EQ(r.camera(), QStringLiteral("c1"));
  // 같은 알람이면 다시 열지 않는다
  r.start(QStringLiteral("c1"), QStringLiteral("e1"), kEvent);
  EXPECT_EQ(asked_.size(), 1u);
  EXPECT_EQ(r.state(), State::Playing);
}

// 세션 잠금 알림(연결 유지, PRD R8.6) — 오류가 아니다. 해제되어 프레임이 다시 오면 이어진다. 잠긴 동안 새로 열면 까닭을 보인다.
TEST_F(AlarmReplayTest, SessionLockNoticeIsNotAnError) {
  AlarmReplay r(endpoint());
  r.start(QStringLiteral("c1"), QStringLiteral("e1"), kEvent);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  const uint32_t sid = lastSid();
  sendInfo(sid);
  sendFrames(sid, kEvent - 5 * kSec, 3);
  ASSERT_TRUE(waitUntil([&] { return r.state() == State::Playing; }, kWaitMs));
  server_.setSessionLock(QStringLiteral("operation"));
  QTest::qWait(500);
  EXPECT_NE(r.state(), State::Error);
  server_.setSessionLock({});
  sendFrames(sid, kEvent - 4 * kSec, 3);
  EXPECT_TRUE(waitUntil([&] { return r.state() == State::Playing; }, kWaitMs));
  EXPECT_EQ(server_.receivedOf(proto::MsgType::Hello).size(), 1u);
  r.stop();
  server_.setSessionLock(QStringLiteral("operation"));
  r.start(QStringLiteral("c1"), QStringLiteral("e2"), kEvent);
  ASSERT_TRUE(waitUntil([&] { return r.state() == State::Error; }, kWaitMs));
}

// −5초 반복 — 구간 끝을 넘은 프레임이면 seek(시작), EOS 면 같은 연결에서 다시 OPEN_PLAYBACK
TEST_F(AlarmReplayTest, LoopsBySeekAtWindowEndAndReopensOnEos) {
  server_to_ = kEvent + 2 * kSec;  // 서버 구간 끝
  AlarmReplay r(endpoint());
  r.start(QStringLiteral("c1"), QStringLiteral("e1"), kEvent);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  ASSERT_TRUE(waitUntil([&] { return r.toUs() == kEvent + 2 * kSec; }, kWaitMs));
  EXPECT_EQ(r.fromUs(), kEvent - 5 * kSec);
  const uint32_t sid = lastSid();
  sendInfo(sid);
  sendFrames(sid, kEvent - 5 * kSec, 3);
  ASSERT_TRUE(waitUntil([&] { return r.state() == State::Playing; }, kWaitMs));
  EXPECT_EQ(r.loops(), 0);

  // 구간 끝을 넘었다 → seek(from) 한 번(뒤따르는 구간 밖 프레임은 버린다)
  sendFrames(sid, kEvent + 2 * kSec, 3);
  ASSERT_TRUE(waitReceived(proto::MsgType::Control, 1));
  ASSERT_TRUE(waitUntil([&] { return r.loops() == 1; }, kWaitMs));
  const json ctl = server_.receivedOf(proto::MsgType::Control)[0].json;
  EXPECT_EQ(ctl.value("op", ""), "seek");
  EXPECT_EQ(ctl.value("value", 0LL), kEvent - 5 * kSec);
  EXPECT_EQ(server_.receivedOf(proto::MsgType::Control).size(), 1u);

  // 처음부터 다시 재생되다가 녹화가 끝났다(EOS) → CLOSE + OPEN_PLAYBACK 다시, 연결은 그대로
  sendFrames(sid, kEvent - 5 * kSec, 2);
  server_.sendJson(proto::MsgType::Eos, sid, {{"stream_id", sid}});
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 2));
  EXPECT_EQ(r.loops(), 2);
  EXPECT_FALSE(server_.receivedOf(proto::MsgType::Close).empty());
  EXPECT_EQ(server_.receivedOf(proto::MsgType::Hello).size(), 1u);
  EXPECT_EQ(server_.receivedOf(proto::MsgType::OpenPlayback)[1].json.value("start_us", 0LL), kEvent - 5 * kSec);
  // 다른 알람이면 새로 연다 · stop 이면 쉰다
  r.start(QStringLiteral("c2"), QStringLiteral("e2"), kEvent + 60 * kSec);
  EXPECT_EQ(asked_.size(), 2u);
  EXPECT_EQ(asked_[1].camera, QStringLiteral("c2"));
  r.stop();
  EXPECT_EQ(r.state(), State::Idle);
  EXPECT_EQ(r.message(), QStringLiteral("영상 없음"));
}

// 구간은 최대 60초(서버가 더 길게 줘도)
TEST_F(AlarmReplayTest, WindowCappedAtSixtySeconds) {
  server_to_ = kEvent + 600 * kSec;
  AlarmReplay r(endpoint());
  r.start(QStringLiteral("c1"), QStringLiteral("e1"), kEvent);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  ASSERT_TRUE(waitUntil([&] { return r.toUs() == kEvent + 55 * kSec; }, kWaitMs));
}

// 엔드포인트 403 · 404 · 500, 프레임 없이 EOS, 서버 ERROR — 칸 가운데 글
TEST_F(AlarmReplayTest, StatesForPermissionPendingNoRecordingAndError) {
  AlarmReplay r(endpoint());
  error_ = net::ApiError{403, QStringLiteral("forbidden"), QStringLiteral("권한 없음")};
  r.start(QStringLiteral("c1"), QStringLiteral("e1"), kEvent);
  EXPECT_EQ(r.state(), State::NoPermission);
  EXPECT_TRUE(r.message().startsWith(QStringLiteral("권한 없음")));
  error_ = net::ApiError{404, QStringLiteral("not_found"), QStringLiteral("없음")};
  r.start(QStringLiteral("c1"), QStringLiteral("e2"), kEvent);
  EXPECT_EQ(r.state(), State::ServerPending);
  EXPECT_TRUE(r.message().startsWith(QStringLiteral("서버 준비 중")));
  error_ = net::ApiError{500, QStringLiteral("internal"), QStringLiteral("서버 오류")};
  r.start(QStringLiteral("c1"), QStringLiteral("e3"), kEvent);
  EXPECT_EQ(r.state(), State::Error);
  EXPECT_EQ(r.message(), QStringLiteral("서버 오류"));

  // 녹화 없음 — 프레임 하나 없이 EOS
  error_.reset();
  r.start(QStringLiteral("c1"), QStringLiteral("e4"), kEvent);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  uint32_t sid = lastSid();
  server_.sendJson(proto::MsgType::Eos, sid, {{"stream_id", sid}});
  ASSERT_TRUE(waitUntil([&] { return r.state() == State::NoRecording; }, kWaitMs));
  EXPECT_EQ(r.message(), QStringLiteral("이 구간 녹화 없음"));
  EXPECT_EQ(r.loops(), 0);

  // 서버 ERROR forbidden → 권한 없음
  r.start(QStringLiteral("c1"), QStringLiteral("e5"), kEvent);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 2));
  sid = lastSid();
  server_.sendJson(proto::MsgType::Error, sid, {{"code", "forbidden"}, {"message", "구간 밖"}, {"stream_id", sid}});
  ASSERT_TRUE(waitUntil([&] { return r.state() == State::NoPermission; }, kWaitMs));
}

// 엔드포인트가 없으면(세션 · 시험 길 모두 없음) 재생하지 않고 그 까닭을 보인다
TEST_F(AlarmReplayTest, NoEndpointShowsReason) {
  AlarmReplay r(AlarmReplay::EndpointFn{});
  r.start(QStringLiteral("c1"), QStringLiteral("e1"), kEvent);
  EXPECT_EQ(r.state(), State::Error);
  EXPECT_EQ(r.message(), QStringLiteral("재생 연결 없음"));
  EXPECT_EQ(AlarmReplay::sessionEndpoint(nullptr), nullptr);
}
