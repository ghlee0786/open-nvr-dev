// 저장소 · 이중화 계산 시험 — 볼륨 JSON · 사용률 · 마지막 녹화 볼륨 판정 · 크기 표기 · 보존 예측(부족 비율) · 노드 목록 · 복제 지연 · 전환 이력.
#include <gtest/gtest.h>

#include "screens/storage_cluster/storage_cluster_logic.h"

using namespace nvr::client::screens::storage_cluster;
using nlohmann::json;

TEST(StorageClusterLogic, ParsesVolumesWithIntegerIdsAndDefaults) {
  const json arr = json::array({{{"id", 1}, {"path", "D:\\rec"}, {"role", "record"}, {"capacity_bytes", 4e12}, {"used_bytes", 1e12}},
                                {{"id", "v2"}, {"path", "E:\\ev"}, {"role", "event"}, {"state", "offline"}, {"state_us", 5}}});
  const QList<Volume> v = volumesFromJson(arr);
  ASSERT_EQ(v.size(), 2);
  EXPECT_EQ(v[0].id, QStringLiteral("1"));
  EXPECT_EQ(v[0].state, QStringLiteral("active"));  // 상태가 없으면 active
  EXPECT_EQ(v[0].max_use_pct, 95);
  EXPECT_EQ(v[0].reserve_gb, 20);
  EXPECT_DOUBLE_EQ(usedPct(v[0]), 25.0);
  EXPECT_EQ(v[1].state_us, 5);
  EXPECT_DOUBLE_EQ(usedPct(v[1]), 0.0);  // 용량 모름
  EXPECT_EQ(volumeRoleName(QStringLiteral("spare")), QStringLiteral("핫 스페어"));
  EXPECT_EQ(volumeStateText(QStringLiteral("offline")), QStringLiteral("✕ 연결 안 됨"));
}

TEST(StorageClusterLogic, LastWritableRecordVolume) {
  QList<Volume> v = volumesFromJson(json::array({{{"id", 1}, {"role", "record"}}, {{"id", 2}, {"role", "record"}, {"state", "drained"}},
                                                 {{"id", 3}, {"role", "spare"}}}));
  EXPECT_TRUE(isLastRecordVolume(v, QStringLiteral("1")));   // 쓰기를 받는 녹화 볼륨이 이것뿐
  EXPECT_FALSE(isLastRecordVolume(v, QStringLiteral("2")));  // 이미 멈춘 볼륨은 빼도 녹화가 멈추지 않는다
  EXPECT_FALSE(isLastRecordVolume(v, QStringLiteral("3")));
  v[1].state = QStringLiteral("active");
  EXPECT_FALSE(isLastRecordVolume(v, QStringLiteral("1")));
}

TEST(StorageClusterLogic, FormatsBytesAndBitrate) {
  EXPECT_EQ(formatBytes(1.42e12), QStringLiteral("1.42 TB"));
  EXPECT_EQ(formatBytes(9.8e9), QStringLiteral("9.8 GB"));
  EXPECT_EQ(formatBytes(1.8e8), QStringLiteral("180 MB"));
  EXPECT_DOUBLE_EQ(bytesPerDay(8000), 8000 * 125.0 * 86400);  // 8 Mbps = 86.4 GB/일
}

TEST(StorageClusterLogic, RetentionEstimateScalesWhenShort) {
  const QList<Volume> vols =
      volumesFromJson(json::array({{{"id", 1}, {"role", "record"}, {"capacity_bytes", 2e12}, {"max_use_pct", 90}},
                                   {{"id", 2}, {"role", "event"}, {"capacity_bytes", 9e12}},  // 이벤트 · 대기 볼륨은 녹화 용량이 아니다
                                   {{"id", 3}, {"role", "record"}, {"state", "drained"}, {"capacity_bytes", 9e12}}}));
  const double usable = usableRecordBytes(vols);
  EXPECT_DOUBLE_EQ(usable, 1.8e12);
  // 8 Mbps × 30일 = 2.592 TB > 1.8 TB → 비율 0.694
  const RetentionEstimate e = estimateRetention({{QStringLiteral("a"), 8000, 30}, {QStringLiteral("b"), 0, 30}}, usable);
  EXPECT_TRUE(e.shortfall);
  ASSERT_EQ(e.est_days.size(), 2);
  EXPECT_NEAR(e.est_days[0], 30 * 1.8e12 / 2.592e12, 1e-6);
  EXPECT_EQ(e.est_days[1], -1);  // 비트레이트 모름
  const RetentionEstimate ok = estimateRetention({{QStringLiteral("a"), 8000, 7}}, usable);
  EXPECT_FALSE(ok.shortfall);
  EXPECT_DOUBLE_EQ(ok.est_days[0], 7);
  // 용량을 모르면 줄이지 않는다
  EXPECT_FALSE(estimateRetention({{QStringLiteral("a"), 8000, 30}}, 0).shortfall);
}

TEST(StorageClusterLogic, NodesFromStatusAndLag) {
  const json status = {{"node", "A"},
                       {"name", "NODE-A"},
                       {"role", "active"},
                       {"epoch", 7},
                       {"oplog_seq", 120},
                       {"peers", json::array({{{"node", "B"}, {"role", "standby"}, {"oplog_seq", 117}, {"last_ok_us", 9}}})}};
  const QList<NodeView> n = nodesFromStatus(status);
  ASSERT_EQ(n.size(), 2);
  EXPECT_TRUE(n[0].self);
  EXPECT_EQ(n[0].name, QStringLiteral("NODE-A"));
  EXPECT_EQ(n[1].id, QStringLiteral("B"));
  EXPECT_EQ(n[1].last_ok_us, 9);
  EXPECT_EQ(nodeRoleText(QStringLiteral("active")), QStringLiteral("● ACTIVE"));
  EXPECT_EQ(nodeRoleText(QStringLiteral("standby")), QStringLiteral("○ STANDBY"));
  EXPECT_EQ(replicationLagSeq(status), 3);
  EXPECT_EQ(replicationLagSeconds(status, 1'000'000), -1);  // Active 는 시간 지연을 모른다

  const json standby = {{"role", "standby"}, {"replication", {{"lag_seq", 2}, {"last_ok_us", 1'000'000}}}};
  EXPECT_EQ(replicationLagSeq(standby), 2);
  EXPECT_DOUBLE_EQ(replicationLagSeconds(standby, 16'000'000), 15.0);
  EXPECT_GT(replicationLagSeconds(standby, 16'000'000), kLagWarnSeconds);
  const json explicit_lag = {{"role", "standby"}, {"replication", {{"lag_ms", 2500}}}};
  EXPECT_DOUBLE_EQ(replicationLagSeconds(explicit_lag, 0), 2.5);
}

TEST(StorageClusterLogic, HistoryNewestFirstWithTexts) {
  const json arr = json::array({{{"at_us", 1}, {"kind", "failover"}, {"from", "A"}, {"to", "B"}, {"epoch", 6}, {"gap_cameras", 42}, {"gap_avg_ms", 8900}},
                                {{"at_us", 2}, {"kind", "switchover"}, {"mode", "overlap"}, {"from", "B"}, {"to", "A"}, {"epoch", 7}}});
  const QList<HistoryRow> h = historyFromJson(arr);
  ASSERT_EQ(h.size(), 2);
  EXPECT_EQ(h[0].epoch, 7);
  EXPECT_EQ(historyKindText(h[0]), QStringLiteral("수동 · 겹쳐 넘기기 B→A"));
  EXPECT_EQ(historyGapText(h[0]), QStringLiteral("✓ 0초"));
  EXPECT_EQ(historyKindText(h[1]), QStringLiteral("자동 장애 조치 A→B"));
  EXPECT_EQ(historyGapText(h[1]), QStringLiteral("▲ 42대 · 평균 8.9초"));
  EXPECT_TRUE(historyFromJson(json()).isEmpty());
}
