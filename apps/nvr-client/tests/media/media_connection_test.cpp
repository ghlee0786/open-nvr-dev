// src/media 시험 — MediaConnection(계약 8)을 가짜 Media 서버와 맞물려 본다.
#include <atomic>
#include <vector>

#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>
#include <QThread>
#include <gtest/gtest.h>

#include "media/media_connection.h"
#include "nvrcore/encoding.h"
#include "support/fake_media_server.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using namespace nvr::client::media;
using nvr::client::test::FakeMediaServer;
using nlohmann::json;
namespace proto = nvr::media;

namespace {

// H.264 IDR(nal 5) · P(nal 1) 액세스 유닛
const std::vector<uint8_t> kIdr{0, 0, 0, 1, 0x67, 0x42, 0x00, 0x1f, 0, 0, 0, 1, 0x65, 0x88, 0x84, 0x21, 0xa0};
const std::vector<uint8_t> kP1{0, 0, 0, 1, 0x41, 0x9a, 0x02, 0x03};
const std::vector<uint8_t> kP2{0, 0, 0, 1, 0x41, 0x9a, 0x04, 0x05, 0x06};

class MediaConnectionTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(server_.listen());
    server_.setAllowedTokens({QStringLiteral("tok")});
    server_.setAllowedTickets({QStringLiteral("tkt")});
    QObject::connect(&conn_, &MediaConnection::frame, &conn_, [this](const EncodedFrame& f) { frames_.push_back(f); });
    QObject::connect(&conn_, &MediaConnection::streamInfo, &conn_, [this](const StreamInfo& s) { infos_.push_back(s); });
  }

  void start(const MediaAuth& auth = {{}, QStringLiteral("tok")}) {
    conn_.connectTo(QStringLiteral("127.0.0.1"), server_.port(), auth);
  }
  // 연결하고 HELLO_OK 까지 기다린다.
  void connectReady() {
    QSignalSpy ready(&conn_, &MediaConnection::ready);
    start();
    ASSERT_TRUE(test::waitFor([&] { return ready.count() == 1; })) << "ready 가 오지 않았다";
    ASSERT_TRUE(conn_.isReady());
  }
  // 서버가 받은 type 메시지가 n 개가 될 때까지
  bool waitReceived(proto::MsgType type, size_t n, int ms = 5000) {
    return test::waitFor([&] { return server_.receivedOf(type).size() >= n; }, ms);
  }

  FakeMediaServer server_;
  MediaConnection conn_;
  std::vector<EncodedFrame> frames_;
  std::vector<StreamInfo> infos_;
};

FakeMediaServer::Stream h264Stream(std::vector<std::vector<uint8_t>> aus, bool frame_times = true) {
  FakeMediaServer::Stream s;
  s.codec = nvr::Codec::H264;
  s.width = 640;
  s.height = 360;
  s.extradata = {0, 0, 0, 1, 0x67, 0x42, 0, 0, 0, 1, 0x68, 0xce};
  s.aus = std::move(aus);
  s.fps = 50;
  s.frame_times = frame_times;
  return s;
}

std::vector<uint8_t> bytesOf(const EncodedFrame& f) { return f.data ? *f.data : std::vector<uint8_t>{}; }

}  // namespace

TEST_F(MediaConnectionTest, HelloWithToken) {
  connectReady();
  const auto hello = server_.receivedOf(proto::MsgType::Hello);
  ASSERT_EQ(hello.size(), 1u);
  EXPECT_EQ(hello[0].json, (json{{"token", "tok"}, {"client", "nvr-client/0.1"}}));
  EXPECT_EQ(hello[0].stream_id, 0u);
}

TEST_F(MediaConnectionTest, HelloPrefersTicket) {
  QSignalSpy ready(&conn_, &MediaConnection::ready);
  start({QStringLiteral("tkt"), QStringLiteral("tok")});
  ASSERT_TRUE(test::waitFor([&] { return ready.count() == 1; }));
  EXPECT_TRUE(ready.at(0).at(0).toString().startsWith(QStringLiteral("fake-")));
  const auto hello = server_.receivedOf(proto::MsgType::Hello);
  ASSERT_EQ(hello.size(), 1u);
  EXPECT_EQ(hello[0].json, (json{{"ticket", "tkt"}, {"client", "nvr-client/0.1"}}));
}

TEST_F(MediaConnectionTest, HelloRejected) {
  QSignalSpy err(&conn_, &MediaConnection::serverError);
  QSignalSpy disc(&conn_, &MediaConnection::disconnected);
  QSignalSpy ready(&conn_, &MediaConnection::ready);
  start({{}, QStringLiteral("wrong")});
  ASSERT_TRUE(test::waitFor([&] { return disc.count() == 1; }));
  ASSERT_EQ(err.count(), 1);
  EXPECT_EQ(err.at(0).at(0).toString(), QStringLiteral("unauthorized"));
  EXPECT_EQ(err.at(0).at(2).toUInt(), 0u);
  EXPECT_FALSE(disc.at(0).at(0).toString().isEmpty());
  EXPECT_EQ(ready.count(), 0);
  EXPECT_FALSE(conn_.isReady());
}

// HELLO_OK 전에 부른 open 은 대기열에 있다가 HELLO 뒤 순서대로 나간다. 아직 안 나간 스트림의 close 는 대기열에서 뺀다.
TEST_F(MediaConnectionTest, QueuesUntilReady) {
  server_.setStream(h264Stream({kIdr}));
  EXPECT_EQ(conn_.openLive(QStringLiteral("cam1")), 1u);  // 연결 전
  start();
  EXPECT_FALSE(conn_.isReady());
  EXPECT_EQ(conn_.openPlayback({QStringLiteral("cam1"), QStringLiteral("cam2")}, 1000, 2.0), 2u);
  EXPECT_EQ(conn_.openLive(QStringLiteral("cam3")), 3u);
  conn_.close(3);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenPlayback, 1));
  QTest::qWait(100);

  const auto& all = server_.received();
  ASSERT_GE(all.size(), 3u);
  EXPECT_EQ(all[0].type, proto::MsgType::Hello);
  EXPECT_EQ(all[1].type, proto::MsgType::OpenLive);
  EXPECT_EQ(all[1].json["stream_id"], 1);
  EXPECT_EQ(all[2].type, proto::MsgType::OpenPlayback);
  EXPECT_EQ(all[2].json, (json{{"stream_id", 2}, {"cameras", {"cam1", "cam2"}}, {"start_us", 1000}, {"speed", 2.0}}));
  EXPECT_EQ(server_.receivedOf(proto::MsgType::OpenLive).size(), 1u);
  EXPECT_TRUE(server_.receivedOf(proto::MsgType::Close).empty());
}

TEST_F(MediaConnectionTest, OpenLiveJson) {
  connectReady();
  EXPECT_EQ(conn_.openLive(QStringLiteral("cam1"), QStringLiteral("auto"), QSize(640, 360)), 1u);
  EXPECT_EQ(conn_.openLive(QStringLiteral("cam2"), QStringLiteral("main")), 2u);
  EXPECT_EQ(conn_.openLive(QStringLiteral("cam3")), 3u);
  ASSERT_TRUE(waitReceived(proto::MsgType::OpenLive, 3));
  const auto open = server_.receivedOf(proto::MsgType::OpenLive);
  EXPECT_EQ(open[0].json, (json{{"stream_id", 1}, {"camera", "cam1"}, {"stream", "auto"}, {"tile_px", {{"w", 640}, {"h", 360}}}}));
  EXPECT_EQ(open[0].stream_id, 1u);
  EXPECT_EQ(open[1].json, (json{{"stream_id", 2}, {"camera", "cam2"}, {"stream", "main"}}));
  EXPECT_EQ(open[2].json, (json{{"stream_id", 3}, {"camera", "cam3"}, {"stream", "auto"}}));
}

// 라이브 미리 연결(PRD R13.3) — OPEN_LIVE{prefetch:true} 뒤 CONTROL{play}. 연결 전에 불러도 그 순서로 나간다
TEST_F(MediaConnectionTest, OpenLivePrefetchJson) {
  const uint32_t sid = conn_.openLive(QStringLiteral("cam1"), QStringLiteral("auto"), QSize(640, 360), true);
  conn_.play(sid);
  start();
  ASSERT_TRUE(waitReceived(proto::MsgType::Control, 1));
  const auto& all = server_.received();
  ASSERT_GE(all.size(), 3u);
  EXPECT_EQ(all[1].json, (json{{"stream_id", 1}, {"camera", "cam1"}, {"stream", "auto"},
                               {"tile_px", {{"w", 640}, {"h", 360}}}, {"prefetch", true}}));
  EXPECT_EQ(all[2].json, (json{{"stream_id", 1}, {"op", "play"}}));
}

TEST_F(MediaConnectionTest, ControlAndCloseJson) {
  connectReady();
  const uint32_t sid = conn_.openPlayback({QStringLiteral("cam1")}, 5, 1.0);
  conn_.control(sid, QStringLiteral("seek"), int64_t{123456});
  conn_.control(sid, QStringLiteral("pause"), nullptr);
  conn_.close(sid);
  ASSERT_TRUE(waitReceived(proto::MsgType::Close, 1));
  const auto ctl = server_.receivedOf(proto::MsgType::Control);
  ASSERT_EQ(ctl.size(), 2u);
  EXPECT_EQ(ctl[0].json, (json{{"stream_id", 1}, {"op", "seek"}, {"value", 123456}}));
  EXPECT_EQ(ctl[1].json, (json{{"stream_id", 1}, {"op", "pause"}}));
  EXPECT_EQ(server_.receivedOf(proto::MsgType::Close)[0].json, (json{{"stream_id", 1}}));
}

// 재생 제어 도우미는 서버 계약의 op 이름 · value 를 그대로 싣는다.
TEST_F(MediaConnectionTest, PlaybackControlHelpers) {
  connectReady();
  const uint32_t sid = conn_.openPlayback({QStringLiteral("cam1"), QStringLiteral("cam2")}, 1000, 0.25);
  conn_.play(sid);
  conn_.pause(sid);
  conn_.seek(sid, 1'761'000'000'000'000);
  conn_.setSpeed(sid, -8);
  conn_.setSpeed(sid, 0.25);
  conn_.step(sid, 1);
  conn_.step(sid, -5);  // 방향만 본다
  ASSERT_TRUE(waitReceived(proto::MsgType::Control, 7));
  const auto open = server_.receivedOf(proto::MsgType::OpenPlayback);
  ASSERT_EQ(open.size(), 1u);
  EXPECT_EQ(open[0].json, (json{{"stream_id", 1}, {"cameras", {"cam1", "cam2"}}, {"start_us", 1000}, {"speed", 0.25}}));
  const auto ctl = server_.receivedOf(proto::MsgType::Control);
  EXPECT_EQ(ctl[0].json, (json{{"stream_id", 1}, {"op", "play"}}));
  EXPECT_EQ(ctl[1].json, (json{{"stream_id", 1}, {"op", "pause"}}));
  EXPECT_EQ(ctl[2].json, (json{{"stream_id", 1}, {"op", "seek"}, {"value", 1'761'000'000'000'000}}));
  EXPECT_EQ(ctl[3].json, (json{{"stream_id", 1}, {"op", "speed"}, {"value", -8.0}}));
  EXPECT_EQ(ctl[4].json, (json{{"stream_id", 1}, {"op", "speed"}, {"value", 0.25}}));
  EXPECT_EQ(ctl[5].json, (json{{"stream_id", 1}, {"op", "step"}, {"value", 1}}));
  EXPECT_EQ(ctl[6].json, (json{{"stream_id", 1}, {"op", "step"}, {"value", -1}}));
}

// 재생 STREAM_INFO 의 하위 스트림 부모 · display_from_us 는 playbackInfo 로 따로 온다(라이브 STREAM_INFO 에는 없다).
TEST_F(MediaConnectionTest, PlaybackInfoParsed) {
  QSignalSpy pb(&conn_, &MediaConnection::playbackInfo);
  connectReady();
  const uint32_t sub = 0x80000000u + 1 * 16 + 1;
  server_.sendJson(proto::MsgType::StreamInfo, sub,
                   {{"stream_id", sub}, {"camera", "cam2"}, {"parent_stream_id", 1}, {"codec", "h264"}, {"width", 2},
                    {"height", 2}, {"extradata", ""}, {"display_from_us", 4242}});
  server_.sendJson(proto::MsgType::StreamInfo, 2,
                   {{"stream_id", 2}, {"camera", "cam9"}, {"codec", "h264"}, {"width", 2}, {"height", 2}, {"extradata", ""}});
  server_.sendJson(proto::MsgType::StreamInfo, 3,
                   {{"stream_id", 3}, {"camera", "cam3"}, {"parent_stream_id", 7}, {"codec", "h265"}, {"extradata", ""}});
  ASSERT_TRUE(test::waitFor([&] { return infos_.size() == 3; }));
  ASSERT_EQ(pb.count(), 2);
  EXPECT_EQ(infos_[0].stream_id, sub);
  EXPECT_EQ(infos_[0].camera, QStringLiteral("cam2"));
  EXPECT_EQ(pb.at(0).at(0).toUInt(), sub);
  EXPECT_EQ(pb.at(0).at(1).toUInt(), 1u);
  EXPECT_EQ(pb.at(0).at(2).toLongLong(), 4242);
  EXPECT_EQ(pb.at(1).at(0).toUInt(), 3u);
  EXPECT_EQ(pb.at(1).at(1).toUInt(), 7u);
  EXPECT_EQ(pb.at(1).at(2).toLongLong(), -1);
}

// 서버가 모르는 op 에 답하는 ERROR 를 가려낸다(화면은 '서버 준비 중').
TEST(MediaConnectionStatic, UnsupportedOp) {
  EXPECT_TRUE(MediaConnection::isUnsupportedOp(QStringLiteral("bad_request"), QStringLiteral("모르는 op 이다: zoom")));
  EXPECT_TRUE(MediaConnection::isUnsupportedOp(QStringLiteral("not_implemented"), {}));
  EXPECT_TRUE(MediaConnection::isUnsupportedOp(QStringLiteral("unsupported"), QStringLiteral("x")));
  EXPECT_FALSE(MediaConnection::isUnsupportedOp(QStringLiteral("bad_request"), QStringLiteral("배속이 틀렸다")));
  EXPECT_FALSE(MediaConnection::isUnsupportedOp(QStringLiteral("playback_limit"), QStringLiteral("모르는 op")));
}

TEST_F(MediaConnectionTest, StreamInfoParsed) {
  auto s = h264Stream({});
  s.codec = nvr::Codec::H265;
  s.width = 1920;
  s.height = 1080;
  s.profile = QStringLiteral("main");
  server_.setStream(s, QStringLiteral("cam9"));
  connectReady();
  conn_.openLive(QStringLiteral("cam9"));
  ASSERT_TRUE(test::waitFor([&] { return infos_.size() == 1; }));
  const StreamInfo& i = infos_[0];
  EXPECT_EQ(i.stream_id, 1u);
  EXPECT_EQ(i.camera, QStringLiteral("cam9"));
  EXPECT_EQ(i.codec, nvr::Codec::H265);
  EXPECT_EQ(i.width, 1920);
  EXPECT_EQ(i.height, 1080);
  EXPECT_EQ(i.profile, QStringLiteral("main"));
  EXPECT_EQ(i.extradata, QByteArray(reinterpret_cast<const char*>(s.extradata.data()), static_cast<qsizetype>(s.extradata.size())));
}

TEST_F(MediaConnectionTest, FramesWithTimes) {
  server_.setStream(h264Stream({kIdr, kP1, kP2}));
  connectReady();
  conn_.openLive(QStringLiteral("cam1"));
  ASSERT_TRUE(test::waitFor([&] { return frames_.size() >= 6; }));
  for (size_t n = 0; n < frames_.size(); ++n) {
    const EncodedFrame& f = frames_[n];
    EXPECT_EQ(f.stream_id, 1u);
    EXPECT_EQ(f.codec, nvr::Codec::H264);
    EXPECT_EQ(bytesOf(f), (std::vector<std::vector<uint8_t>>{kIdr, kP1, kP2}[n % 3])) << n;
    EXPECT_GT(f.timing.server_rx_us, 0);
    EXPECT_GE(f.timing.server_tx_us, f.timing.server_rx_us);
    EXPECT_GT(f.timing.recv_us, 0);
    if (n > 0) EXPECT_GT(f.ts_us, frames_[n - 1].ts_us);
  }
}

TEST_F(MediaConnectionTest, FrameTimesExactValues) {
  connectReady();
  proto::FrameMeta meta{777, proto::kFrameKey, nvr::Codec::H264};
  const auto with = FakeMediaServer::frameMessage(4, meta, kIdr, std::pair<int64_t, int64_t>{111111, 222222});
  const auto without = FakeMediaServer::frameMessage(5, meta, kP1);
  server_.sendRaw(with);
  server_.sendRaw(without);
  ASSERT_TRUE(test::waitFor([&] { return frames_.size() == 2; }));
  EXPECT_EQ(frames_[0].stream_id, 4u);
  EXPECT_EQ(frames_[0].ts_us, 777);
  EXPECT_EQ(frames_[0].timing.server_rx_us, 111111);
  EXPECT_EQ(frames_[0].timing.server_tx_us, 222222);
  EXPECT_EQ(bytesOf(frames_[0]), kIdr);
  EXPECT_EQ(frames_[1].stream_id, 5u);
  EXPECT_EQ(frames_[1].timing.server_rx_us, 0);
  EXPECT_EQ(frames_[1].timing.server_tx_us, 0);
  EXPECT_EQ(bytesOf(frames_[1]), kP1);
}

TEST_F(MediaConnectionTest, FramesWithoutTimes) {
  server_.setStream(h264Stream({kIdr, kP1}, false));
  connectReady();
  conn_.openLive(QStringLiteral("cam1"));
  ASSERT_TRUE(test::waitFor([&] { return frames_.size() >= 2; }));
  EXPECT_EQ(bytesOf(frames_[0]), kIdr);
  EXPECT_EQ(bytesOf(frames_[1]), kP1);
  for (const auto& f : frames_) {
    EXPECT_EQ(f.timing.server_rx_us, 0);
    EXPECT_EQ(f.timing.server_tx_us, 0);
    EXPECT_GT(f.timing.recv_us, 0);
  }
}

TEST_F(MediaConnectionTest, KeyAndCatchUpFlags) {
  auto s = h264Stream({kIdr, kP1, kP2});
  s.catch_up = 2;
  s.loop = false;
  server_.setStream(s);
  connectReady();
  conn_.openLive(QStringLiteral("cam1"));
  ASSERT_TRUE(test::waitFor([&] { return frames_.size() == 3; }));
  EXPECT_TRUE(frames_[0].key);
  EXPECT_TRUE(frames_[0].catch_up);
  EXPECT_FALSE(frames_[1].key);
  EXPECT_TRUE(frames_[1].catch_up);
  EXPECT_FALSE(frames_[2].key);
  EXPECT_FALSE(frames_[2].catch_up);
  EXPECT_EQ(frames_[0].frame_flags, proto::kFrameKey | kFrameCatchUp);
  EXPECT_EQ(frames_[2].frame_flags, 0u);
}

// 여러 메시지를 이어 붙여 1바이트씩 보낸다 — 부분 수신 · 연속 수신을 함께 본다.
TEST_F(MediaConnectionTest, ByteByByte) {
  QSignalSpy gaps(&conn_, &MediaConnection::gap);
  // 4초쯤 걸리므로 5초 PING 의 PONG 이 1바이트 흐름 사이에 끼지 않게 한다.
  server_.setIgnorePing(true);
  connectReady();
  std::vector<uint8_t> all = proto::encodeJson(
      proto::MsgType::StreamInfo, 7,
      {{"stream_id", 7}, {"camera", "c"}, {"codec", "h264"}, {"width", 2}, {"height", 2}, {"extradata", ""}});
  const auto f1 = FakeMediaServer::frameMessage(7, {1, proto::kFrameKey, nvr::Codec::H264}, kIdr, std::pair<int64_t, int64_t>{5, 6});
  const auto f2 = FakeMediaServer::frameMessage(7, {2, 0, nvr::Codec::H264}, kP1);
  const auto g = proto::encodeJson(proto::MsgType::Gap, 7, {{"stream_id", 7}, {"from_us", 3}, {"next_us", 9}});
  for (const auto* m : {&f1, &f2, &g}) all.insert(all.end(), m->begin(), m->end());
  for (size_t i = 0; i < all.size(); ++i) {
    server_.sendRaw(std::span<const uint8_t>(&all[i], 1));
    QTest::qWait(1);
  }
  ASSERT_TRUE(test::waitFor([&] { return gaps.count() == 1; }));
  ASSERT_EQ(infos_.size(), 1u);
  EXPECT_EQ(infos_[0].stream_id, 7u);
  ASSERT_EQ(frames_.size(), 2u);
  EXPECT_EQ(bytesOf(frames_[0]), kIdr);
  EXPECT_EQ(frames_[0].timing.server_rx_us, 5);
  EXPECT_EQ(frames_[0].timing.server_tx_us, 6);
  EXPECT_EQ(bytesOf(frames_[1]), kP1);
  EXPECT_EQ(gaps.at(0).at(2).toLongLong(), 9);
  EXPECT_TRUE(conn_.isReady());
}

TEST_F(MediaConnectionTest, LargeFrame4MB) {
  std::vector<uint8_t> big(4u << 20);
  for (size_t i = 0; i < big.size(); ++i) big[i] = static_cast<uint8_t>(i * 131 + (i >> 13));
  big[0] = big[1] = big[2] = 0;
  big[3] = 1;
  big[4] = 0x65;
  auto s = h264Stream({big, kP1});
  s.loop = false;
  server_.setStream(s);
  connectReady();
  conn_.openLive(QStringLiteral("cam1"));
  ASSERT_TRUE(test::waitFor([&] { return frames_.size() == 2; }, 15000));
  ASSERT_TRUE(frames_[0].data);
  EXPECT_EQ(frames_[0].data->size(), big.size());
  EXPECT_TRUE(*frames_[0].data == big);
  EXPECT_TRUE(frames_[0].key);
  EXPECT_EQ(bytesOf(frames_[1]), kP1);
}

TEST_F(MediaConnectionTest, GapAndEos) {
  QSignalSpy gaps(&conn_, &MediaConnection::gap);
  QSignalSpy eos(&conn_, &MediaConnection::eos);
  connectReady();
  server_.sendJson(proto::MsgType::Gap, 2, {{"stream_id", 2}, {"from_us", 100}, {"next_us", 250}});
  server_.sendJson(proto::MsgType::Gap, 2, {{"stream_id", 2}, {"from_us", 300}, {"next_us", nullptr}});
  server_.sendJson(proto::MsgType::Eos, 2, {{"stream_id", 2}});
  ASSERT_TRUE(test::waitFor([&] { return eos.count() == 1; }));
  ASSERT_EQ(gaps.count(), 2);
  EXPECT_EQ(gaps.at(0).at(0).toUInt(), 2u);
  EXPECT_EQ(gaps.at(0).at(1).toLongLong(), 100);
  EXPECT_EQ(gaps.at(0).at(2).toLongLong(), 250);
  EXPECT_EQ(gaps.at(1).at(1).toLongLong(), 300);
  EXPECT_EQ(gaps.at(1).at(2).toLongLong(), -1);
  EXPECT_EQ(eos.at(0).at(0).toUInt(), 2u);
}

// HELLO 뒤의 ERROR 는 스트림 오류다 — 연결은 그대로 둔다.
TEST_F(MediaConnectionTest, ServerErrorAfterReady) {
  QSignalSpy err(&conn_, &MediaConnection::serverError);
  QSignalSpy disc(&conn_, &MediaConnection::disconnected);
  connectReady();
  conn_.openLive(QStringLiteral("nocam"));  // 가짜 서버에 스트림이 없으면 not_found
  ASSERT_TRUE(test::waitFor([&] { return err.count() == 1; }));
  server_.sendJson(proto::MsgType::Error, 0, {{"code", "forbidden"}, {"message", "권한 없음"}, {"stream_id", 3}});
  ASSERT_TRUE(test::waitFor([&] { return err.count() == 2; }));
  EXPECT_EQ(err.at(0).at(0).toString(), QStringLiteral("not_found"));
  EXPECT_EQ(err.at(0).at(2).toUInt(), 1u);
  EXPECT_EQ(err.at(1).at(0).toString(), QStringLiteral("forbidden"));
  EXPECT_EQ(err.at(1).at(1).toString(), QStringLiteral("권한 없음"));
  EXPECT_EQ(err.at(1).at(2).toUInt(), 3u);
  QTest::qWait(50);
  EXPECT_EQ(disc.count(), 0);
  EXPECT_TRUE(conn_.isReady());
}

TEST_F(MediaConnectionTest, PingPong) {
  conn_.setKeepAliveMs(100, 5000);
  connectReady();
  // 클라이언트 → 서버 PING(주기)
  ASSERT_TRUE(waitReceived(proto::MsgType::Ping, 2, 3000));
  // 서버 → 클라이언트 PING 에 PONG
  server_.sendJson(proto::MsgType::Ping, 0, nullptr);
  ASSERT_TRUE(waitReceived(proto::MsgType::Pong, 1));
}

// 서버가 PONG 을 하면 한도를 넘겨도 살아 있고, 아무것도 안 보내면 한도 뒤 끊긴다.
TEST_F(MediaConnectionTest, NoResponseDisconnects) {
  QSignalSpy disc(&conn_, &MediaConnection::disconnected);
  // 한도는 PING 간격의 10배 — 다른 작업이 함께 도는 검사 PC 에서도 PONG 이 한도 안에 오게.
  conn_.setKeepAliveMs(100, 1000);
  connectReady();
  QTest::qWait(2500);
  EXPECT_EQ(disc.count(), 0);
  EXPECT_TRUE(conn_.isReady());

  server_.setIgnorePing(true);
  ASSERT_TRUE(test::waitFor([&] { return disc.count() == 1; }, 5000));
  EXPECT_EQ(disc.at(0).at(0).toString(), QStringLiteral("응답 없음"));
  EXPECT_FALSE(conn_.isReady());
}

TEST_F(MediaConnectionTest, BadMagicIsProtocolError) {
  QSignalSpy disc(&conn_, &MediaConnection::disconnected);
  connectReady();
  std::vector<uint8_t> junk(32, 0xAB);
  server_.sendRaw(junk);
  ASSERT_TRUE(test::waitFor([&] { return disc.count() == 1; }));
  EXPECT_EQ(disc.at(0).at(0).toString(), QStringLiteral("프로토콜 오류"));
  EXPECT_FALSE(conn_.isReady());
}

// 서버가 끊으면 disconnected, 스스로 끊으면 신호 없음. 다시 연결하면 stream_id 는 1부터.
TEST_F(MediaConnectionTest, DisconnectAndReconnect) {
  QSignalSpy disc(&conn_, &MediaConnection::disconnected);
  connectReady();
  EXPECT_EQ(conn_.openLive(QStringLiteral("cam1")), 1u);
  server_.dropConnections();
  ASSERT_TRUE(test::waitFor([&] { return disc.count() == 1; }));
  EXPECT_FALSE(disc.at(0).at(0).toString().isEmpty());
  EXPECT_FALSE(conn_.isReady());

  connectReady();
  EXPECT_EQ(conn_.openLive(QStringLiteral("cam1")), 1u);
  conn_.disconnectFromServer();
  EXPECT_FALSE(conn_.isReady());
  ASSERT_TRUE(test::waitFor([&] { return server_.connectionCount() == 0; }));
  QTest::qWait(50);
  EXPECT_EQ(disc.count(), 1);
}

TEST_F(MediaConnectionTest, ConnectRefused) {
  QSignalSpy disc(&conn_, &MediaConnection::disconnected);
  const quint16 port = server_.port();
  server_.close();
  conn_.connectTo(QStringLiteral("127.0.0.1"), port, {{}, QStringLiteral("tok")});
  ASSERT_TRUE(test::waitFor([&] { return disc.count() == 1; }, 10000));
  EXPECT_FALSE(disc.at(0).at(0).toString().isEmpty());
}

// 다른 스레드로 옮긴 연결을 GUI 스레드에서 부른다 — 소켓 · 타이머 · 신호가 그 스레드에서 돈다.
TEST(MediaConnectionThread, MovedToThread) {
  FakeMediaServer server;
  ASSERT_TRUE(server.listen());
  server.setStream(h264Stream({kIdr, kP1, kP2}));

  QThread worker;
  worker.start();
  auto* conn = new MediaConnection;
  conn->moveToThread(&worker);
  QObject::connect(&worker, &QThread::finished, conn, &QObject::deleteLater);
  conn->setKeepAliveMs(100, 5000);

  std::atomic<bool> emitted_in_worker{true};
  QObject::connect(conn, &MediaConnection::frame, conn,
                   [&](const EncodedFrame&) {
                     if (QThread::currentThread() != &worker) emitted_in_worker = false;
                   },
                   Qt::DirectConnection);
  QObject receiver;
  std::vector<EncodedFrame> frames;
  QObject::connect(conn, &MediaConnection::frame, &receiver, [&](const EncodedFrame& f) { frames.push_back(f); });

  conn->connectTo(QStringLiteral("127.0.0.1"), server.port(), {{}, QStringLiteral("x")});
  EXPECT_EQ(conn->openLive(QStringLiteral("cam1")), 1u);
  ASSERT_TRUE(test::waitFor([&] { return frames.size() >= 3; }));
  EXPECT_TRUE(conn->isReady());
  EXPECT_TRUE(emitted_in_worker);
  EXPECT_EQ(bytesOf(frames[0]), kIdr);
  ASSERT_TRUE(test::waitFor([&] { return server.receivedOf(proto::MsgType::Ping).size() >= 1; }));

  worker.quit();
  ASSERT_TRUE(worker.wait(5000));
}
