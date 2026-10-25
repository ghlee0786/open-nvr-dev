// src/video 디코딩 시험 — 실제 인코딩 영상(H.264 · H.265)을 FFmpeg 로 디코딩한다.
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QSignalSpy>
#include <QTest>
#include <gtest/gtest.h>

#include "common/clock.h"
#include "support/qt_test_util.h"
#include "support/sample_video.h"
#include "ui/theme.h"
#include "video/live_pipeline.h"
#include "video/video_decoder.h"
#include "video/video_widget.h"

using namespace nvr::client;
using namespace nvr::client::video;
using nvr::Codec;

namespace {

constexpr int kW = 320, kH = 240;

const char* codecLabel(Codec c) { return c == Codec::H264 ? "H264" : "H265"; }

// 30 fps 간격으로 넣는다(실제 수신처럼). ts 는 offset 만큼 밀어 이어 붙일 수 있게 한다.
void feedPaced(LivePipeline& p, const std::vector<EncodedFrame>& frames, int64_t ts_offset = 0) {
  for (const auto& f : frames) {
    EncodedFrame c = f;
    c.ts_us += ts_offset;
    p.pushFrame(c);
    QTest::qWait(33);
  }
}

// 소프트웨어 경로는 repaint 가 바로 그리고, OpenGL 경로(실제 화면에서 손으로 돌릴 때)는 안쪽 위젯이 다음 갱신에 그린다 —
// 쌓인 갱신을 처리하고 끝낸다(고정 시간을 기다리지 않는다 — 단언은 grab() 이 그 자리에서 다시 그린 그림으로 한다).
void repaintNow(QWidget& w) {
  w.repaint();
  QCoreApplication::processEvents();
}

// 조건이 맞을 때까지 GOP 를 30 fps 로 계속 넣는다 — 바퀴 수가 아니라 시간 상한(부하에 대비해 넉넉히)으로 끝낸다.
template <class Round, class Pred>
bool roundsUntil(Round round, Pred done, int timeout_ms = 60000) {
  QElapsedTimer t;
  t.start();
  while (!done() && t.elapsed() < timeout_ms) round();
  return done();
}

class Decode : public ::testing::TestWithParam<Codec> {};

}  // namespace

// LOW_DELAY · 프레임 스레딩 끔 · B 프레임 없음 → 입력 하나마다 바로 출력 하나(출력 지연 0프레임).
TEST_P(Decode, LowDelayOutputsOnFirstKeyFrame) {
  const Codec codec = GetParam();
  const auto frames = test::makeSampleStream(codec, kW, kH, 20, 10);
  for (bool prefer_hw : {false, true}) {
    VideoDecoder dec;
    QString err;
    ASSERT_TRUE(dec.open(codec, {}, prefer_hw, &err)) << err.toStdString();
    for (size_t i = 0; i < frames.size(); ++i) {
      std::vector<std::shared_ptr<VideoFrame>> out;
      ASSERT_TRUE(dec.decode(frames[i].data->data(), frames[i].data->size(), frames[i].ts_us, out, &err))
          << i << ": " << err.toStdString();
      ASSERT_EQ(out.size(), 1u) << codecLabel(codec) << " " << dec.name().toStdString() << " 입력 " << i;
      EXPECT_EQ(out[0]->ts_us, frames[i].ts_us);
      EXPECT_EQ(out[0]->width, kW);
      EXPECT_EQ(out[0]->height, kH);
      EXPECT_FALSE(out[0]->planes[0].isEmpty());
    }
    EXPECT_FALSE(dec.name().isEmpty());
    if (!prefer_hw) EXPECT_FALSE(dec.hardware());
    std::printf("[ 정보 ] %s 디코더: %s\n", codecLabel(codec), qPrintable(dec.name()));
  }
}

TEST_P(Decode, PipelinePutsLatestFrameInSlot) {
  const Codec codec = GetParam();
  const auto frames = test::makeSampleStream(codec, kW, kH, 30, 10);
  LivePipeline p;
  QSignalSpy first(&p, &LivePipeline::firstFrame);
  QSignalSpy changed(&p, &LivePipeline::decoderChanged);
  StreamInfo info;
  info.codec = codec;
  info.width = kW, info.height = kH;
  p.setStreamInfo(info);
  feedPaced(p, frames);
  ASSERT_TRUE(test::waitFor([&] { return p.latency().decoded == frames.size(); }, 10000))
      << "decoded " << p.latency().decoded;
  const auto s = p.latency();
  // 표시용 프레임은 모두 슬롯에 들어가거나 늦어서 건너뛴다(PC 가 몹시 바쁘면 건너뜀이 생길 수 있다).
  EXPECT_EQ(p.slot()->serial() + s.skipped, frames.size());
  const auto latest = p.slot()->latest();
  ASSERT_TRUE(latest) << "건너뜀 " << s.skipped;
  EXPECT_EQ(latest->width, kW);
  EXPECT_EQ(latest->height, kH);
  if (s.skipped == 0) EXPECT_EQ(latest->ts_us, frames.back().ts_us) << "최신 프레임만 남는다";
  EXPECT_GT(latest->timing.recv_us, 0);
  EXPECT_GE(latest->timing.decoded_us, latest->timing.decode_start_us);
  EXPECT_EQ(first.count(), 1);
  ASSERT_GE(changed.count(), 1);
  EXPECT_EQ(changed.last().at(0).toString(), p.decoderName());
  EXPECT_EQ(changed.last().at(1).toBool(), p.hardwareActive());
  EXPECT_EQ(s.width, kW);
  EXPECT_FALSE(p.iOnly());
}

INSTANTIATE_TEST_SUITE_P(Codecs, Decode, ::testing::Values(Codec::H264, Codec::H265),
                         [](const auto& info) { return std::string(codecLabel(info.param)); });

// GOP 캐시: 앞 9개는 catch_up(디코딩만), 마지막 하나만 표시용
TEST(LivePipeline, CatchUpDecodedButNotDisplayed) {
  auto frames = test::makeSampleStream(Codec::H264, kW, kH, 10, 10);
  for (size_t i = 0; i + 1 < frames.size(); ++i) {
    frames[i].catch_up = true;
    frames[i].frame_flags = kFrameCatchUp;
  }
  LivePipeline p;
  QSignalSpy ready(&p, &LivePipeline::frameReady);
  for (const auto& f : frames) p.pushFrame(f);
  ASSERT_TRUE(test::waitFor([&] { return p.latency().decoded == frames.size(); }, 10000));
  // 표시 판단(슬롯에 넣음 또는 늦어서 건너뜀)을 받는 것은 마지막 하나뿐이다.
  EXPECT_EQ(p.slot()->serial() + p.latency().skipped, 1u) << "catch_up 은 표시 카운트에 들어가지 않는다";
  if (p.slot()->serial() == 1) {
    ASSERT_TRUE(test::waitFor([&] { return ready.count() >= 1; }));
    EXPECT_EQ(p.slot()->latest()->ts_us, frames.back().ts_us);
    EXPECT_EQ(ready.count(), 1);
  }
}

// 꺼낼 시각보다 200 ms 넘게 늦은 프레임은 디코딩만 하고 표시하지 않는다(다음 키 프레임까지).
TEST(LivePipeline, LateFramesAreSkipped) {
  const auto frames = test::makeSampleStream(Codec::H264, kW, kH, 10, 10);
  LivePipeline p;
  // 디코더를 여는 시간은 늦음으로 치지 않으므로 먼저 한 GOP 로 디코더를 연다.
  for (const auto& f : frames) p.pushFrame(f);
  ASSERT_TRUE(test::waitFor([&] { return p.latency().decoded == frames.size(); }, 10000));
  const uint64_t serial = p.slot()->serial();
  const uint64_t skipped = p.latency().skipped;

  const int64_t old = monoUs() - 500'000;
  for (auto f : frames) {
    f.ts_us += 1'000'000;
    f.timing.recv_us = old;
    p.pushFrame(f);
  }
  ASSERT_TRUE(test::waitFor([&] { return p.latency().decoded == 2 * frames.size(); }, 10000));
  EXPECT_EQ(p.latency().skipped - skipped, frames.size());
  EXPECT_EQ(p.slot()->serial(), serial) << "늦은 GOP 는 하나도 표시하지 않는다";
}

// 디코더를 느리게 흉내 내면 I-ONLY 로 내려가고(T8), 느림이 풀리면 스스로 돌아온다.
TEST(LivePipeline, OverloadEntersIOnlyAndRecovers) {
  const auto gop = test::makeSampleStream(Codec::H264, kW, kH, 30, 10);
  LivePipeline p;
  QSignalSpy overload(&p, &LivePipeline::overloadChanged);
  p.setDecodeDelayForTest(80);
  int64_t offset = 0;
  auto round = [&] {
    feedPaced(p, gop, offset);
    offset += static_cast<int64_t>(gop.size()) * 1'000'000 / 30;
  };
  ASSERT_TRUE(roundsUntil(round, [&] { return p.iOnly(); })) << "80 ms 디코딩 · 30 fps 인데 I-ONLY 로 가지 않았다";
  ASSERT_GE(overload.count(), 1);
  EXPECT_TRUE(overload.at(0).at(0).toBool());
  EXPECT_TRUE(p.latency().i_only);
  // I-ONLY 동안 표시되는 것은 키 프레임뿐
  const uint64_t serial = p.slot()->serial();
  round();
  EXPECT_LE(p.slot()->serial() - serial, 3u + 1u);

  p.setDecodeDelayForTest(0);
  EXPECT_TRUE(roundsUntil(round, [&] { return !p.iOnly(); })) << "느림이 풀렸는데 돌아오지 않았다";
  ASSERT_TRUE(test::waitFor([&] { return overload.count() >= 2; }));
  EXPECT_FALSE(overload.last().at(0).toBool());
  // 돌아온 뒤에는 모든 프레임이 다시 표시된다.
  const uint64_t before = p.slot()->serial();
  round();
  // 디코딩은 다른 스레드에서 돈다 — 바쁜 PC 에서는 마지막으로 넣은 프레임들이 아직 슬롯에 오지 않았을 수 있다.
  EXPECT_TRUE(test::waitFor([&] { return p.slot()->serial() - before >= 20u; }, 10000))
      << "표시 " << p.slot()->serial() - before;
}

// 하드웨어 디코딩이 오류를 되풀이하면 소프트웨어로 내려가고 decoderChanged(…, false) 로 알린다.
TEST(LivePipeline, HardwareFailureFallsBackToSoftware) {
  const auto frames = test::makeSampleStream(Codec::H264, kW, kH, 60, 10);
  for (auto fault : {LivePipeline::HwFault::DecodeFails, LivePipeline::HwFault::OpenFails}) {
    LivePipeline p;
    p.setHwFaultForTest(fault);
    QSignalSpy changed(&p, &LivePipeline::decoderChanged);
    feedPaced(p, frames);
    ASSERT_TRUE(test::waitFor([&] { return p.slot()->latest() != nullptr; }, 10000));
    ASSERT_GE(changed.count(), 1);
    EXPECT_FALSE(changed.last().at(1).toBool());
    EXPECT_TRUE(changed.last().at(0).toString().endsWith(QStringLiteral(" SW")));
    EXPECT_FALSE(p.hardwareActive());
    EXPECT_EQ(p.slot()->latest()->width, kW);
    for (const auto& args : changed)
      std::printf("[ 정보 ] decoderChanged(%s, %d)\n", qPrintable(args.at(0).toString()), args.at(1).toBool());
  }
}

TEST(LivePipeline, ResetClearsSlotAndCounters) {
  const auto frames = test::makeSampleStream(Codec::H264, kW, kH, 10, 10);
  LivePipeline p;
  QSignalSpy first(&p, &LivePipeline::firstFrame);
  for (const auto& f : frames) p.pushFrame(f);
  ASSERT_TRUE(test::waitFor([&] { return p.latency().decoded == frames.size(); }, 10000));
  p.reset();
  EXPECT_FALSE(p.slot()->latest());
  EXPECT_EQ(p.latency().decoded, 0u);
  // 다음 키 프레임부터 다시 — firstFrame 도 다시 온다.
  feedPaced(p, frames, 1'000'000);
  ASSERT_TRUE(test::waitFor([&] { return p.latency().decoded == frames.size(); }, 10000));
  EXPECT_EQ(first.count(), 2);
}

// 오프스크린에서는 GL 컨텍스트를 못 만든다 → QPainter 소프트웨어 경로로 그리고 표시 직후 markDisplayed.
TEST(VideoWidget, SoftwarePathOffscreen) {
  const auto frames = test::makeSampleStream(Codec::H264, kW, kH, 10, 10);
  LivePipeline p;
  VideoWidget w;
  EXPECT_FALSE(w.usesOpenGl());
  w.resize(480, 240);  // 4:3 영상 → 좌우에 배경 띠
  w.setPipeline(&p);
  w.setOverlayMode(OverlayMode::Detail);
  EXPECT_EQ(w.overlayMode(), OverlayMode::Detail);
  EXPECT_EQ(w.effectiveOverlayMode(), OverlayMode::Summary);  // 높이 240 — 자세히는 360 이상에서만
  w.show();
  EXPECT_TRUE(w.lastFrameImage().isNull());
  feedPaced(p, frames);
  ASSERT_TRUE(test::waitFor([&] { return p.latency().displayed >= 1; }, 10000));
  const QImage img = w.lastFrameImage();
  ASSERT_FALSE(img.isNull());
  EXPECT_EQ(img.size(), QSize(kW, kH));
  // testsrc 는 검지 않은 색 막대가 있다 — 변환 결과가 전부 검정이면 안 된다.
  int bright = 0;
  for (int x = 0; x < kW; x += 16) bright += qGray(img.pixel(x, kH / 2)) > 64;
  EXPECT_GT(bright, 3);

  const QImage shot = w.grab().toImage();
  const QColor bar = shot.pixelColor(5, shot.height() - 5);  // 왼쪽 위는 오버레이
  EXPECT_EQ(bar, ui::videoColor(u"vbg")) << "종횡비 유지 · 배경 vbg";
  const auto s = p.latency();
  EXPECT_GE(s.displayed, 1u);
  EXPECT_GE(s.samples, 1);
  EXPECT_GT(s.client_p50_ms, 0);
  EXPECT_TRUE(formatLatencyOverlay(s).contains(p.decoderName()));

  w.resize(640, 400);
  EXPECT_EQ(w.effectiveOverlayMode(), OverlayMode::Detail);
  w.setOverlayMode(OverlayMode::Off);
  EXPECT_EQ(w.effectiveOverlayMode(), OverlayMode::Off);
}

TEST(VideoWidget, OverlayModeCycle) {
  EXPECT_EQ(nextOverlayMode(OverlayMode::Off), OverlayMode::Summary);
  EXPECT_EQ(nextOverlayMode(OverlayMode::Summary), OverlayMode::Detail);
  EXPECT_EQ(nextOverlayMode(OverlayMode::Detail), OverlayMode::Off);
}

TEST(VideoWidget, HoldLastFrameAcrossReset) {
  const auto frames = test::makeSampleStream(Codec::H264, kW, kH, 10, 10);
  LivePipeline p;
  VideoWidget w;
  w.resize(kW, kH);
  w.setPipeline(&p);
  w.show();
  feedPaced(p, frames);
  ASSERT_TRUE(test::waitFor([&] { return !w.lastFrameImage().isNull(); }, 10000));

  // 가운데 줄에서 가장 밝은 점이 흐림 뒤 어두워져야 한다.
  const QImage plain = w.grab().toImage();
  int bx = 0;
  for (int x = 0; x < kW; ++x)
    if (qGray(plain.pixel(x, kH / 2)) > qGray(plain.pixel(bx, kH / 2))) bx = x;
  ASSERT_GT(qGray(plain.pixel(bx, kH / 2)), 100);

  w.setHoldLastFrame(true);
  w.setDimmed(true);
  p.reset();
  repaintNow(w);
  EXPECT_FALSE(w.lastFrameImage().isNull()) << "T7: 새 첫 화면까지 이전 화면 유지";
  const QImage dim = w.grab().toImage();
  EXPECT_LT(qGray(dim.pixel(bx, kH / 2)), qGray(plain.pixel(bx, kH / 2)) / 2) << "T4: 흐리게";

  w.setHoldLastFrame(false);
  repaintNow(w);
  EXPECT_TRUE(w.lastFrameImage().isNull());
}
