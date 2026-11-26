// StorageManager 시험 — 가짜 시각으로 보존 기간 · 볼륨 사용률 정리와 crypto-shredding 을 본다.
#include <gtest/gtest.h>

#include "nvrcore/time.h"
#include "record/event_snapshot.h"
#include "record/recorder.h"
#include "record/storage_manager.h"
#include "record_env.h"

using namespace rectest;
using nvr::server::record::estimatePurge;
using nvr::server::record::Recorder;
using nvr::server::record::RecorderOptions;
using nvr::server::record::StorageManager;

namespace {

constexpr int64_t kSec = 1'000'000;
constexpr int64_t kDay = 86'400 * kSec;

// t 부터 3초를 녹화하고 채널 끊김으로 파일을 닫는다.
void recordFile(Recorder& rec, const std::string& cam, int64_t t) {
  rec.onStreamInfo(cam, 0, h264Params());
  for (int i = 0; i < 90; ++i) rec.onFrame(cam, 0, h264Frame(t + i * kSec / 30, i % 30 == 0));
  rec.onChannelDown(cam, 0);
}

}  // namespace

TEST(StorageManager, RetentionDeletesFilesSegmentsSpansAndShredsDayKey) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.retention_days = 30; });
  const int64_t now = nvr::dayStartUs("20261023") + 12 * 3600 * kSec;  // 가짜 시각
  const int64_t old_day = nvr::dayStartUs("20260910") + 3600 * kSec;   // 43일 전
  const int64_t new_day = nvr::dayStartUs("20261022") + 3600 * kSec;   // 어제
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
    rec.start();
    recordFile(rec, cam, old_day);
    recordFile(rec, cam, old_day + 600 * kSec);
    recordFile(rec, cam, new_day);
    rec.stop();
  }
  auto files = env.index->files();
  ASSERT_EQ(files.size(), 3u);
  ASSERT_TRUE(env.keys->byId(files[0].key_id));
  // 디스크 사정에 따라 사용률 정리가 끼어들지 않게 한다.
  env.sql("UPDATE volumes SET max_use_pct=100, reserve_gb=0");
  // 오래된 날의 파일 하나를 잠그면 그 파일과 그날의 DEK 는 남는다.
  env.sql("UPDATE rec_files SET locked=1 WHERE id=" + std::to_string(files[1].id));

  StorageManager sm(*env.index, *env.keys, *env.nvrdb);
  sm.enforce(now);
  EXPECT_FALSE(env.index->fileById(files[0].id));
  EXPECT_FALSE(fs::exists(fromUtf8(files[0].path)));
  EXPECT_TRUE(env.index->fileById(files[1].id));
  EXPECT_TRUE(env.keys->byId(files[0].key_id));

  env.sql("UPDATE rec_files SET locked=0");
  sm.enforce(now);
  for (int i : {0, 1}) {
    EXPECT_FALSE(env.index->fileById(files[i].id)) << i;
    EXPECT_FALSE(fs::exists(fromUtf8(files[i].path))) << i;
  }
  EXPECT_TRUE(env.index->segments(cam, 0, old_day - kDay, old_day + kDay).empty());
  EXPECT_TRUE(env.index->spans(cam, 0, old_day - kDay, old_day + kDay).empty());
  EXPECT_FALSE(env.keys->byId(files[1].key_id));  // crypto-shredding(그날 마지막 파일)
  EXPECT_FALSE(env.keys->byId(files[0].key_id));

  // 보존 기간 안의 어제 녹화는 그대로이고 읽힌다.
  auto kept = env.index->fileById(files[2].id);
  ASSERT_TRUE(kept);
  EXPECT_EQ(env.index->segments(cam, 0, new_day - kDay, new_day + kDay).size(), 1u);
  EXPECT_EQ(env.index->spans(cam, 0, new_day - kDay, new_day + kDay).size(), 1u);
  EXPECT_TRUE(env.keys->byId(files[2].key_id));
  verifyFile(env, *kept);
}

TEST(StorageManager, VolumeUsageDeletesOldestUnlockedFiles) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const int64_t t = pastStartUs(3600 * kSec, 123 * kSec);  // 세 파일이 같은 날이어야 아래 DEK 검사가 뜻을 갖는다
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
    rec.start();
    recordFile(rec, cam, t);
    recordFile(rec, cam, t + 60 * kSec);
    recordFile(rec, cam, t + 120 * kSec);
    rec.stop();
  }
  auto files = env.index->files();
  ASSERT_EQ(files.size(), 3u);
  // 사용률 0% 상한 → 늘 넘친다. 잠긴 파일만 남아야 한다.
  env.sql("UPDATE volumes SET max_use_pct=0, reserve_gb=0");
  env.sql("UPDATE rec_files SET locked=1 WHERE id=" + std::to_string(files[1].id));
  StorageManager(*env.index, *env.keys, *env.nvrdb).enforce(nvr::nowUs());
  auto left = env.index->files();
  ASSERT_EQ(left.size(), 1u);
  EXPECT_EQ(left[0].id, files[1].id);
  EXPECT_TRUE(fs::exists(fromUtf8(left[0].path)));
  EXPECT_FALSE(fs::exists(fromUtf8(files[0].path)));
  EXPECT_TRUE(env.keys->byId(files[1].key_id));  // 같은 날 파일이 남아 DEK 도 남는다
}

// 한도를 바꾸면 지워질 양은 enforce 와 같은 기준(오래된 것부터 · 열린 것과 잠긴 것은 빼고 · 한도를 벗어날 때까지)으로 센다.
TEST(StorageManager, EstimatePurgeCountsOldestDeletableFilesUntilUnderLimit) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const int64_t t = pastStartUs(3600 * kSec, 123 * kSec);
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
    rec.start();
    for (int i = 0; i < 4; ++i) recordFile(rec, cam, t + i * 30 * kSec);
    rec.stop();
  }
  auto files = env.index->files();
  ASSERT_EQ(files.size(), 4u);
  constexpr int64_t kGb = int64_t{1} << 30;
  env.sql("UPDATE rec_files SET size=" + std::to_string(2 * kGb));
  env.sql("UPDATE rec_files SET locked=1 WHERE id=" + std::to_string(files[0].id));
  auto v = env.index->volumes()[0];
  v.max_use_pct = 99;
  auto purge = [&](int reserve, int64_t avail_gb) {
    v.reserve_gb = reserve;
    return estimatePurge(*env.index, v, 1000 * static_cast<uint64_t>(kGb), static_cast<uint64_t>(avail_gb * kGb));
  };
  EXPECT_EQ(purge(100, 100).files, 0);
  EXPECT_EQ(purge(100, 99).files, 1);
  EXPECT_EQ(purge(100, 97).files, 2);
  EXPECT_EQ(purge(100, 97).bytes, 4 * kGb);
  EXPECT_EQ(purge(500, 97).files, 3);  // 모자라도 잠긴 파일은 세지 않는다
  v.max_use_pct = 90;  // 사용률: 여유 100 GB 아래면 넘친다
  EXPECT_EQ(purge(0, 99).files, 1);
}

// 이벤트 스냅샷(R6 · R2.6): 카메라 retention_days 를 넘긴 이벤트의 .snap 을 지우고 clip DEK 를 파기하고 snapshot_path 를 비운다.
// 보존 기간 안 · 보존 무제한(0) 카메라의 스냅샷은 그대로 읽힌다. 녹화 파일이 없는 날(이벤트만)도 정리한다.
TEST(StorageManager, EventSnapshotsFollowCameraRetentionAndShredClipKeys) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.retention_days = 30; });
  const auto keep = env.addCamera("rtsp://y/main", "rtsp://y/sub", [](auto& c) { c.recording.retention_days = 0; });
  env.sql("UPDATE volumes SET max_use_pct=100, reserve_gb=0");
  const int64_t now = nvr::dayStartUs("20261023") + 12 * 3600 * kSec;
  const int64_t old_t = nvr::dayStartUs("20260910") + 3600 * kSec, new_t = nvr::dayStartUs("20261022") + 3600 * kSec;
  const std::vector<uint8_t> jpeg = {0xFF, 0xD8, 'x', 0xFF, 0xD9};
  auto snap = [&](const std::string& c, int64_t t) {
    nvr::dto::Event ev;
    ev.id = nvr::Uuid::generate().str();
    ev.camera_id = c;
    ev.type = "motion";
    ev.start_us = t;
    env.index->events().insert(ev);
    const auto path = nvr::server::record::writeEventSnapshot(*env.keys, env.vol, ev, jpeg, "image/jpeg", 1, false);
    const auto u = path->u8string();
    ev.snapshot_path.assign(u.begin(), u.end());
    env.index->events().setSnapshotPath(ev.id, ev.snapshot_path);
    return ev;
  };
  const auto old_ev = snap(cam, old_t), new_ev = snap(cam, new_t), old_keep = snap(keep, old_t);
  // 지운 뒤에도 그 DEK 로 열리는지 보려고 옛 파일을 하나 복사해 둔다
  const fs::path copy = env.tmp.path() / "copy.snap";
  fs::copy_file(fromUtf8(old_ev.snapshot_path), copy);

  StorageManager sm(*env.index, *env.keys, *env.nvrdb);
  sm.enforce(now);
  EXPECT_FALSE(fs::exists(fromUtf8(old_ev.snapshot_path)));
  EXPECT_TRUE(env.index->events().byId(old_ev.id)->snapshot_path.empty());
  auto moved = old_ev;
  const auto cu = copy.u8string();
  moved.snapshot_path.assign(cu.begin(), cu.end());
  EXPECT_FALSE(nvr::server::record::readEventSnapshot(*env.keys, moved));  // clip DEK 파기 — 사본도 못 연다
  ASSERT_TRUE(nvr::server::record::readEventSnapshot(*env.keys, *env.index->events().byId(new_ev.id)));
  ASSERT_TRUE(nvr::server::record::readEventSnapshot(*env.keys, *env.index->events().byId(old_keep.id)));
}

// 증거 보존 잠금(locked=1) 녹화 파일 구간의 이벤트 스냅샷은 보존 기간이 지나도 지우거나 파기하지 않는다(PRD 664 · 681 · 1909,
// 리뷰2 1016 M1). 잠금이 풀리면 다음 정리에서 지운다.
TEST(StorageManager, LockedRecordingSpanKeepsEventSnapshots) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.retention_days = 30; });
  env.sql("UPDATE volumes SET max_use_pct=100, reserve_gb=0");
  const int64_t now = nvr::dayStartUs("20261023") + 12 * 3600 * kSec;
  const int64_t old_t = nvr::dayStartUs("20260910") + 3600 * kSec;
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
    rec.start();
    recordFile(rec, cam, old_t);  // old_t ~ old_t + 3초
    rec.stop();
  }
  const auto file = env.index->files().at(0);
  env.sql("UPDATE rec_files SET locked=1 WHERE id=" + std::to_string(file.id));
  nvr::dto::Event ev;
  ev.id = nvr::Uuid::generate().str();
  ev.camera_id = cam;
  ev.type = "motion";
  ev.start_us = old_t + kSec;  // 잠긴 파일 구간 안
  env.index->events().insert(ev);
  const auto path = nvr::server::record::writeEventSnapshot(*env.keys, env.vol, ev, {0xFF, 0xD8, 'l', 0xFF, 0xD9},
                                                            "image/jpeg", 1, false);
  const auto u = path->u8string();
  env.index->events().setSnapshotPath(ev.id, std::string(u.begin(), u.end()));

  StorageManager sm(*env.index, *env.keys, *env.nvrdb);
  sm.enforce(now);
  EXPECT_TRUE(fs::exists(*path));
  ASSERT_TRUE(nvr::server::record::readEventSnapshot(*env.keys, *env.index->events().byId(ev.id)));  // 남고 읽힌다

  env.sql("UPDATE rec_files SET locked=0");
  sm.enforce(now);
  EXPECT_FALSE(fs::exists(*path));
  EXPECT_TRUE(env.index->events().byId(ev.id)->snapshot_path.empty());
}
