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
  // 넉넉하면 설정보다 길게(와이어프레임 "✓ 34일")
  EXPECT_NEAR(ok.est_days[0], 7 * 1.8e12 / 6.048e11, 1e-6);
  // 용량을 모르면 설정 그대로
  const RetentionEstimate unknown = estimateRetention({{QStringLiteral("a"), 8000, 30}}, 0);
  EXPECT_FALSE(unknown.shortfall);
  EXPECT_DOUBLE_EQ(unknown.est_days[0], 30);
}

TEST(StorageClusterLogic, VolumeRowTextsLikeWireframe) {
  QList<Volume> v = volumesFromJson(json::array(
      {{{"id", 1}, {"node", "NODE-A"}, {"role", "record"}, {"capacity_bytes", 36e12}, {"used_bytes", 25.9e12}, {"write_bps", 31e6}},
       {{"id", 2}, {"node", "NODE-A"}, {"role", "record"}, {"capacity_bytes", 12e12}, {"used_bytes", 10.6e12}, {"pruning", true}},
       {{"id", 3}, {"node", "NODE-A"}, {"role", "event"}, {"capacity_bytes", 2e12}, {"used_bytes", 0.62e12}},
       {{"id", 4}, {"node", "NODE-A"}, {"role", "spare"}, {"capacity_bytes", 12e12}, {"used_bytes", 0}},
       {{"id", 5}, {"node", "NODE-B"}, {"role", "record"}, {"state", "offline"}, {"capacity_bytes", 36e12}, {"used_bytes", 25.6e12}}}));
  EXPECT_EQ(volumeRoleLine(v[0]), QStringLiteral("녹화 · 36 TB"));
  EXPECT_EQ(volumeUsageText(v[0]), QStringLiteral("25.9 / 36 TB · 72%"));
  EXPECT_EQ(volumeUsageText(v[2]), QStringLiteral("0.62 / 2 TB · 31%"));
  EXPECT_EQ(volumeUsageText(v[3]), QStringLiteral("대기"));
  EXPECT_EQ(volumeStatus(v[0]).text, QStringLiteral("● 정상 · 쓰기 31 MB/s"));
  EXPECT_EQ(volumeStatus(v[0]).tone, QStringLiteral("ok"));
  EXPECT_EQ(volumeStatus(v[1]).text, QStringLiteral("▲ 오래된 것부터 삭제 중"));
  EXPECT_EQ(volumeStatus(v[3]).text, QStringLiteral("○ 대기 · 고장 시 자동 전환"));
  EXPECT_EQ(volumeStatus(v[4]).text, QStringLiteral("○ 알 수 없음"));
  EXPECT_EQ(volumeStatus(v[4]).tone, QStringLiteral("idle"));
  EXPECT_EQ(volumeNodes(v), (QStringList{QStringLiteral("NODE-A"), QStringLiteral("NODE-B")}));
  EXPECT_TRUE(nodeOffline(v, QStringLiteral("NODE-B")));
  EXPECT_FALSE(nodeOffline(v, QStringLiteral("NODE-A")));
  EXPECT_FALSE(nodeOffline(v, QStringLiteral("없음")));
  // 마지막 녹화 볼륨은 노드마다 센다 — B 의 꺼진 볼륨은 A 의 판정에 끼지 않는다
  EXPECT_FALSE(isLastRecordVolume(v, QStringLiteral("1")));
  v[1].state = QStringLiteral("drained");
  EXPECT_TRUE(isLastRecordVolume(v, QStringLiteral("1")));
  EXPECT_EQ(groupedNumber(18422), QStringLiteral("18,422"));
}

TEST(StorageClusterLogic, SwitchoverGapRowsLikeWireframe) {
  const json pl = {{"failover", 42}, {"dual", 6}, {"session_limited", 3}, {"gop_long", 9}};
  const QList<GapRow> ov = switchoverGapRows(pl, true);
  ASSERT_EQ(ov.size(), 3);
  EXPECT_EQ(ov[1].kind, QStringLiteral("장애 조치 · 겹침 가능"));
  EXPECT_EQ(ov[1].cameras, 39);
  EXPECT_EQ(ov[2].gap, QStringLiteral("▲ 1.5~2.5초"));
  EXPECT_TRUE(ov[2].warn);
  const QList<GapRow> now = switchoverGapRows(pl, false);
  EXPECT_EQ(now[1].cameras, 42);
  EXPECT_EQ(now[2].kind, QStringLiteral("GOP 2초 카메라"));
  EXPECT_EQ(now[2].gap, QStringLiteral("▲ 최대 3초"));
  EXPECT_EQ(switchoverAckText(pl, true), QStringLiteral("3대에 최대 2.5초 공백이 생기는 것을 확인했습니다"));
  EXPECT_EQ(switchoverAckText(pl, false), QStringLiteral("42대에 최대 3초 공백이 생기는 것을 확인했습니다"));
  // 서버가 세지 않았으면 "—"(-1)
  EXPECT_EQ(switchoverGapRows(json(), true)[0].cameras, -1);
  EXPECT_EQ(switchoverAckText(json(), true), QStringLiteral("일부 카메라에 최대 2.5초 공백이 생기는 것을 확인했습니다"));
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
