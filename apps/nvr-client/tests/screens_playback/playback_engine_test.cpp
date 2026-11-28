// 재생 영상(PlaybackEngine) 시험 — 가짜 Media 서버와 맞물려 OPEN_PLAYBACK · CONTROL · 하위 스트림 → 타일 · GAP · EOS
// · 오류 판정 · 동기 켬/끔 · 역재생 I-frame 만 · 끊김을 본다.
#include <limits>
#include <optional>

#include <QSignalSpy>
#include <QTest>
#include <gtest/gtest.h>

#include "screens/playback/playback_engine.h"
#include "support/fake_media_server.h"
#include "support/qt_test_util.h"
#include "support/sample_video.h"
#include "video/live_pipeline.h"

using namespace nvr::client;
using namespace nvr::client::screens::playback;
using nvr::client::test::FakeMediaServer;
using nlohmann::json;
using State = TileStatus::State;
namespace proto = nvr::media;

namespace {

constexpr qint64 kT = 1'761'200'000'000'000;  // 재생 시작 시각
constexpr qint64 kFrameUs = 33'333;

uint32_t sub(uint32_t parent, uint32_t index) { return 0x80000000u + parent * 16 + index; }

class PlaybackEngineTest : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_TRUE(server_.listen()); }

  PlaybackEngine::EndpointFn endpoint() {
    return [this](const QString& camera, PlaybackEngine::EndpointDone done) {
      asked_ << camera;
      if (endpoint_error_) return done(std::nullopt, *endpoint_error_);
      net::MediaEndpoint ep;
      ep.host = QStringLiteral("127.0.0.1");
      ep.port = server_.port();
      ep.node_id = QStringLiteral("n1");
      ep.ticket = QStringLiteral("tkt");
      ep.token = QStringLiteral("tok");
      done(ep, {});
    };
  }

  bool waitReceived(proto::MsgType type, size_t n, int ms = 5000) {
    return test::waitFor([&] { return server_.receivedOf(type).size() >= n; }, ms);
  }

  void sendInfo(uint32_t sid, const QString& camera, uint32_t parent = 1) {
    server_.sendJson(proto::MsgType::StreamInfo, sid,
                     {{"stream_id", sid}, {"camera", camera.toStdString()}, {"parent_stream_id", parent},
                      {"codec", "h264"}, {"width", 320}, {"height", 180}, {"extradata", ""}});
  }

  // 시험 영상의 프레임을 ts0 부터 dir 방향 간격으로 보낸다
  void sendFrames(uint32_t sid, qint64 ts0, int count, int dir = 1, FakeMediaServer* to = nullptr) {
    FakeMediaServer& server = to ? *to : server_;
    const auto& frames = sample();
    for (int i = 0; i < count && i < static_cast<int>(frames.size()); ++i) {
      const EncodedFrame& f = frames[static_cast<size_t>(i)];
      const proto::FrameMeta meta{ts0 + dir * i * kFrameUs, f.key ? uint32_t{proto::kFrameKey} : 0u, nvr::Codec::H264};
      server.sendRaw(FakeMediaServer::frameMessage(sid, meta, *f.data));
    }
  }

  static const std::vector<EncodedFrame>& sample() {
    static const auto frames = test::makeSampleStream(nvr::Codec::H264, 320, 180, 10, 5);
    return frames;
  }

  static net::MediaEndpoint at(const QString& node, quint16 port, const QString& ticket, qint64 from_us, qint64 to_us) {
    net::MediaEndpoint e;
    e.host = QStringLiteral("127.0.0.1");
    e.port = port;
    e.node_id = node;
    e.ticket = ticket;
    e.from_us = from_us;
    e.to_us = to_us;
    return e;
  }

  FakeMediaServer server_;
  QStringList asked_;
  std::optional<net::ApiError> endpoint_error_;
  PlaybackEngine engine_{endpoint()};
};

}  // namespace

// 동기 켬: 카메라 전부를 OPEN_PLAYBACK 하나로. 연결은 token HELLO(티켓은 연결을 카메라 하나에 묶는다).
TEST_F(PlaybackEngineTest, SyncOpensOnePlayback) {
  engine_.setCameras({QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("a")});
  ASSERT_EQ(engine_.tileCount(), 2);
  engine_.open(kT);
  EXPECT_EQ(engine_.status(0).state, State::Loading);
  EXPECT_EQ(engine_.status(1).state, State::Loading);
  EXPECT_TRUE(engine_.playing());
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  EXPECT_EQ(asked_, QStringList{QStringLiteral("a")});
  const auto hello = server_.receivedOf(proto::MsgType::Hello);
  ASSERT_EQ(hello.size(), 1u);
  EXPECT_EQ(hello[0].json.value("token", ""), "tok");
  EXPECT_FALSE(hello[0].json.contains("ticket"));
  EXPECT_EQ(server_.receivedOf(proto::MsgType::OpenPlayback)[0].json,
            (json{{"stream_id", 1}, {"cameras", {"a", "b"}}, {"start_us", kT}, {"speed", 1.0}}));
}

// 카메라마다의 하위 stream_id 로 온 STREAM_INFO · FRAME 이 그 타일로 간다. 요청 시각 전 프레임은 그리지 않는다.
TEST_F(PlaybackEngineTest, SubStreamsReachTiles) {
  engine_.setCameras({QStringLiteral("a"), QStringLiteral("b")});
  engine_.setTarget(1);
  QSignalSpy pos(&engine_, &PlaybackEngine::positionChanged);
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  sendInfo(sub(1, 1), QStringLiteral("b"));
  sendInfo(sub(9, 0), QStringLiteral("a"));  // 닫은(모르는) 스트림 — 버린다
  ASSERT_TRUE(test::waitFor([&] { return !engine_.status(1).codec.isEmpty(); }));
  EXPECT_EQ(engine_.status(1).codec, QStringLiteral("H.264 · 320×180"));
  EXPECT_TRUE(engine_.status(0).codec.isEmpty());
  // 처음 세 장은 요청 시각 전(앞 IDR 부터 오는 것)
  sendFrames(sub(1, 1), kT - 3 * kFrameUs, 10);
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(1).state == State::Playing; }));
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(1).position_us >= kT + 6 * kFrameUs; }, 10000));
  EXPECT_EQ(engine_.status(0).state, State::Loading);
  EXPECT_EQ(engine_.status(0).position_us, 0);
  for (const QList<QVariant>& args : pos)
    if (args.at(0).toLongLong() != kT) EXPECT_GE(args.at(0).toLongLong(), kT);
  EXPECT_GE(engine_.position(), kT);
}

TEST_F(PlaybackEngineTest, GapAndEos) {
  engine_.setCameras({QStringLiteral("a"), QStringLiteral("b")});
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  server_.sendJson(proto::MsgType::Gap, sub(1, 0), {{"stream_id", sub(1, 0)}, {"from_us", kT}, {"next_us", kT + 60'000'000}});
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(0).state == State::Gap; }));
  EXPECT_EQ(engine_.status(0).next_us, kT + 60'000'000);
  EXPECT_EQ(engine_.status(1).state, State::Loading);
  server_.sendJson(proto::MsgType::Gap, sub(1, 0), {{"stream_id", sub(1, 0)}, {"from_us", kT}, {"next_us", nullptr}});
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(0).next_us == -1; }));
  server_.sendJson(proto::MsgType::Eos, 1, {{"stream_id", 1}});
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(1).state == State::Ended; }));
  EXPECT_EQ(engine_.status(0).state, State::Ended);
}

// 동기 켬: 제어는 스트림 하나로 — play · pause · speed · seek · step 이 서버 계약 그대로 간다.
TEST_F(PlaybackEngineTest, SyncControls) {
  engine_.setCameras({QStringLiteral("a"), QStringLiteral("b")});
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  QSignalSpy speed(&engine_, &PlaybackEngine::speedChanged);
  engine_.pause();
  EXPECT_FALSE(engine_.playing());
  engine_.setSpeed(0.25);
  engine_.setSpeed(0.25);  // 같은 값은 보내지 않는다
  engine_.seek(kT + 5'000'000);
  EXPECT_EQ(engine_.position(), kT + 5'000'000);
  EXPECT_EQ(engine_.status(0).state, State::Loading);
  engine_.step(1);
  engine_.play();
  engine_.step(-1);  // 재생 중이면 먼저 멈춘다
  ASSERT_TRUE(waitReceived(proto::MsgType::Control, 7));
  const auto ctl = server_.receivedOf(proto::MsgType::Control);
  ASSERT_EQ(ctl.size(), 7u);
  EXPECT_EQ(ctl[0].json, (json{{"stream_id", 1}, {"op", "pause"}}));
  EXPECT_EQ(ctl[1].json, (json{{"stream_id", 1}, {"op", "speed"}, {"value", 0.25}}));
  EXPECT_EQ(ctl[2].json, (json{{"stream_id", 1}, {"op", "seek"}, {"value", kT + 5'000'000}}));
  EXPECT_EQ(ctl[3].json, (json{{"stream_id", 1}, {"op", "step"}, {"value", 1}}));
  EXPECT_EQ(ctl[4].json, (json{{"stream_id", 1}, {"op", "play"}}));
  EXPECT_EQ(ctl[5].json, (json{{"stream_id", 1}, {"op", "pause"}}));
  EXPECT_EQ(ctl[6].json, (json{{"stream_id", 1}, {"op", "step"}, {"value", -1}}));
  EXPECT_EQ(speed.count(), 1);
  EXPECT_EQ(engine_.status(0).speed, 0.25);
  EXPECT_EQ(engine_.status(1).speed, 0.25);
}

// 동기 끔: 카메라마다 OPEN_PLAYBACK, 제어는 고른 타일의 스트림에만.
TEST_F(PlaybackEngineTest, IndependentWhenSyncOff) {
  engine_.setSync(false);
  engine_.setCameras({QStringLiteral("a"), QStringLiteral("b")});
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 2));
  const auto open = server_.receivedOf(proto::MsgType::OpenPlayback);
  EXPECT_EQ(open[0].json, (json{{"stream_id", 1}, {"cameras", {"a"}}, {"start_us", kT}, {"speed", 1.0}}));
  EXPECT_EQ(open[1].json, (json{{"stream_id", 2}, {"cameras", {"b"}}, {"start_us", kT}, {"speed", 1.0}}));
  engine_.setTarget(1);
  engine_.setSpeed(2);
  engine_.pause();
  ASSERT_TRUE(waitReceived(proto::MsgType::Control, 2));
  const auto ctl = server_.receivedOf(proto::MsgType::Control);
  EXPECT_EQ(ctl[0].json, (json{{"stream_id", 2}, {"op", "speed"}, {"value", 2.0}}));
  EXPECT_EQ(ctl[1].json, (json{{"stream_id", 2}, {"op", "pause"}}));
  EXPECT_EQ(engine_.status(0).speed, 1);
  EXPECT_EQ(engine_.status(1).speed, 2);
  // 고른 타일을 바꾸면 그 타일의 배속 · 재생 상태로 맞춘다
  engine_.setTarget(0);
  EXPECT_EQ(engine_.speed(), 1);
  EXPECT_TRUE(engine_.playing());
  // 카메라 하나짜리 스트림은 하위 stream_id 로도, 그 stream_id 로도 받는다
  sendInfo(sub(2, 0), QStringLiteral("b"), 2);
  ASSERT_TRUE(test::waitFor([&] { return !engine_.status(1).codec.isEmpty(); }));
  EXPECT_TRUE(engine_.status(0).codec.isEmpty());
}

// 열려 있을 때 동기를 바꾸면 지금 위치에서 다시 연다(앞 스트림은 닫는다).
TEST_F(PlaybackEngineTest, ToggleSyncReopens) {
  engine_.setCameras({QStringLiteral("a"), QStringLiteral("b")});
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  engine_.setSync(false);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 3));
  ASSERT_TRUE(waitReceived(proto::MsgType::Close, 1));
  EXPECT_EQ(server_.receivedOf(proto::MsgType::Close)[0].json, (json{{"stream_id", 1}}));
  const auto open = server_.receivedOf(proto::MsgType::OpenPlayback);
  EXPECT_EQ(open[1].json["cameras"], json({"a"}));
  EXPECT_EQ(open[2].json["cameras"], json({"b"}));
  EXPECT_EQ(server_.receivedOf(proto::MsgType::Hello).size(), 1u);  // 연결은 그대로
}

TEST_F(PlaybackEngineTest, ServerErrorsMapToStates) {
  engine_.setCameras({QStringLiteral("a"), QStringLiteral("b")});
  QSignalSpy unsupported(&engine_, &PlaybackEngine::commandUnsupported);
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  engine_.step(1);
  server_.sendJson(proto::MsgType::Error, 0, {{"stream_id", 1}, {"code", "bad_request"}, {"message", "모르는 op 이다: step"}});
  ASSERT_TRUE(test::waitFor([&] { return unsupported.count() == 1; }));
  EXPECT_EQ(unsupported.at(0).at(0).toString(), QStringLiteral("step"));
  EXPECT_EQ(engine_.status(0).state, State::Loading);  // 영상 상태는 그대로
  server_.sendJson(proto::MsgType::Error, 0, {{"stream_id", 99}, {"code", "forbidden"}, {"message", "늦은 오류"}});
  server_.sendJson(proto::MsgType::Error, 0, {{"stream_id", 1}, {"code", "playback_limit"}, {"message", "재생할 수 있는 구간 밖이다"}});
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(1).state == State::Error; }));
  EXPECT_EQ(engine_.status(0).message, QStringLiteral("재생할 수 있는 구간 밖이다"));
  server_.sendJson(proto::MsgType::Error, 0, {{"stream_id", 1}, {"code", "forbidden"}, {"message", "권한 없음"}});
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(0).state == State::NoPermission; }));
  EXPECT_EQ(engine_.status(1).state, State::NoPermission);
}

// 세션 잠금 알림(연결 유지, PRD R8.6 · R13.6) — 오류가 아니라 멈춤. 해제되어 프레임이 다시 오면 같은 연결에서 이어진다.
TEST_F(PlaybackEngineTest, SessionLockPausesInsteadOfError) {
  engine_.setCameras({QStringLiteral("a"), QStringLiteral("b")});
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  sendInfo(sub(1, 0), QStringLiteral("a"));
  sendFrames(sub(1, 0), kT, 5);
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(0).state == State::Playing; }));
  server_.setSessionLock(QStringLiteral("operation"));
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(0).state != State::Playing; }));
  EXPECT_EQ(engine_.status(0).state, State::Loading);
  EXPECT_EQ(engine_.status(1).state, State::Loading);
  EXPECT_TRUE(engine_.playing());
  server_.setSessionLock({});
  sendFrames(sub(1, 0), kT + 5 * kFrameUs, 5);
  EXPECT_TRUE(test::waitFor([&] { return engine_.status(0).state == State::Playing; }));
  EXPECT_EQ(server_.receivedOf(proto::MsgType::Hello).size(), 1u);
  EXPECT_EQ(server_.receivedOf(proto::MsgType::OpenPlayback).size(), 1u);
}

// 잠긴 동안 새로 여는 재생은 거절된 까닭을 보인다
TEST_F(PlaybackEngineTest, OpenWhileLockedShowsReason) {
  server_.setSessionLock(QStringLiteral("operation"));
  engine_.setCameras({QStringLiteral("a")});
  engine_.open(kT);
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(0).state == State::Error; }));
  EXPECT_TRUE(engine_.status(0).message.contains(QStringLiteral("잠"))) << engine_.status(0).message.toStdString();
}

TEST_F(PlaybackEngineTest, EndpointFailures) {
  engine_.setCameras({QStringLiteral("a")});
  endpoint_error_ = net::ApiError{403, QStringLiteral("forbidden"), QStringLiteral("이 카메라의 playback 권한이 없다")};
  engine_.open(kT);
  EXPECT_EQ(engine_.status(0).state, State::NoPermission);
  EXPECT_FALSE(engine_.playing());
  endpoint_error_ = net::ApiError{0, QStringLiteral("network"), QString()};
  engine_.open(kT);
  EXPECT_EQ(engine_.status(0).state, State::Error);
  endpoint_error_.reset();
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  EXPECT_EQ(engine_.status(0).state, State::Loading);
}

// 역재생은 I-frame 만 디코더에 넣는다(GOP 안을 거꾸로 그릴 수 없으므로).
TEST_F(PlaybackEngineTest, ReverseShowsKeyframesOnly) {
  engine_.setSpeed(-1);
  engine_.setCameras({QStringLiteral("a")});
  QSignalSpy decoded(engine_.pipeline(0), &video::LivePipeline::frameReady);
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  EXPECT_EQ(server_.receivedOf(proto::MsgType::OpenPlayback)[0].json["speed"], -1.0);
  sendInfo(sub(1, 0), QStringLiteral("a"));
  sendFrames(sub(1, 0), kT, 10, -1);  // 시험 영상은 5장마다 키 프레임 — 키는 2장
  ASSERT_TRUE(test::waitFor([&] { return decoded.count() >= 2; }, 10000));
  // 표지 I-frame 하나를 더 보낸다 — 같은 연결로 순서대로 오고 디코더도 순서대로 풀므로, 표지가 그려졌을 때 앞의 P-frame 이
  // 디코더에 들어갔다면 이미 그려져 있다(고정 대기 없이 '더 오지 않음' 을 확인)
  const qint64 marker = kT - 40 * kFrameUs;
  const EncodedFrame& key = sample()[0];
  ASSERT_TRUE(key.key);
  server_.sendRaw(FakeMediaServer::frameMessage(sub(1, 0), proto::FrameMeta{marker, uint32_t{proto::kFrameKey}, nvr::Codec::H264}, *key.data));
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(0).position_us == marker; }, 10000));
  EXPECT_EQ(decoded.count(), 3);  // 키 2장 + 표지 1장
  EXPECT_LE(engine_.status(0).position_us, kT);  // 요청 시각 하한을 두지 않는다(거꾸로 가므로)
}

TEST_F(PlaybackEngineTest, DisconnectShowsError) {
  engine_.setCameras({QStringLiteral("a")});
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  server_.dropConnections();
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(0).state == State::Error; }));
  EXPECT_TRUE(engine_.status(0).message.startsWith(QStringLiteral("연결 끊김")));
  EXPECT_FALSE(engine_.isOpen());
  // 재생을 누르면 새 연결로 다시 연다
  engine_.play();
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 2));
  EXPECT_EQ(server_.receivedOf(proto::MsgType::Hello).size(), 2u);
}

// 열려 있을 때 카메라를 바꾸면 지금 위치 · 재생 상태로 다시 연다.
TEST_F(PlaybackEngineTest, ChangingCamerasReopens) {
  QSignalSpy reset(&engine_, &PlaybackEngine::tilesReset);
  engine_.setCameras({QStringLiteral("a")});
  engine_.open(kT);
  engine_.pause();
  engine_.setCameras({QStringLiteral("a"), QStringLiteral("c")});
  EXPECT_EQ(reset.count(), 2);
  EXPECT_FALSE(engine_.playing());
  // 앞 스트림은 HELLO_OK 전에 닫혀 대기열에서 빠졌다 — 서버는 새 스트림만 받는다
  ASSERT_TRUE(test::waitFor([&] {
    const auto c = server_.receivedOf(proto::MsgType::Control);
    return !c.empty() && c.back().json == json{{"stream_id", 2}, {"op", "pause"}};
  }));
  const auto open = server_.receivedOf(proto::MsgType::OpenPlayback);
  ASSERT_FALSE(open.empty());
  EXPECT_EQ(open.back().json, (json{{"stream_id", 2}, {"cameras", {"a", "c"}}, {"start_us", kT}, {"speed", 1.0}}));
}

// 노드를 넘는 재생(PRD R7.5 · R19.7 「클라이언트가 이어 붙인다: 경계 5초 전 다음 노드에 미리 연결」): 카메라마다 구간 목록
// (media-endpoint endpoints[])을 받아 지금 구간의 노드에서 재생하고, 경계 5초 전에 다음 노드에 티켓 HELLO 로 미리 연결한다(그때
// 경계부터 목록을 다시 받는다 — 티켓 유효 60초). 경계 시각의 프레임이 오면 앞 스트림을 닫고 다음 노드에 경계부터 OPEN_PLAYBACK.
TEST_F(PlaybackEngineTest, StitchesAcrossNodesPreconnectingFiveSecondsBefore) {
  FakeMediaServer b;
  ASSERT_TRUE(b.listen());
  const qint64 edge = kT + 8'000'000;
  const qint64 end = std::numeric_limits<int64_t>::max();
  QList<qint64> plan_from;
  engine_.setPlan([&](const QString& camera, qint64 from, PlaybackEngine::PlanDone done) {
    EXPECT_EQ(camera, QStringLiteral("a"));
    plan_from << from;
    std::vector<net::MediaEndpoint> eps;
    if (from < edge) eps.push_back(at(QStringLiteral("n1"), server_.port(), QStringLiteral("tA"), from, edge));
    eps.push_back(at(QStringLiteral("n2"), b.port(), QStringLiteral("tB"), std::max(from, edge), end));
    done(eps, {});
  });
  engine_.setCameras({QStringLiteral("a")});
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  EXPECT_EQ(server_.receivedOf(proto::MsgType::OpenPlayback)[0].json,
            (json{{"stream_id", 1}, {"cameras", {"a"}}, {"start_us", kT}, {"speed", 1.0}}));
  EXPECT_EQ(plan_from, QList<qint64>{kT});
  sendFrames(sub(1, 0), kT, 3);
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(0).state == State::Playing; }));
  EXPECT_TRUE(b.receivedOf(proto::MsgType::Hello).empty());  // 경계 5초 전보다 앞 — 아직 붙지 않는다

  sendFrames(sub(1, 0), edge - 5'000'000, 1);  // 경계 5초 전
  ASSERT_TRUE(test::waitFor([&] { return b.receivedOf(proto::MsgType::Hello).size() == 1; }));
  EXPECT_EQ(b.receivedOf(proto::MsgType::Hello)[0].json.value("ticket", ""), "tB");
  EXPECT_EQ(plan_from, (QList<qint64>{kT, edge}));
  EXPECT_TRUE(b.receivedOf(proto::MsgType::OpenPlayback).empty());  // 미리 연결만

  sendFrames(sub(1, 0), edge, 1);  // 경계
  ASSERT_TRUE(test::waitFor([&] { return b.receivedOf(proto::MsgType::OpenPlayback).size() == 1; }));
  EXPECT_EQ(b.receivedOf(proto::MsgType::OpenPlayback)[0].json,
            (json{{"stream_id", 1}, {"cameras", {"a"}}, {"start_us", edge}, {"speed", 1.0}}));
  ASSERT_TRUE(waitReceived(proto::MsgType::Close, 1));
  EXPECT_EQ(server_.receivedOf(proto::MsgType::Close)[0].stream_id, 1u);
  EXPECT_EQ(b.receivedOf(proto::MsgType::Hello).size(), 1u);  // 미리 연결한 것을 쓴다

  // 다음 노드의 프레임이 그 타일로
  b.sendJson(proto::MsgType::StreamInfo, sub(1, 0),
             {{"stream_id", sub(1, 0)}, {"camera", "a"}, {"parent_stream_id", 1}, {"codec", "h264"}, {"width", 320},
              {"height", 180}, {"extradata", ""}});
  sendFrames(sub(1, 0), edge, 10, 1, &b);
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(0).position_us >= edge + 6 * kFrameUs; }, 10000));
  EXPECT_EQ(engine_.status(0).state, State::Playing);
  EXPECT_GE(engine_.position(), edge);

  // 제어는 지금 노드의 스트림으로
  engine_.pause();
  ASSERT_TRUE(test::waitFor([&] { return b.receivedOf(proto::MsgType::Control).size() == 1; }));
  EXPECT_EQ(b.receivedOf(proto::MsgType::Control)[0].json.value("op", ""), "pause");
}

// 다음 노드에 닿지 않으면(연결 거부) 그 구간의 alternates 를 차례로 쓴다(PRD R7.5 겹침 선택 · alternates).
TEST_F(PlaybackEngineTest, FallsBackToAlternateWhenNextNodeUnreachable) {
  quint16 dead = 0;
  {
    FakeMediaServer gone;
    ASSERT_TRUE(gone.listen());
    dead = gone.port();
  }
  FakeMediaServer c;
  ASSERT_TRUE(c.listen());
  const qint64 edge = kT + 8'000'000;
  engine_.setPlan([&](const QString&, qint64 from, PlaybackEngine::PlanDone done) {
    std::vector<net::MediaEndpoint> eps;
    if (from < edge) eps.push_back(at(QStringLiteral("n1"), server_.port(), QStringLiteral("tA"), from, edge));
    net::MediaEndpoint next = at(QStringLiteral("n2"), dead, QStringLiteral("tB"), std::max(from, edge), edge + 60'000'000);
    next.alternates.push_back(at(QStringLiteral("n3"), c.port(), QStringLiteral("tC"), 0, 0));
    eps.push_back(next);
    done(eps, {});
  });
  engine_.setCameras({QStringLiteral("a")});
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  sendFrames(sub(1, 0), edge - 4'000'000, 1);
  ASSERT_TRUE(test::waitFor([&] { return c.receivedOf(proto::MsgType::Hello).size() == 1; }, 10000));
  EXPECT_EQ(c.receivedOf(proto::MsgType::Hello)[0].json.value("ticket", ""), "tC");
  sendFrames(sub(1, 0), edge, 1);
  ASSERT_TRUE(test::waitFor([&] { return c.receivedOf(proto::MsgType::OpenPlayback).size() == 1; }));
  EXPECT_EQ(c.receivedOf(proto::MsgType::OpenPlayback)[0].json.value("start_us", int64_t{0}), edge);
  EXPECT_NE(engine_.status(0).state, State::Error);
}

// 리뷰 M1: 앞 노드 구간이 경계 5초 전 프레임 없이 GAP · EOS 로 끝나면(장애 조치 틈 — 서버가 틈을 앞 endpoint 로 덮어 to_us 가
// 다음 노드 시작이다) 미리 연결을 못 한다. 그때 열 때 받은 티켓(유효 60초)으로 붙지 않고 계획을 경계부터 다시 받아 새 티켓으로 붙는다.
TEST_F(PlaybackEngineTest, RefetchesPlanAtEdgeWhenSegmentEndsBeforePreconnect) {
  FakeMediaServer b;
  ASSERT_TRUE(b.listen());
  const qint64 edge = kT + 60'000'000;
  QList<qint64> plan_from;
  engine_.setPlan([&](const QString&, qint64 from, PlaybackEngine::PlanDone done) {
    plan_from << from;
    const QString ticket = QStringLiteral("tB-%1").arg(plan_from.size());  // 받을 때마다 새 티켓
    std::vector<net::MediaEndpoint> eps;
    if (from < edge) eps.push_back(at(QStringLiteral("n1"), server_.port(), QStringLiteral("tA"), from, edge));
    eps.push_back(at(QStringLiteral("n2"), b.port(), ticket, std::max(from, edge), edge + 60'000'000));
    done(eps, {});
  });
  engine_.setCameras({QStringLiteral("a")});
  engine_.open(kT);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  sendFrames(sub(1, 0), kT, 3);  // 경계 5초 전에 한참 못 미친다
  ASSERT_TRUE(test::waitFor([&] { return engine_.status(0).state == State::Playing; }));
  EXPECT_TRUE(b.receivedOf(proto::MsgType::Hello).empty());
  // 앞 노드에 이 뒤 녹화가 없다
  server_.sendJson(proto::MsgType::Gap, sub(1, 0), {{"stream_id", sub(1, 0)}, {"from_us", kT + 3 * kFrameUs}, {"next_us", nullptr}});
  ASSERT_TRUE(test::waitFor([&] { return b.receivedOf(proto::MsgType::Hello).size() == 1; }));
  EXPECT_EQ(plan_from, (QList<qint64>{kT, edge}));
  EXPECT_EQ(b.receivedOf(proto::MsgType::Hello)[0].json.value("ticket", ""), "tB-2");  // 열 때의 tB-1 이 아니다
  ASSERT_TRUE(test::waitFor([&] { return b.receivedOf(proto::MsgType::OpenPlayback).size() == 1; }));
  EXPECT_EQ(b.receivedOf(proto::MsgType::OpenPlayback)[0].json.value("start_us", int64_t{0}), edge);
  ASSERT_TRUE(waitReceived(proto::MsgType::Close, 1));
  EXPECT_NE(engine_.status(0).state, State::Gap);
}
