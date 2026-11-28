// 볼륨 표식(.nvr-volume)과 offline 판정(PRD R2.6 볼륨, 결정 R 추천안 U-004): 붙지 않은 볼륨에 빈 폴더를 만들어 쓰지 않고,
// 그 볼륨의 행과 증거 잠금 · DEK 를 지우지 않으며, 다시 붙으면 이어 쓴다.
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <thread>

#include "nvrcore/time.h"
#include "record/paths.h"
#include "record/recorder.h"
#include "record/storage_manager.h"
#include "record/volume_marker.h"
#include "record_env.h"
#include "nvrstore/event_index.h"

using namespace rectest;
using nvr::server::record::kVolumeMarker;
using nvr::server::record::readVolumeMarker;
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
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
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
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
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
  EXPECT_TRUE(env.keys->byId(r.files[0].key_id));

  // 다시 붙는다.
  fs::rename(away, env.vol);
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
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

  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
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

  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  EXPECT_TRUE(fs::is_regular_file(env.vol / kVolumeMarker));
  EXPECT_EQ(volumeState(env), "active");
  recordFile(rec, cam, r.t + 120 * kSec);
  rec.stop();
  EXPECT_EQ(env.index->files().size(), 3u);
}

// 실행 중에 마운트가 빠져 빈 마운트 지점만 남았다(DB 의 볼륨은 아직 active): 보존이 그 볼륨의 행을 지우거나 용량 때문에
// DEK 를 파기하지 않는다(빈 폴더의 용량을 그 볼륨의 것으로 재지 않는다). 그날의 보존 기간이 지나면 DEK 는 R2.6 (나)대로
// 파기한다 — 행은 남는다(S5 R8a).
TEST(VolumePresence, StorageManagerSkipsVolumeWhoseMarkerIsGone) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.retention_days = 1; });
  const auto r = recordTwo(env, cam);
  env.sql("UPDATE rec_files SET locked=0");
  fs::rename(env.vol, env.tmp.path() / "vol0-detached");
  fs::create_directories(env.vol);
  ASSERT_EQ(volumeState(env), "active");

  env.sql("UPDATE volumes SET max_use_pct=0, reserve_gb=0");
  StorageManager sm(*env.index, *env.keys, *env.nvrdb);
  sm.enforce(nvr::nowUs());  // 보존 기간 안 — 용량 압박만
  EXPECT_EQ(env.index->files().size(), 2u);
  EXPECT_TRUE(env.keys->byId(r.files[0].key_id));
  sm.enforce(nvr::nowUs() + 10 * 86'400 * kSec);
  EXPECT_EQ(env.index->files().size(), 2u);
  EXPECT_FALSE(env.keys->byId(r.files[0].key_id));  // (나) 보존 기간이 지났다
}

namespace {

std::vector<nvr::dto::Event> volumeEvents(Env& env, const std::string& type = "storage.volume_offline") {
  store::EventIndex::Query q;
  q.types = {type};
  return env.index->events().search(q).first;
}

void writeMarker(const fs::path& dir, int64_t id, const std::string& node = "00000000-0000-4000-8000-000000000000") {
  fs::create_directories(dir);
  std::ofstream(dir / kVolumeMarker) << "{\"v\":1,\"volume_id\":" << id << ",\"node\":\"" << node << "\"}\n";
}

}  // namespace

// 다른 볼륨 · 다른 PC 의 디스크(표식의 volume_id 가 다르다)가 그 경로에 붙었다: 녹화가 남아 있어도 쓰지 않고,
// 보존이 그 디스크의 용량으로 이 볼륨의 행을 지우거나 DEK 를 파기하지 않는다(리뷰 M2). 보존 기간이 지난 날의 DEK 는
// R2.6 (나)대로 파기한다 — 행은 남는다(S5 R8a).
TEST(VolumePresence, ForeignMarkerIsOfflineAndRetentionKeepsRowsAndKeys) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.retention_days = 1; });
  const auto r = recordTwo(env, cam);
  env.sql("UPDATE rec_files SET locked=0");
  fs::rename(env.vol, env.tmp.path() / "vol0-detached");
  writeMarker(env.vol, 999);
  fs::create_directories(env.vol / "rec" / "other");  // 그 디스크에도 녹화가 있다

  // 실행 중에 바뀌었다(DB 는 아직 active): 보존이 건너뛰고 offline 으로 두며 한 번 경보한다.
  env.sql("UPDATE volumes SET max_use_pct=0, reserve_gb=0");
  StorageManager sm(*env.index, *env.keys, *env.nvrdb);
  sm.enforce(nvr::nowUs());  // 보존 기간 안 — 용량 압박만
  EXPECT_EQ(env.index->files().size(), 2u);
  EXPECT_TRUE(env.keys->byId(r.files[0].key_id));
  sm.enforce(nvr::nowUs() + 10 * 86'400 * kSec);
  sm.enforce(nvr::nowUs() + 10 * 86'400 * kSec);
  EXPECT_EQ(env.index->files().size(), 2u);
  EXPECT_FALSE(env.keys->byId(r.files[0].key_id));  // (나) 보존 기간이 지났다 — 행은 남는다
  EXPECT_EQ(volumeState(env), "offline");
  ASSERT_EQ(volumeEvents(env).size(), 1u);
  EXPECT_EQ(volumeEvents(env)[0].data["reason"], "marker_removed");

  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  EXPECT_EQ(volumeState(env), "offline");
  recordFile(rec, cam, r.t + 120 * kSec);
  rec.stop();
  EXPECT_EQ(env.index->files().size(), 2u);
  EXPECT_EQ(readVolumeMarker(env.vol)->volume_id, 999);  // 남의 표식을 덮어쓰지 않는다
  const auto evs = volumeEvents(env);
  ASSERT_EQ(evs.size(), 2u);
  EXPECT_TRUE(std::any_of(evs.begin(), evs.end(), [](const auto& e) { return e.data["reason"] == "foreign"; }));
}

// 같은 디스크를 두 경로로 붙였다(둘째 경로에 첫째 볼륨의 표식): 둘째는 offline 이고 둘 다에 쓰지 않는다.
TEST(VolumePresence, SameDiskOnTwoPathsUsesOnlyOne) {
  Env env;
  const fs::path vol2 = env.tmp.path() / "vol1";
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const auto cam2 = env.addCamera("rtsp://y/main", "rtsp://y/sub");
  const int64_t vol_id = env.index->ensureVolume(env.vol, "record");
  writeMarker(vol2, vol_id, env.node.str());
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol, vol2}, env.node});
  rec.start();
  const auto vols = env.index->volumes();
  ASSERT_EQ(vols.size(), 2u);
  EXPECT_EQ(vols[0].state, "active");
  EXPECT_EQ(vols[1].state, "offline");
  const int64_t t = pastStartUs(600 * kSec, 10 * kSec);
  recordFile(rec, cam, t);
  recordFile(rec, cam2, t);
  rec.stop();
  EXPECT_EQ(env.index->files().size(), 2u);
  for (const auto& f : env.index->files()) EXPECT_EQ(f.volume_id, vol_id);
  ASSERT_EQ(volumeEvents(env).size(), 1u);
  EXPECT_EQ(volumeEvents(env)[0].data["reason"], "duplicate");
  EXPECT_EQ(volumeEvents(env)[0].severity, 3);  // 쓸 볼륨이 남아 있다
}

// 같은 경로에 새 디스크로 바꿨다: offline · 경보(볼륨이 하나뿐이라 녹화가 멈춤 — 심각 4) → 받아들이면 파일이 없는 행은
// 타임라인 · 재생에서 빠지고(세그먼트 · span 삭제, 행 · 상태는 그대로 — damaged 아님), 증거 잠금 행은 그대로, 표식을 쓰고
// 바로 녹화한다(리뷰 M1 · M5).
TEST(VolumePresence, ReplacedDiskAlertsAndCanBeAccepted) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const auto r = recordTwo(env, cam);  // files[0] 잠김
  fs::rename(env.vol, env.tmp.path() / "vol0-old-disk");
  fs::create_directories(env.vol);

  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  EXPECT_EQ(volumeState(env), "offline");
  const auto evs = volumeEvents(env);
  ASSERT_EQ(evs.size(), 1u);
  EXPECT_EQ(evs[0].severity, 4);
  EXPECT_EQ(evs[0].data["reason"], "replaced");
  EXPECT_EQ(evs[0].data["recording_stopped"], true);

  const int64_t id = env.index->volumes()[0].id;
  EXPECT_THROW(rec.acceptVolume(id + 100), std::out_of_range);
  ASSERT_EQ(env.index->segmentsOfFile(r.files[1].id).size(), 1u);
  const auto res = rec.acceptVolume(id);
  EXPECT_EQ(res.lost, 1);
  EXPECT_EQ(res.lost_files, std::vector<int64_t>{r.files[1].id});
  EXPECT_EQ(res.kept_locked, 1);
  EXPECT_THROW(rec.acceptVolume(id), std::logic_error);  // 이미 쓴다
  EXPECT_EQ(volumeState(env), "active");
  EXPECT_EQ(readVolumeMarker(env.vol)->volume_id, id);
  EXPECT_EQ(readVolumeMarker(env.vol)->node, env.node.str());
  EXPECT_TRUE(env.index->segmentsOfFile(r.files[1].id).empty());  // 없는 녹화는 타임라인에서 빠진다
  EXPECT_FALSE(env.index->segmentsOfFile(r.files[0].id).empty());  // 잠긴 행은 그대로
  for (const auto& s : env.index->spans(cam, 0, 0, INT64_MAX))
    EXPECT_FALSE(s.start_us <= r.t + 60 * kSec + kSec && r.t + 60 * kSec + kSec < s.end_us) << "없는 녹화가 span 에 남았다";
  recordFile(rec, cam, r.t + 120 * kSec);
  rec.stop();

  const auto files = env.index->files();
  ASSERT_EQ(files.size(), 3u);
  EXPECT_EQ(files[0].locked, 1);
  EXPECT_EQ(files[0].state, "closed");  // 잠긴 행은 그대로
  EXPECT_EQ(files[1].state, "closed");  // 행은 감사 흔적으로 남고 상태도 그대로(damaged 아님)
  EXPECT_EQ(files[2].state, "closed");
  verifyFile(env, files[2]);
}

// 다른 볼륨의 표식이 있는 디스크는 받아들이지 않는다.
TEST(VolumePresence, AcceptRefusesDiskWithAnotherVolumesMarker) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  recordTwo(env, cam);
  fs::rename(env.vol, env.tmp.path() / "vol0-old-disk");
  writeMarker(env.vol, 999);
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  EXPECT_THROW(rec.acceptVolume(env.index->volumes()[0].id), std::logic_error);
  EXPECT_EQ(volumeState(env), "offline");
  rec.stop();
}

// 실행 중 표식이 사라졌다: 그 볼륨에 새 세그먼트를 쓰지 않고 offline · 경보 한 번(보존도 다시 경보하지 않는다).
// 표식이 돌아오면 다시 쓴다(리뷰 M3).
TEST(VolumePresence, MarkerRemovedWhileRecordingStopsWritingAndAlertsOnce) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.segment_seconds = 1; });
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  rec.onStreamInfo(cam, 0, h264Params());
  const int64_t t = pastStartUs(1800 * kSec, 1200 * kSec);
  int frame = 0;
  auto gop = [&] {  // 1초 · IDR 하나
    for (int i = 0; i < 30; ++i, ++frame) rec.onFrame(cam, 0, h264Frame(t + int64_t{frame} * kSec / 30, i == 0));
  };
  gop();
  gop();
  ASSERT_TRUE(waitUntil([&] { return env.index->files().size() == 1; }, std::chrono::seconds(10)));
  const int64_t first = env.index->files()[0].id;
  ASSERT_TRUE(fs::remove(env.vol / kVolumeMarker));
  ASSERT_TRUE(waitUntil(
      [&] {
        gop();
        return volumeState(env) == "offline";
      },
      std::chrono::seconds(20)));
  ASSERT_TRUE(waitUntil([&] { return env.index->fileById(first)->state == "closed"; }, std::chrono::seconds(10)));
  const auto size = env.index->fileById(first)->size;
  for (int i = 0; i < 5; ++i) gop();
  StorageManager(*env.index, *env.keys, *env.nvrdb).enforce(nvr::nowUs());
  ASSERT_EQ(volumeEvents(env).size(), 1u);
  EXPECT_EQ(volumeEvents(env)[0].data["reason"], "marker_removed");
  EXPECT_FALSE(fs::exists(env.vol / kVolumeMarker));  // 녹화기가 표식을 다시 만들지 않는다
  EXPECT_EQ(env.index->files().size(), 1u);

  writeMarker(env.vol, env.index->volumes()[0].id, env.node.str());
  ASSERT_TRUE(waitUntil(
      [&] {
        gop();
        return env.index->files().size() == 2;
      },
      std::chrono::seconds(20)));
  rec.stop();
  EXPECT_EQ(volumeState(env), "active");
  EXPECT_EQ(env.index->fileById(first)->size, size);  // 사라진 동안 그 파일에 더 쓰지 않았다
  for (const auto& f : env.index->files()) verifyFile(env, f);
}

// 다른 노드(PC)의 디스크가 같은 번호의 표식을 가지고 붙었다: 번호만 같아서는 그 볼륨으로 보지 않는다(재리뷰 M2 잔여).
TEST(VolumePresence, SameVolumeIdFromAnotherNodeIsForeign) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const auto r = recordTwo(env, cam);
  const int64_t id = env.index->volumes()[0].id;
  fs::rename(env.vol, env.tmp.path() / "vol0-detached");
  writeMarker(env.vol, id, nvr::Uuid::generate().str());
  fs::create_directories(env.vol / "rec" / "other");
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  EXPECT_EQ(volumeState(env), "offline");
  ASSERT_EQ(volumeEvents(env).size(), 1u);
  EXPECT_EQ(volumeEvents(env)[0].data["reason"], "foreign");
  EXPECT_THROW(rec.acceptVolume(id), std::logic_error);
  recordFile(rec, cam, r.t + 120 * kSec);
  rec.stop();
  EXPECT_EQ(env.index->files().size(), 2u);
  // 보존도 그 볼륨을 이 노드의 것으로 보지 않는다.
  env.sql("UPDATE volumes SET state='active', max_use_pct=0, reserve_gb=0");
  StorageManager(*env.index, *env.keys, *env.nvrdb, nullptr, env.node.str()).enforce(nvr::nowUs() + 40 * 86'400 * kSec);
  EXPECT_EQ(env.index->files().size(), 2u);
}

// 경로가 없는 볼륨(마운트가 빠짐)은 받아들이지 않는다 — 시스템 디스크에 폴더 · 표식을 만들지 않고 행도 그대로(재리뷰 n1).
// 표식을 쓸 수 없으면 행을 바꾸지 않는다(재리뷰 n2).
TEST(VolumePresence, AcceptRefusesMissingPathAndKeepsRowsWhenMarkerCannotBeWritten) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const auto r = recordTwo(env, cam);
  fs::rename(env.vol, env.tmp.path() / "vol0-detached");
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  rec.start();
  const int64_t id = env.index->volumes()[0].id;
  EXPECT_THROW(rec.acceptVolume(id), std::logic_error);
  EXPECT_FALSE(fs::exists(env.vol));
  fs::create_directories(env.vol / kVolumeMarker);  // 표식 자리에 폴더 — 파일을 쓸 수 없다
  EXPECT_THROW(rec.acceptVolume(id), std::runtime_error);
  EXPECT_EQ(volumeState(env), "offline");
  for (const auto& f : r.files) EXPECT_FALSE(env.index->segmentsOfFile(f.id).empty()) << f.id;
  rec.stop();
}

// 받아들이기는 행이 많아도 녹화기 잠금을 쥐고 정리하지 않는다 — 그동안 다른 볼륨 카메라의 프레임 넣기가 막히지 않는다(리뷰 M6).
TEST(VolumePresence, AcceptDoesNotBlockRecordingOnOtherVolumes) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const fs::path vol2 = env.tmp.path() / "vol1";
  env.index->ensureVolume(env.vol, "record");
  const int64_t id2 = env.index->ensureVolume(vol2, "record");
  fs::create_directories(vol2);  // 교체한 빈 디스크
  constexpr int kRows = 2000;
  env.sql("WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<" + std::to_string(kRows) +
          ") INSERT INTO rec_files(id,camera_id,stream,volume_id,path,key_id,day,start_us,end_us,size,state,locked) "
          "SELECT 100000+i,'cam-gone',0," + std::to_string(id2) + ",'" + nvr::server::record::utf8Path(vol2) +
          "/rec/x/'||i||'.nvb',1,'20261001',i,i+1,4096,'closed',0 FROM n");
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol, vol2}, env.node});
  rec.start();
  ASSERT_EQ(env.index->volumes()[1].state, "offline");
  rec.onStreamInfo(cam, 0, h264Params());

  std::atomic<bool> done{false};
  nvr::server::record::VolumeAcceptResult res;
  std::chrono::steady_clock::duration accept_took{};
  std::thread t([&] {
    const auto t0 = std::chrono::steady_clock::now();
    res = rec.acceptVolume(id2);
    accept_took = std::chrono::steady_clock::now() - t0;
    done = true;
  });
  const int64_t base = pastStartUs(3600 * kSec, 600 * kSec);
  std::chrono::steady_clock::duration worst{};
  for (int i = 0; !done; ++i) {
    const auto t0 = std::chrono::steady_clock::now();
    rec.onFrame(cam, 0, h264Frame(base + int64_t{i} * kSec / 30, i % 30 == 0));
    worst = std::max(worst, std::chrono::steady_clock::now() - t0);
    std::this_thread::yield();
  }
  t.join();
  rec.stop();
  EXPECT_EQ(res.lost, kRows);
  EXPECT_EQ(res.lost_files.size(), nvr::server::record::VolumeAcceptResult::kListedFiles);
  // 프레임 넣기가 받아들이기 시간 내내 막혔다면 worst ≈ accept_took 이다.
  EXPECT_LT(worst * 4, accept_took) << "worst " << std::chrono::duration_cast<std::chrono::milliseconds>(worst).count()
                                     << " ms · accept " << std::chrono::duration_cast<std::chrono::milliseconds>(accept_took).count() << " ms";
  EXPECT_EQ(env.index->volumes()[1].state, "active");
}

// 사용률 정리는 「파일 없음」 행을 건너뛰고 다음 실제 파일을 지운다 — 가장 오래된 행의 파일이 사라졌다고 그 볼륨 정리가 멈추면
// 디스크가 차 녹화가 멈춘다(리뷰 M7). 파일 없는 행은 사용률로는 지우지 않고(공간이 늘지 않으므로) 파일마다 한 번 경보한다.
// 지울 실제 파일이 없는데 상한을 넘으면 storage.volume_full(심각 4)을 그 상태에 들어갈 때 한 번.
TEST(VolumePresence, UsageCleanupSkipsMissingFilesAndAlertsWhenNothingIsLeft) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const auto r = recordTwo(env, cam);
  env.sql("UPDATE rec_files SET locked=0");
  ASSERT_TRUE(fs::remove(fromUtf8(r.files[0].path)));
  env.sql("UPDATE volumes SET max_use_pct=0, reserve_gb=0");
  StorageManager sm(*env.index, *env.keys, *env.nvrdb, nullptr, env.node.str());
  sm.enforce(nvr::nowUs());
  const auto left = env.index->files();
  ASSERT_EQ(left.size(), 1u);  // 파일이 있는 둘째는 지웠다
  EXPECT_EQ(left[0].id, r.files[0].id);
  EXPECT_FALSE(fs::exists(fromUtf8(r.files[1].path)));
  EXPECT_TRUE(env.keys->byId(r.files[0].key_id));  // 파일 없는 행이 남아 그날 DEK 도 남는다
  sm.enforce(nvr::nowUs());
  const auto missing = volumeEvents(env, "storage.file_missing");
  ASSERT_EQ(missing.size(), 1u);
  EXPECT_EQ(missing[0].data["files"], nlohmann::json::array({r.files[0].id}));
  const auto full = volumeEvents(env, "storage.volume_full");
  ASSERT_EQ(full.size(), 1u);  // 두 번 돌려도 한 번
  EXPECT_EQ(full[0].severity, 4);
  EXPECT_EQ(full[0].data["reason"], "no_deletable_files");
}

// 보존 기간이 지난 행은 파일이 없어도 지우고, 마지막 행이면 그날 DEK 를 파기한다 — 교체로 빠진 옛 디스크의 사본도 기간 뒤에는
// 복호화할 수 없게(리뷰 M7).
TEST(VolumePresence, RetentionDeletesExpiredRowsEvenWhenTheFileIsMissing) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.retention_days = 1; });
  const auto r = recordTwo(env, cam);
  env.sql("UPDATE rec_files SET locked=0");
  env.sql("UPDATE volumes SET max_use_pct=100, reserve_gb=0");
  ASSERT_TRUE(fs::remove(fromUtf8(r.files[0].path)));
  StorageManager(*env.index, *env.keys, *env.nvrdb, nullptr, env.node.str()).enforce(nvr::nowUs() + 10 * 86'400 * kSec);
  EXPECT_TRUE(env.index->files().empty());
  EXPECT_FALSE(env.keys->byId(r.files[0].key_id));  // crypto-shredding
}
