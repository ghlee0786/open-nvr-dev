// src/video 순수 계산 시험 — 지터 버퍼 · 늦은 프레임 건너뛰기 · I-ONLY 판단 · 지연 백분위 · 오버레이 문자열
#include <random>

#include <gtest/gtest.h>

#include "video/jitter_buffer.h"
#include "video/latency_stats.h"

using namespace nvr::client;
using namespace nvr::client::video;

namespace {

constexpr int64_t kFrameUs = 33'333;
constexpr int64_t kBase = 1'000'000'000;

EncodedFrame frameAt(int i, int64_t recv_us, bool key = false, bool catch_up = false) {
  EncodedFrame f;
  f.ts_us = i * kFrameUs;
  f.key = key;
  f.catch_up = catch_up;
  f.timing.recv_us = recv_us;
  return f;
}

// 30 fps 로 n 개를 넣는다. 도착은 제 시각 + [0, jitter_ms) 의 균등 난수 지연.
void feed(JitterBuffer& jb, int n, int jitter_ms, unsigned seed = 7) {
  std::mt19937 rng(seed);
  std::uniform_int_distribution<int64_t> delay(0, jitter_ms > 0 ? jitter_ms * 1000 - 1 : 0);
  for (int i = 0; i < n; ++i) {
    const int64_t recv = kBase + i * kFrameUs + (jitter_ms > 0 ? delay(rng) : 0);
    jb.push(frameAt(i, recv), recv);
    while (jb.pop(recv + 1'000'000)) {
    }
  }
}

}  // namespace

TEST(JitterBuffer, SteadyArrivalKeepsTargetNearZero) {
  JitterBuffer jb;
  feed(jb, 300, 0);
  EXPECT_LE(jb.targetMs(), 1);
  // 고른 도착이면 기다리지 않고 바로 꺼낸다.
  const int64_t recv = kBase + 300 * kFrameUs;
  jb.push(frameAt(300, recv), recv);
  EXPECT_LE(jb.nextDueUs() - recv, 1000);
  EXPECT_TRUE(jb.pop(recv + 1000).has_value());
}

TEST(JitterBuffer, JitteryArrivalRaisesTargetUpTo80ms) {
  JitterBuffer mild;
  feed(mild, 300, 40);
  EXPECT_GE(mild.targetMs(), 10) << "0~40 ms 흔들림";
  EXPECT_LE(mild.targetMs(), JitterBuffer::kLiveMaxMs);

  JitterBuffer wild;
  feed(wild, 300, 400);
  EXPECT_EQ(wild.targetMs(), JitterBuffer::kLiveMaxMs) << "0~400 ms 흔들림이어도 상한 80 ms";

  // 흔들림이 사라지면 다시 내려온다.
  JitterBuffer calm;
  feed(calm, 300, 60);
  const int high = calm.targetMs();
  for (int i = 300; i < 600; ++i) {
    const int64_t recv = kBase + i * kFrameUs + 70'000;
    calm.push(frameAt(i, recv), recv);
    while (calm.pop(recv + 1'000'000)) {
    }
  }
  EXPECT_LT(calm.targetMs(), high / 2 + 1);
}

TEST(JitterBuffer, EarlyFrameWaitsLateFrameGoesNow) {
  JitterBuffer jb;
  feed(jb, 300, 40);
  // 가장 이르게 온 경우(지연 0) → 목표만큼 기다린다.
  const int64_t early = kBase + 300 * kFrameUs;
  jb.push(frameAt(300, early), early);
  const int target_us = jb.targetMs() * 1000;
  ASSERT_GT(target_us, 0);
  EXPECT_FALSE(jb.pop(early).has_value());
  EXPECT_NEAR(static_cast<double>(jb.nextDueUs() - early), target_us, 2000);
  EXPECT_TRUE(jb.pop(early + target_us + 2000).has_value());
  // 많이 늦게 온 프레임은 바로 나간다.
  const int64_t late = kBase + 301 * kFrameUs + 200'000;
  jb.push(frameAt(301, late), late);
  EXPECT_TRUE(jb.pop(late).has_value());
}

TEST(JitterBuffer, PlaybackIsFixed300ms) {
  JitterBuffer jb(JitterBuffer::Mode::Playback);
  EXPECT_EQ(jb.targetMs(), 300);
  feed(jb, 100, 400);
  EXPECT_EQ(jb.targetMs(), 300);
  JitterBuffer fresh(JitterBuffer::Mode::Playback);
  fresh.push(frameAt(0, kBase), kBase);
  EXPECT_EQ(fresh.nextDueUs(), kBase + 300'000);
  EXPECT_FALSE(fresh.pop(kBase + 299'000).has_value());
  EXPECT_TRUE(fresh.pop(kBase + 300'000).has_value());
}

TEST(JitterBuffer, CatchUpBypassesBufferAndStats) {
  JitterBuffer jb(JitterBuffer::Mode::Playback);
  // GOP 캐시가 한꺼번에 온다 — 기다리지 않고, 밀림(backlog)으로도 세지 않는다.
  for (int i = 0; i < 20; ++i) jb.push(frameAt(i, kBase, i == 0, true), kBase);
  EXPECT_EQ(jb.nextDueUs(), kBase);
  EXPECT_EQ(jb.dueBacklog(kBase), 0u);
  for (int i = 0; i < 20; ++i) {
    auto it = jb.pop(kBase);
    ASSERT_TRUE(it.has_value());
    EXPECT_EQ(it->frame.ts_us, i * kFrameUs) << "도착 순서 유지";
  }
  JitterBuffer live;
  for (int i = 0; i < 30; ++i) live.push(frameAt(i, kBase + (i % 2) * 300'000, false, true), kBase);
  EXPECT_EQ(live.targetMs(), 0) << "catch_up 은 도착 통계에 넣지 않는다";
}

TEST(JitterBuffer, ClearDropsEverything) {
  JitterBuffer jb;
  feed(jb, 100, 100);
  jb.push(frameAt(100, kBase), kBase);
  jb.clear();
  EXPECT_EQ(jb.size(), 0u);
  EXPECT_EQ(jb.targetMs(), 0);
  EXPECT_EQ(jb.nextDueUs(), -1);
}

TEST(LateFrameGate, SkipsDisplayOver200msUntilNextKey) {
  LateFrameGate g;
  EXPECT_TRUE(g.admit(true, kBase, kBase + 10'000));
  EXPECT_TRUE(g.admit(false, kBase, kBase + 200'000)) << "정확히 200 ms 는 표시";
  EXPECT_FALSE(g.admit(false, kBase, kBase + 250'000)) << "200 ms 초과 → 건너뜀";
  EXPECT_FALSE(g.admit(false, kBase, kBase + 1'000)) << "제때 온 P 프레임도 다음 키 프레임까지 건너뜀";
  EXPECT_EQ(g.skipped(), 2u);
  EXPECT_TRUE(g.admit(true, kBase, kBase + 1'000)) << "키 프레임에서 복귀";
  EXPECT_FALSE(g.admit(true, kBase, kBase + 500'000)) << "키 프레임도 늦으면 건너뜀";
  EXPECT_EQ(g.skipped(), 3u);
  g.reset();
  g.forceSkip();
  EXPECT_FALSE(g.admit(false, kBase, kBase));
  EXPECT_TRUE(g.admit(true, kBase, kBase));
}

TEST(OverloadGuard, EntersOnSustainedBacklogAndRecovers) {
  OverloadGuard g;
  int64_t t = kBase;
  // 잠깐 쌓였다 풀리는 것은 과부하가 아니다.
  EXPECT_FALSE(g.update(5, 10'000, kFrameUs, t));
  EXPECT_FALSE(g.update(0, 10'000, kFrameUs, t += 100'000));
  EXPECT_FALSE(g.update(5, 10'000, kFrameUs, t += 100'000));
  EXPECT_FALSE(g.iOnly());
  // 0.5초 넘게 쌓여 있으면 I-ONLY
  bool changed = false;
  for (int i = 0; i < 10 && !changed; ++i) changed = g.update(6, 80'000, kFrameUs, t += 80'000);
  EXPECT_TRUE(changed);
  EXPECT_TRUE(g.iOnly());
  // 디코딩이 여전히 느리면(프레임 간격의 절반 이상) 돌아오지 않는다.
  for (int i = 0; i < 20; ++i) EXPECT_FALSE(g.update(0, 80'000, kFrameUs, t += 333'000));
  EXPECT_TRUE(g.iOnly());
  // 여유가 2초 이어지면 복귀
  changed = false;
  int n = 0;
  for (; n < 30 && !changed; ++n) changed = g.update(0, 2'000, kFrameUs, t += 333'000);
  EXPECT_TRUE(changed);
  EXPECT_FALSE(g.iOnly());
  EXPECT_GE(n, 6) << "2초 이어져야 복귀";
}

TEST(LatencyStats, Percentiles) {
  std::vector<double> v;
  for (int i = 100; i >= 1; --i) v.push_back(i);
  EXPECT_EQ(percentile(v, 50), 50);
  EXPECT_EQ(percentile(v, 99), 99);
  EXPECT_EQ(percentile(v, 100), 100);
  EXPECT_EQ(percentile(v, 0), 1);
  EXPECT_EQ(percentile({}, 50), 0);
  EXPECT_EQ(percentile({7}, 99), 7);
  EXPECT_EQ(percentile({1, 2, 3, 1000}, 50), 2);
  EXPECT_EQ(percentile({1, 2, 3, 1000}, 99), 1000);
}

TEST(LatencyStats, WindowKeepsRecentFrames) {
  LatencyWindow w(10);
  // 오래된 느린 프레임 5개 뒤에 빠른 프레임 10개 → 창에는 빠른 것만
  for (int i = 0; i < 15; ++i) {
    FrameTiming t;
    const int64_t at = kBase + i * kFrameUs;
    const int64_t slow = i < 5 ? 100'000 : 0;
    t.server_rx_us = 5'000'000 + i;
    t.server_tx_us = t.server_rx_us + 2'000;
    t.recv_us = at;
    t.decode_start_us = at + 1'000 + slow;
    t.decoded_us = t.decode_start_us + 4'000;
    t.displayed_us = t.decoded_us + 3'000;
    w.add(t);
  }
  LatencyStats s;
  w.fill(s);
  EXPECT_EQ(s.samples, 10);
  EXPECT_EQ(s.server_samples, 10);
  EXPECT_DOUBLE_EQ(s.server_p50_ms, 2.0);
  EXPECT_DOUBLE_EQ(s.queue_p99_ms, 1.0);
  EXPECT_DOUBLE_EQ(s.decode_p50_ms, 4.0);
  EXPECT_DOUBLE_EQ(s.present_p50_ms, 3.0);
  EXPECT_DOUBLE_EQ(s.client_p99_ms, 8.0);
  EXPECT_NEAR(s.fps, 30.0, 0.1);
}

TEST(LatencyStats, OverlayTextHasValues) {
  LatencyStats s;
  s.samples = 30;
  s.server_samples = 30;
  s.server_p50_ms = 1.2, s.server_p99_ms = 3.4;
  s.queue_p50_ms = 5.5, s.queue_p99_ms = 9.5;
  s.decode_p50_ms = 2.5, s.decode_p99_ms = 7.24;
  s.present_p50_ms = 6.0, s.present_p99_ms = 11.0;
  s.client_p50_ms = 14.0, s.client_p99_ms = 27.5;
  s.jitter_target_ms = 18;
  s.decoder = QStringLiteral("h264 D3D11VA");
  s.hardware = true;
  s.width = 1920, s.height = 1080;
  s.fps = 29.97;
  s.skipped = 4, s.decoded = 120, s.displayed = 116;
  const QString text = formatLatencyOverlay(s);
  for (const char* want : {"서버 내부", "p50 1.2 · p99 3.4 ms", "수신→디코딩  p50 5.5 · p99 9.5 ms",
                           "디코딩  p50 2.5 · p99 7.2 ms", "디코딩→표시  p50 6.0 · p99 11.0 ms",
                           "수신→표시  p50 14.0 · p99 27.5 ms", "지터 목표  18 ms", "h264 D3D11VA (HW)",
                           "1920×1080 · 30.0 fps", "건너뜀  4"})
    EXPECT_TRUE(text.contains(QString::fromUtf8(want))) << want << "\n" << text.toStdString();
  EXPECT_FALSE(text.contains(QStringLiteral("I-ONLY")));
  s.i_only = true;
  EXPECT_TRUE(formatLatencyOverlay(s).contains(QStringLiteral("I-ONLY")));
  // 표본이 없으면 값 대신 —
  const QString empty = formatLatencyOverlay(LatencyStats{});
  EXPECT_TRUE(empty.contains(QStringLiteral("서버 내부(tx−rx)  —"))) << empty.toStdString();
  EXPECT_TRUE(empty.contains(QStringLiteral("SW")));
}

TEST(LatencyStats, SummaryIsOneLine) {
  LatencyStats s;
  s.samples = 30;
  s.client_p50_ms = 14.0, s.client_p99_ms = 27.46;
  s.fps = 29.97;
  s.hardware = true;
  EXPECT_EQ(formatLatencySummary(s), QStringLiteral("수신→표시 p50 14.0 · p99 27.5 ms · 30 fps · HW"));
  s.i_only = true;
  EXPECT_TRUE(formatLatencySummary(s).endsWith(QStringLiteral(" · I-ONLY")));
  EXPECT_EQ(formatLatencySummary(LatencyStats{}), QStringLiteral("수신→표시 — · — fps · SW"));
  EXPECT_FALSE(formatLatencySummary(s).contains(QLatin1Char('\n')));
}
