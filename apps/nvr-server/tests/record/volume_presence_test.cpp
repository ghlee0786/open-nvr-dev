// 볼륨 표식(.nvr-volume)과 offline 판정(PRD R2.6 볼륨, 결정 R 추천안 U-004): 붙지 않은 볼륨에 빈 폴더를 만들어 쓰지 않고,
// 그 볼륨의 행과 증거 잠금 · DEK 를 지우지 않으며, 다시 붙으면 이어 쓴다.
#include <gtest/gtest.h>

#include "nvrcore/time.h"
#include "record/recorder.h"
#include "record/storage_manager.h"
#include "record/volume_marker.h"
#include "record_env.h"

using namespace rectest;
using nvr::server::record::kVolumeMarker;
using nvr::server::record::Recorder;
using nvr::server::record::RecorderOptions;
using nvr::server::record::StorageManager;

namespace {

constexpr int64_t kSec = 1'000'000;

// t 부터 3초를 녹화하고 채널 끊김으로 파일을 닫는다.
void recordFile(Recorder& rec, const std::string& cam, int64_t t) {
  rec.onStreamInfo(cam, 0, h264Params());
  for (int i = 0; i < 90; ++i) rec.onFrame(cam, 0, h264Frame(t + i * kSec / 30, i % 30 == 0));
  rec.onChannelDown(cam, 0);
}

std::string volumeState(Env& env) { return env.index->volumes().at(0).state; }

struct Recorded {
  std::vector<store::FileRow> files;
  int64_t t = 0;
};

// 녹화기로 파일 둘을 만들고 하나를 잠근다.
Recorded recordTwo(Env& env, const std::string& cam) {
  Recorded r;
  r.t = pastStartUs(3600 * kSec, 63 * kSec);
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
  rec.start();
  recordFile(rec, cam, r.t);
  recordFile(rec, cam, r.t + 60 * kSec);
  rec.stop();
  r.files = env.index->files();
  EXPECT_EQ(r.files.size(), 2u);
  env.sql("UPDATE rec_files SET locked=1 WHERE id=" + std::to_string(r.files[0].id));
  return r;
}

}  // namespace

TEST(VolumePresence, NewVolumeGetsMarkerAndRecords) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  recordTwo(env, cam);
  EXPECT_TRUE(fs::is_regular_file(env.vol / kVolumeMarker));
  EXPECT_EQ(volumeState(env), "active");
}

// 마운트가 빠져 볼륨 폴더가 없다: 폴더를 만들지 않고 offline 으로 두며, 행 · 잠금 · DEK 를 지우지 않고,
// 그 볼륨에 쓰지 않는다. 다시 붙으면 active 로 돌아와 이어 쓴다.
TEST(VolumePresence, MissingVolumeStaysOfflineAndKeepsRowsLocksAndKeys) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.retention_days = 1; });
  const auto r = recordTwo(env, cam);
  const fs::path away = env.tmp.path() / "vol0-detached";
  fs::rename(env.vol, away);

  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
    rec.start();
    EXPECT_FALSE(fs::exists(env.vol));  // 마운트 지점에 빈 폴더를 만들지 않는다
    EXPECT_EQ(volumeState(env), "offline");
    std::string detail;
    EXPECT_FALSE(rec.selfTest(&detail));
    EXPECT_NE(detail.find("offline"), std::string::npos) << detail;
    recordFile(rec, cam, r.t + 120 * kSec);  // 쓸 볼륨이 없다 — 새 행 · 파일 없음
    rec.stop();
  }
  EXPECT_FALSE(fs::exists(env.vol));
  ASSERT_EQ(env.index->files().size(), 2u);

  // 보존 기간이 지나고 사용률 상한이 0 이어도 offline 볼륨의 파일 · DEK 는 그대로다.
  env.sql("UPDATE volumes SET max_use_pct=0, reserve_gb=0");
  StorageManager(*env.index, *env.keys, *env.nvrdb).enforce(nvr::nowUs() + 10 * 86'400 * kSec);
  const auto left = env.index->files();
  ASSERT_EQ(left.size(), 2u);
  EXPECT_EQ(left[0].locked, 1);
  EXPECT_TRUE(env.index->keyFor(cam, nvr::dayOf(r.t)));

  // 다시 붙는다.
  fs::rename(away, env.vol);
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
  rec.start();
  EXPECT_EQ(volumeState(env), "active");
  recordFile(rec, cam, r.t + 180 * kSec);
  rec.stop();
  const auto files = env.index->files();
  ASSERT_EQ(files.size(), 3u);
  EXPECT_EQ(files[0].locked, 1);
  for (const auto& f : files) verifyFile(env, f);
}

// 마운트 지점이 빈 폴더로 남았다(다른 디스크 위): 행이 있는 볼륨에 표식이 없으면 offline 이다.
TEST(VolumePresence, EmptyMountPointWithoutMarkerIsOffline) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  recordTwo(env, cam);
  fs::rename(env.vol, env.tmp.path() / "vol0-detached");
  fs::create_directories(env.vol);

  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
  rec.start();
  EXPECT_EQ(volumeState(env), "offline");
  EXPECT_FALSE(fs::exists(env.vol / kVolumeMarker));
  rec.stop();
  EXPECT_TRUE(fs::is_empty(env.vol));
  EXPECT_EQ(env.index->files().size(), 2u);
}

// 표식이 생기기 전 판의 볼륨(녹화가 있고 표식이 없다)은 처음 시작 때 표식을 만들고 그대로 쓴다.
TEST(VolumePresence, VolumeOfEarlierReleaseGetsMarkerOnFirstStart) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const auto r = recordTwo(env, cam);
  ASSERT_TRUE(fs::remove(env.vol / kVolumeMarker));

  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
  rec.start();
  EXPECT_TRUE(fs::is_regular_file(env.vol / kVolumeMarker));
  EXPECT_EQ(volumeState(env), "active");
  recordFile(rec, cam, r.t + 120 * kSec);
  rec.stop();
  EXPECT_EQ(env.index->files().size(), 3u);
}

// 실행 중에 마운트가 빠져 빈 마운트 지점만 남았다(DB 의 볼륨은 아직 active): 보존이 그 볼륨의 행을 지우거나
// DEK 를 파기하지 않는다(빈 폴더의 용량을 그 볼륨의 것으로 재지 않는다).
TEST(VolumePresence, StorageManagerSkipsVolumeWhoseMarkerIsGone) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.retention_days = 1; });
  const auto r = recordTwo(env, cam);
  env.sql("UPDATE rec_files SET locked=0");
  fs::rename(env.vol, env.tmp.path() / "vol0-detached");
  fs::create_directories(env.vol);
  ASSERT_EQ(volumeState(env), "active");

  env.sql("UPDATE volumes SET max_use_pct=0, reserve_gb=0");
  StorageManager(*env.index, *env.keys, *env.nvrdb).enforce(nvr::nowUs() + 10 * 86'400 * kSec);
  EXPECT_EQ(env.index->files().size(), 2u);
  EXPECT_TRUE(env.index->keyFor(cam, nvr::dayOf(r.t)));
}
