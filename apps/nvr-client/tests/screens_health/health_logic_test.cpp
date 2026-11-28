// 스트림 진단 · 시스템 상태 순수 계산 시험 — 진단 응답 해석 · 시도 요약(성공 · 실패 · 끊김 · 진행 중) · 단계 워터폴 ·
// 지연 판정(p95 목표를 p50 · p99 로) · 녹화 무결성 칸 · 표기.
#include <gtest/gtest.h>

#include "screens/health/health_logic.h"

using namespace nvr::client;
using namespace nvr::client::screens::health;
using nlohmann::json;

namespace {

json stage(const char* name, qint64 t, bool ok = true, bool skipped = false, const char* detail = "") {
  return {{"stage", name}, {"t_ms", t}, {"ok", ok}, {"skipped", skipped}, {"detail", detail}};
}

json fullAttempt(int n, qint64 started) {
  return {{"attempt", n},
          {"started_us", started},
          {"ok", true},
          {"stages", json::array({stage("RESOLVE", 1), stage("TCP_CONNECT", 4), stage("OPTIONS", 16), stage("DESCRIBE", 34),
                                  stage("AUTH", 56), stage("SETUP", 71), stage("PLAY", 87), stage("FIRST_RTP", 117),
                                  stage("FIRST_KEYFRAME", 757), stage("STREAMING", 757)})}};
}

json fastAttempt(int n) {
  return {{"attempt", n},
          {"started_us", 2000},
          {"ok", true},
          {"stages", json::array({stage("RESOLVE", 0), stage("TCP_CONNECT", 3), stage("OPTIONS", 3, true, true, "캐시"),
                                  stage("DESCRIBE", 3, true, true), stage("AUTH", 22), stage("SETUP", 38), stage("PLAY", 53),
                                  stage("FIRST_RTP", 81), stage("FIRST_KEYFRAME", 491), stage("STREAMING", 491)})}};
}

json failedAttempt(int n) {
  return {{"attempt", n},
          {"started_us", 3000},
          {"ok", false},
          {"stages", json::array({stage("RESOLVE", 1), stage("TCP_CONNECT", 2000, false, false, "연결 거부"),
                                  stage("FAILED", 2000, false, false, "TCP_CONNECT: 연결 거부")})}};
}

}  // namespace

TEST(HealthLogic, ParsesDiagnostics) {
  const json body = {{"camera_id", "c1"},
                     {"channels",
                      {{"record",
                        {{"state", "streaming"},
                         {"attempts", json::array({fullAttempt(1, 1000)})},
                         {"stats", {{"bitrate_kbps", 4100.0}, {"fps", 20.0}, {"lost", 3}, {"jitter_ms", 1.5}, {"clock_skew_ms", 2400}}}}},
                       {"live", {{"state", "idle"}, {"attempts", json::array()}, {"stats", {{"bitrate_kbps", 0}, {"fps", 0}}}}}}}};
  const CameraDiag d = diagnosticsFromJson(body);
  EXPECT_EQ(d.record.state, QStringLiteral("streaming"));
  EXPECT_DOUBLE_EQ(d.record.bitrate_kbps, 4100.0);
  EXPECT_EQ(d.record.lost, 3);
  ASSERT_TRUE(d.record.clock_skew_ms.has_value());
  EXPECT_EQ(*d.record.clock_skew_ms, 2400);
  ASSERT_EQ(d.record.attempts.size(), 1u);
  EXPECT_EQ(d.record.attempts[0].stages.size(), 10u);
  EXPECT_EQ(d.live.state, QStringLiteral("idle"));
  EXPECT_FALSE(d.live.clock_skew_ms.has_value());
  // 모르는 모양은 빈 값
  EXPECT_TRUE(diagnosticsFromJson(json::array()).record.attempts.empty());
}

TEST(HealthLogic, SummarizesAttempts) {
  const CameraDiag d = diagnosticsFromJson(
      {{"channels", {{"record", {{"attempts", json::array({fullAttempt(1, 1000), fastAttempt(2), failedAttempt(3)})}}}}}});
  const auto& a = d.record.attempts;
  const AttemptRow first = summarizeAttempt(a[0], false);
  EXPECT_EQ(first.path, QStringLiteral("최초 연결"));
  EXPECT_EQ(first.result, AttemptResult::Success);
  EXPECT_EQ(first.stopped_stage, QStringLiteral("STREAMING"));
  EXPECT_EQ(first.first_keyframe_ms, 757);
  EXPECT_EQ(summarizeAttempt(a[1], false).path, QStringLiteral("빠른 재연결"));
  const AttemptRow failed = summarizeAttempt(a[2], true);
  EXPECT_EQ(failed.result, AttemptResult::Failed);
  EXPECT_EQ(failed.stopped_stage, QStringLiteral("TCP_CONNECT"));
  EXPECT_EQ(failed.cause, QStringLiteral("TCP_CONNECT: 연결 거부"));
  EXPECT_EQ(failed.first_keyframe_ms, -1);
  EXPECT_TRUE(isBad(failed.result));
  EXPECT_EQ(resultText(failed.result), QStringLiteral("실패"));

  // STREAMING 뒤 FAILED = 끊김
  Attempt dropped = a[0];
  dropped.stages.push_back({QStringLiteral("FAILED"), QStringLiteral("RTP 5초 무수신"), 9000, false, false});
  const AttemptRow dr = summarizeAttempt(dropped, false);
  EXPECT_EQ(dr.result, AttemptResult::Dropped);
  EXPECT_EQ(dr.stopped_stage, QStringLiteral("STREAMING"));
  EXPECT_EQ(resultText(dr.result), QStringLiteral("끊김"));

  // 끝 표시가 없으면 마지막 시도는 진행 중, 그 앞 시도는 닫힘
  Attempt open = a[2];
  open.stages.resize(1);
  EXPECT_EQ(summarizeAttempt(open, true).result, AttemptResult::InProgress);
  EXPECT_EQ(summarizeAttempt(open, false).result, AttemptResult::Closed);
  EXPECT_FALSE(isBad(AttemptResult::InProgress));
}

TEST(HealthLogic, WaterfallFromCumulativeStages) {
  const CameraDiag d =
      diagnosticsFromJson({{"channels", {{"record", {{"attempts", json::array({fullAttempt(1, 1000), fastAttempt(2), failedAttempt(3)})}}}}}});
  const auto bars = waterfall(d.record.attempts[0]);
  ASSERT_EQ(bars.size(), 9u);  // STREAMING 은 막대가 아니다
  EXPECT_EQ(bars[1].stage, QStringLiteral("TCP_CONNECT"));
  EXPECT_EQ(bars[1].start_ms, 1);
  EXPECT_EQ(bars[1].dur_ms, 3);
  EXPECT_EQ(bars[8].dur_ms, 640);
  EXPECT_EQ(waterfallTotalMs(bars), 757);

  const auto fast = waterfall(d.record.attempts[1]);
  EXPECT_TRUE(fast[2].skipped);
  EXPECT_EQ(fast[2].dur_ms, 0);
  EXPECT_EQ(fast[4].start_ms, 3);  // 생략한 단계는 시간을 쓰지 않는다
  EXPECT_EQ(fast[4].dur_ms, 19);

  const auto failed = waterfall(d.record.attempts[2]);
  ASSERT_EQ(failed.size(), 2u);
  EXPECT_TRUE(failed[1].failed);

  EXPECT_EQ(latestAttempt(d.record, true)->number, 2);
  // 일반 경로는 첫 I-frame 까지 간 시도를 먼저(#3 은 TCP 에서 실패) — 캔버스의 "#1 최초 연결"
  EXPECT_EQ(latestAttempt(d.record, false)->number, 1);
  // 짧은 detail 은 이름에 붙는다(숫자면 →)
  EXPECT_EQ(fast[2].label, QStringLiteral("OPTIONS 캐시"));
  Attempt a401;
  a401.stages = {{QStringLiteral("DESCRIBE"), QStringLiteral("401"), 34, true, false}};
  EXPECT_EQ(waterfall(a401)[0].label, QStringLiteral("DESCRIBE → 401"));
  EXPECT_EQ(latestAttempt(ChannelDiag{}, true), nullptr);
}

TEST(HealthLogic, LatencyVerdicts) {
  video::LatencyStats s;
  auto rows = latencyRows(s);
  ASSERT_EQ(rows.size(), 7u);
  for (const auto& r : rows) {
    EXPECT_EQ(r.verdict, Verdict::None) << r.name.toStdString();
    EXPECT_EQ(msText(r.p50), QStringLiteral("—"));
  }

  s.samples = 300;
  s.server_samples = 300;
  s.server_p50_ms = 1.8;
  s.server_p99_ms = 9.6;
  s.queue_p50_ms = 12;
  s.queue_p99_ms = 58;
  s.client_p50_ms = 20;
  s.client_p99_ms = 30;
  s.decoder = QStringLiteral("d3d11va");
  rows = latencyRows(s);
  EXPECT_EQ(rows[0].verdict, Verdict::Ok);
  EXPECT_EQ(rows[1].verdict, Verdict::None);  // 네트워크는 시계 오프셋 없이 빼지 않는다
  EXPECT_EQ(rows[2].verdict, Verdict::Ok);
  EXPECT_EQ(rows[3].key, QStringLiteral("d3d11va"));
  EXPECT_EQ(rows[5].name, QStringLiteral("PC 합계"));
  EXPECT_TRUE(rows[5].total);
  EXPECT_EQ(rows[5].verdict, Verdict::Ok);  // p99 30 < 40 이면 p95 도 안
  EXPECT_EQ(rows[6].verdict, Verdict::None);

  s.client_p99_ms = 50;
  EXPECT_EQ(latencyRows(s)[5].verdict, Verdict::Unknown);  // p50 20 < 40 ≤ p99 50 → 판정 보류
  s.client_p50_ms = 45;
  s.server_p99_ms = 20;
  rows = latencyRows(s);
  EXPECT_EQ(rows[5].verdict, Verdict::Over);
  EXPECT_EQ(rows[0].verdict, Verdict::Over);
  EXPECT_EQ(verdictText(Verdict::Unknown), QStringLiteral("판정 보류"));
  EXPECT_EQ(rows[5].p95, -1);  // 파이프라인이 p95 를 공개하지 않는다
  EXPECT_EQ(msText(9.64), QStringLiteral("9.6"));
  EXPECT_EQ(msText(58), QStringLiteral("58"));
}

TEST(HealthLogic, IntegrityCells) {
  constexpr qint64 kH = 3'600'000'000LL, kMin = 60'000'000LL;
  const qint64 from = 1'000 * kH;
  const qint64 now = from + 23 * kH + 30 * kMin;  // 마지막 칸 가운데
  const json body = {
      {"cameras",
       json::array({{{"id", "a"}, {"spans", json::array({json::array({from, now, 1})})}},
                    {{"id", "b"},
                     {"spans", json::array({json::array({from, from + 5 * kH, 1}),
                                            json::array({from + 5 * kH + 10 * kMin, now - 20 * kMin, 1})})}},
                    {{"id", "c"}, {"spans", json::array()}}})}};
  IntegrityOptions opt;
  opt.from_us = from;
  opt.now_us = now;
  const auto rows = integrityFromTimeline(body, opt);
  ASSERT_EQ(rows.size(), 3u);
  // 문제 카메라가 먼저
  EXPECT_EQ(rows[0].camera, QStringLiteral("b"));
  EXPECT_EQ(rows[0].cells[5], Cell::Gap);
  EXPECT_EQ(rows[0].cells[4], Cell::Ok);
  EXPECT_EQ(rows[0].cells[23], Cell::Gap);  // 15:10 이후로 끊김(지금 − 2분까지 판정)
  EXPECT_EQ(rows[0].gap_us, 10 * kMin + 18 * kMin);
  EXPECT_TRUE(rows[0].ongoing);
  EXPECT_EQ(gapText(rows[0].gap_us, rows[0].ongoing), QStringLiteral("28분+"));
  EXPECT_EQ(rows[1].camera, QStringLiteral("a"));
  EXPECT_FALSE(rows[1].problem());
  EXPECT_EQ(rows[1].cells[23], Cell::Ok);
  EXPECT_EQ(rows[2].camera, QStringLiteral("c"));
  EXPECT_EQ(rows[2].cells[0], Cell::NoRecording);
  EXPECT_FALSE(rows[2].problem());
  EXPECT_TRUE(integrityFromTimeline(json::object(), opt).empty());
}

TEST(HealthLogic, HealthAndText) {
  const HealthInfo h = healthFromJson({{"kcrypto_state", "APPROVED"}, {"cameras", 48}, {"recording", 45}, {"role", "active"},
                                       {"epoch", 7}});
  EXPECT_EQ(h.cameras, 48);
  EXPECT_EQ(h.recording, 45);
  EXPECT_EQ(h.role, QStringLiteral("active"));
  EXPECT_EQ(h.epoch, 7);
  EXPECT_TRUE(cryptoOk(h.kcrypto_state));
  EXPECT_FALSE(cryptoError(h.kcrypto_state));
  EXPECT_TRUE(cryptoError(QStringLiteral("ERROR")));
  EXPECT_EQ(healthFromJson(json::object()).cameras, -1);

  EXPECT_EQ(skewText(2400), QStringLiteral("+2.4초"));
  EXPECT_EQ(skewText(-192000), QStringLiteral("−3분 12초"));
  EXPECT_EQ(skewText(-20), QStringLiteral("0.0초"));
  EXPECT_EQ(bitrateText(4100), QStringLiteral("4.1 Mbps"));
  EXPECT_EQ(bitrateText(850), QStringLiteral("850 kbps"));
  EXPECT_EQ(gapText(8'200'000, false), QStringLiteral("8.2초"));
  EXPECT_EQ(gapText(0, false), QStringLiteral("0초"));
}

TEST(HealthLogic, DropGapAndAdvice) {
  // #1 이 9초에 끊기고 #2 는 실패, #3(빠른 재연결)이 20초 + 0.491초에 첫 I-frame
  json dropped = fullAttempt(1, 0);
  dropped["stages"].push_back(stage("FAILED", 9000, false, false, "RTP 5초 무수신"));
  json fast = fastAttempt(3);
  fast["started_us"] = 20'000'000;
  const CameraDiag d = diagnosticsFromJson(
      {{"channels",
        {{"record",
          {{"attempts", json::array({dropped, failedAttempt(2), fast})},
           {"stats", {{"gop_ms", 2000}, {"gov_length", 40}, {"codec", "H.265"}}}}}}}});
  EXPECT_EQ(dropGapUs(d.record, 0), 20'491'000 - 9'000'000);
  EXPECT_EQ(dropGapUs(d.record, 1), -1);  // 끊김이 아니다
  ASSERT_TRUE(d.record.gop_ms.has_value());
  EXPECT_EQ(d.record.codec, QStringLiteral("H.265"));
  EXPECT_EQ(adviceGovLength(d.record), 20);
  ChannelDiag ok_gop;
  ok_gop.gop_ms = 1000;
  ok_gop.gov_length = 20;
  EXPECT_FALSE(adviceGovLength(ok_gop).has_value());
  EXPECT_FALSE(adviceGovLength(ChannelDiag{}).has_value());  // 서버가 GOP 를 주지 않음
}

TEST(HealthLogic, LatencyWindowAggregates) {
  auto snap = [](qint64 t, double p50, double p99, uint64_t displayed) {
    LatencySnapshot s;
    s.t_us = t;
    s.s.samples = 300;
    s.s.client_p50_ms = p50;
    s.s.client_p99_ms = p99;
    s.s.displayed = displayed;
    return s;
  };
  const std::vector<LatencySnapshot> v = {snap(0, 10, 30, 1000), snap(30'000'000, 20, 50, 1900), snap(60'000'000, 12, 35, 2800)};
  const auto all = windowStats(v, 0);
  EXPECT_DOUBLE_EQ(all.client_p50_ms, 12);  // 중앙값
  EXPECT_DOUBLE_EQ(all.client_p99_ms, 50);  // 최댓값
  EXPECT_EQ(all.samples, 1800);             // 표시한 프레임 증가분
  const auto last = windowStats(v, 50'000'000);
  EXPECT_DOUBLE_EQ(last.client_p99_ms, 35);
  EXPECT_EQ(last.samples, 300);  // 표본 하나면 그 창의 프레임 수
  EXPECT_EQ(windowStats({}, 0).samples, 0);
}

TEST(HealthLogic, LinksClockAndUntrusted) {
  json dropped = fullAttempt(1, 5'000'000);
  dropped["stages"].push_back(stage("FAILED", 9000, false, false, "RTP 5초 무수신"));
  const CameraDiag d = diagnosticsFromJson({{"channels",
                                             {{"record",
                                               {{"state", "streaming"},
                                                {"attempts", json::array({dropped, failedAttempt(2), fastAttempt(3)})},
                                                {"stats", {{"clock_skew_ms", -192000}}}}}}}});
  const CameraLink l = cameraLink(QStringLiteral("c1"), d, 2500);  // 오늘 = 2500 μs 뒤
  EXPECT_EQ(l.drops_today, 2);  // 끊김(5초) + 실패(3000) — 빠른 재연결 성공은 빼고
  ASSERT_EQ(l.fast_ms.size(), 1u);
  EXPECT_EQ(l.fast_ms[0], 491);
  ASSERT_TRUE(l.skew_ms.has_value());
  EXPECT_TRUE(skewAlert(*l.skew_ms));
  EXPECT_FALSE(skewAlert(1999));
  CameraLink off;
  off.state = QStringLiteral("backoff");
  const LinkSummary s = summarizeLinks({l, off});
  EXPECT_EQ(s.connected, 1);
  EXPECT_EQ(s.total, 2);
  EXPECT_EQ(s.drops_today, 2);
  EXPECT_DOUBLE_EQ(s.fast_avg_ms, 491);

  const HealthInfo h = healthFromJson({{"clock", {{"synced", false}, {"offset_ms", -1500}, {"source", "10.0.0.10"}, {"checked_us", 7}}}});
  EXPECT_TRUE(h.has_clock);
  EXPECT_FALSE(h.clock_synced);
  EXPECT_EQ(h.clock_offset_ms, -1500);
  EXPECT_EQ(h.clock_source, QStringLiteral("10.0.0.10"));
  EXPECT_FALSE(healthFromJson(json::object()).has_clock);

  constexpr qint64 kH = 3'600'000'000LL;
  const qint64 from = 1'000 * kH, now = from + 24 * kH;
  IntegrityOptions opt;
  opt.from_us = from;
  opt.now_us = now;
  const auto rows = integrityFromTimeline(
      {{"cameras", json::array({{{"id", "a"},
                                 {"spans", json::array({json::array({from, now, 1})})},
                                 {"untrusted", json::array({json::array({from + 4 * kH + 10, from + 4 * kH + 20})})}}})}},
      opt);
  ASSERT_EQ(rows.size(), 1u);
  EXPECT_EQ(rows[0].cells[4], Cell::Untrusted);
  EXPECT_EQ(rows[0].cells[3], Cell::Ok);
  EXPECT_FALSE(rows[0].problem());  // 시각 신뢰 낮음은 공백이 아니다
}

// 암호 ERROR 녹화 중지 · 이중화 요약 · 예상 전환 공백 · 비트레이트 상한
TEST(HealthLogic, CryptoStopClusterAndLimits) {
  constexpr qint64 kH = 3'600'000'000LL, kMin = 60'000'000LL, kSec = 1'000'000LL;
  const qint64 from = 1'000 * kH;
  const qint64 now = from + 23 * kH + 30 * kMin;
  const json body = {
      {"cameras",
       json::array({{{"id", "a"}, {"spans", json::array({json::array({from, now, 1})})}},
                    {{"id", "b"},
                     {"spans", json::array({json::array({from, from + 5 * kH, 1}),
                                            json::array({from + 5 * kH + 10 * kMin, now - 20 * kMin, 1})})}},
                    {{"id", "c"}, {"spans", json::array()}}})}};
  IntegrityOptions opt;
  opt.from_us = from;
  opt.now_us = now;
  auto rows = integrityFromTimeline(body, opt);
  EXPECT_EQ(recordingRows(rows), 2);  // c 는 기록 없음
  applyCryptoStop(rows, opt, now - 134 * kSec);
  ASSERT_EQ(rows.size(), 3u);
  // 녹화하던 a · b 가 진행 중 공백 — b(28분+)가 먼저, a 는 ERROR 부터 2분 14초
  EXPECT_EQ(rows[0].camera, QStringLiteral("b"));
  EXPECT_EQ(rows[0].gap_us, 28 * kMin);  // 이미 진행 중이면 더하지 않는다
  EXPECT_EQ(rows[1].camera, QStringLiteral("a"));
  EXPECT_TRUE(rows[1].ongoing);
  EXPECT_EQ(rows[1].cells[23], Cell::Gap);
  EXPECT_EQ(rows[1].gap_us, 134 * kSec);
  EXPECT_EQ(rows[2].camera, QStringLiteral("c"));
  EXPECT_FALSE(rows[2].problem());
  EXPECT_EQ(rows[2].cells[23], Cell::NoRecording);

  // 지금 서버의 /cluster/status 모양(node · name · role · replication · witness · peers)
  EXPECT_EQ(shortNodeName(QStringLiteral("NODE-A")), QStringLiteral("A"));
  EXPECT_EQ(shortNodeName(QStringLiteral("edge1")), QStringLiteral("edge1"));
  const qint64 t = 5'000 * kSec;
  json st = {{"node", "NODE-A"}, {"name", "NODE-A"}, {"role", "active"}, {"witness", "10.0.0.5"},
             {"replication", {{"lag_seq", 0}, {"last_ok_us", t}}},
             {"peers", json::array({{{"node", "NODE-B"}, {"role", "standby"}, {"last_ok_us", t - kSec}}})}};
  ClusterBrief b = clusterBrief(st, t);
  ASSERT_TRUE(b.valid);
  EXPECT_EQ(b.value, QStringLiteral("A Active · B Standby"));
  EXPECT_TRUE(b.standby_ready);
  EXPECT_EQ(b.standby_name, QStringLiteral("B"));
  EXPECT_FALSE(b.warn);
  // PRD 추가 필드 — 복제 지연 ms · 증인 도달
  st["replication"]["lag_ms"] = 200;
  st["witness_reach"] = {{"NODE-A", true}, {"NODE-B", true}};
  EXPECT_EQ(clusterBrief(st, t).detail, QStringLiteral("복제 지연 0.2초 · 증인 정상"));
  // 상대가 3초 넘게 응답 없음 → 승격할 수 없음 · 경고
  st["peers"][0]["last_ok_us"] = t - 5 * kSec;
  b = clusterBrief(st, t);
  EXPECT_FALSE(b.standby_ready);
  EXPECT_TRUE(b.warn);
  EXPECT_TRUE(b.detail.endsWith(QStringLiteral("상대 응답 늦음")));
  // can_promote=false 도 승격 불가
  st["peers"][0]["last_ok_us"] = t;
  st["peers"][0]["can_promote"] = false;
  EXPECT_FALSE(clusterBrief(st, t).standby_ready);
  // 단일 노드
  const ClusterBrief one = clusterBrief({{"node", "NODE-A"}, {"role", "active"}, {"peers", json::array()}}, t);
  EXPECT_EQ(one.value, QStringLiteral("A Active"));
  EXPECT_EQ(one.detail, QStringLiteral("대기 노드 없음 · 증인 없음"));
  EXPECT_FALSE(clusterBrief(json::object(), t).valid);

  // 예상 전환 공백 = 승격 0.3~1초 + 빠른 재연결(평균 ~ 최대)
  LinkSummary s;
  EXPECT_TRUE(expectedSwitchGap(s).isEmpty());
  s.fast_avg_ms = 491;
  s.fast_max_ms = 491;
  EXPECT_EQ(expectedSwitchGap(s), QStringLiteral("예상 공백 약 0.8~1.5초"));

  EXPECT_EQ(bitrateLimitText(4096, {}), QStringLiteral("상한 4.096"));
  EXPECT_EQ(bitrateLimitText(2000, QStringLiteral("VBR")), QStringLiteral("상한 2 · VBR"));
  EXPECT_EQ(bitrateLimitText(850, {}), QStringLiteral("상한 0.85"));
  EXPECT_TRUE(bitrateLimitText(0, QStringLiteral("CBR")).isEmpty());
}

// U-046 ui S18(가): 서버 /cluster/status 의 실제 복제 필드. replication{lag_seq, error} 는 「이 노드가 Active 를 따라 복제하는」
// 상태라 Standby · syncing 에서만 뜻이 있다(t183 a392 리뷰 M1 — Active 에서는 늘 0 이거나 승격 전 낡은 값). Active 에서는
// oplog_seq − peers[].acked_seq(가장 많이 밀린 상대)로 본다. lag_ms 가 오면 그것을 먼저 쓴다.
TEST(HealthLogic, ClusterBriefReadsServerReplicationFields) {
  constexpr qint64 kS = 1'000'000;
  const qint64 t = 5'000 * kS;
  // Active — 낡은 replication(승격 전 값)은 쓰지 않고, 상대가 확인한 seq 로 지연을 센다
  json st = {{"node", "NODE-A"}, {"role", "active"}, {"oplog_seq", 1000},
             {"replication", {{"lag_seq", 0}, {"last_ok_us", t}, {"error", "old_error"}}},
             {"peers", json::array({{{"node", "NODE-B"}, {"role", "standby"}, {"last_ok_us", t}, {"acked_seq", 958}}})}};
  ClusterBrief b = clusterBrief(st, t);
  EXPECT_TRUE(b.detail.startsWith(QStringLiteral("Standby 복제 지연 42건"))) << b.detail.toStdString();
  EXPECT_FALSE(b.detail.contains(QStringLiteral("복제 오류"))) << b.detail.toStdString();
  EXPECT_FALSE(b.warn);
  st["oplog_seq"] = 6000;  // 크게 밀림(5000건) — 경고
  st["peers"][0]["acked_seq"] = 1000;
  EXPECT_TRUE(clusterBrief(st, t).warn);
  st["oplog_seq"] = 1000;
  EXPECT_TRUE(clusterBrief(st, t).detail.startsWith(QStringLiteral("Standby 복제 지연 0건")));
  // 필드가 없으면 지연 줄 대신 「지연 정보 없음」(낡은 replication 을 쓰지 않는다)
  json no_seq = st;
  no_seq["peers"][0].erase("acked_seq");
  b = clusterBrief(no_seq, t);
  EXPECT_TRUE(b.detail.startsWith(QStringLiteral("지연 정보 없음"))) << b.detail.toStdString();
  EXPECT_FALSE(b.detail.contains(QStringLiteral("복제 오류")));
  // 피어가 아직 롱 폴링을 하지 않았다(acked_seq −1) — 큰 지연 수가 아니라 「지연 정보 없음」(t183 a392 리뷰 MINOR 1)
  json fresh = st;
  fresh["peers"][0]["acked_seq"] = -1;
  b = clusterBrief(fresh, t);
  EXPECT_TRUE(b.detail.startsWith(QStringLiteral("지연 정보 없음"))) << b.detail.toStdString();
  EXPECT_FALSE(b.warn);
  // Standby(이 노드가 따라 복제하는 쪽) — replication 그대로
  json sb = {{"node", "NODE-B"}, {"role", "standby"},
             {"replication", {{"lag_seq", 42}, {"last_ok_us", t}, {"error", nullptr}}},
             {"peers", json::array({{{"node", "NODE-A"}, {"role", "active"}, {"last_ok_us", t}}})}};
  EXPECT_TRUE(clusterBrief(sb, t).detail.startsWith(QStringLiteral("복제 지연 42건"))) << clusterBrief(sb, t).detail.toStdString();
  sb["replication"]["lag_seq"] = 5000;
  EXPECT_TRUE(clusterBrief(sb, t).warn);
  sb["replication"]["lag_seq"] = 0;
  sb["replication"]["error"] = "snapshot_failed";
  b = clusterBrief(sb, t);
  EXPECT_TRUE(b.detail.contains(QStringLiteral("복제 오류 snapshot_failed"))) << b.detail.toStdString();
  EXPECT_TRUE(b.warn);
  // lag_ms 가 오면 그쪽(초)
  st["replication"] = {{"lag_ms", 200}};
  EXPECT_TRUE(clusterBrief(st, t).detail.startsWith(QStringLiteral("복제 지연 0.2초")));
}
