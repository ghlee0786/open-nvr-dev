// StorageManager 시험 — 가짜 시각으로 보존 기간 · 볼륨 사용률 정리와 crypto-shredding 을 본다.
#include <gtest/gtest.h>

#include "auth/audit_log.h"
#include "nvrcore/time.h"
#include "record/recorder.h"
#include "record/storage_manager.h"
#include "record_env.h"

using namespace rectest;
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
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
    rec.start();
    recordFile(rec, cam, old_day);
    recordFile(rec, cam, old_day + 600 * kSec);
    recordFile(rec, cam, new_day);
    rec.stop();
  }
  auto files = env.index->files();
  ASSERT_EQ(files.size(), 3u);
  ASSERT_TRUE(env.index->keyFor(cam, "20260910"));
  // 디스크 사정에 따라 사용률 정리가 끼어들지 않게 한다.
  env.sql("UPDATE volumes SET max_use_pct=100, reserve_gb=0");
  // 오래된 날의 파일 하나를 잠그면 그 파일과 그날의 DEK 는 남는다.
  env.sql("UPDATE rec_files SET locked=1 WHERE id=" + std::to_string(files[1].id));

  StorageManager sm(*env.index, *env.keys, *env.nvrdb);
  sm.enforce(now);
  EXPECT_FALSE(env.index->fileById(files[0].id));
  EXPECT_FALSE(fs::exists(fromUtf8(files[0].path)));
  EXPECT_TRUE(env.index->fileById(files[1].id));
  EXPECT_TRUE(env.index->keyFor(cam, "20260910"));

  env.sql("UPDATE rec_files SET locked=0");
  sm.enforce(now);
  for (int i : {0, 1}) {
    EXPECT_FALSE(env.index->fileById(files[i].id)) << i;
    EXPECT_FALSE(fs::exists(fromUtf8(files[i].path))) << i;
  }
  EXPECT_TRUE(env.index->segments(cam, 0, old_day - kDay, old_day + kDay).empty());
  EXPECT_TRUE(env.index->spans(cam, 0, old_day - kDay, old_day + kDay).empty());
  EXPECT_FALSE(env.index->keyFor(cam, "20260910"));  // crypto-shredding
  EXPECT_FALSE(env.keys->byId(files[0].key_id));

  // 보존 기간 안의 어제 녹화는 그대로이고 읽힌다.
  auto kept = env.index->fileById(files[2].id);
  ASSERT_TRUE(kept);
  EXPECT_EQ(env.index->segments(cam, 0, new_day - kDay, new_day + kDay).size(), 1u);
  EXPECT_EQ(env.index->spans(cam, 0, new_day - kDay, new_day + kDay).size(), 1u);
  EXPECT_TRUE(env.index->keyFor(cam, "20261022"));
  verifyFile(env, *kept);
}

TEST(StorageManager, VolumeUsageDeletesOldestUnlockedFiles) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  const int64_t t = pastStartUs(3600 * kSec, 123 * kSec);  // 세 파일이 같은 날이어야 아래 DEK 검사가 뜻을 갖는다
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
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
  EXPECT_TRUE(env.index->keyFor(cam, nvr::dayOf(t)));  // 같은 날 파일이 남아 DEK 도 남는다
}

// 파기는 감사 체인에 남는다(PRD R8.11 · U5): 파일마다 rec.delete{카메라, 파일 · 구간, retention · capacity}, 그날의 DEK 를
// 지우면 crypto.shred{카메라, 날짜 · key_id}. 시스템 행이고 체인이 검증된다.
TEST(StorageManager, DeletionAndShreddingAreAuditRows) {
  Env env;
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.retention_days = 30; });
  const int64_t now = nvr::dayStartUs("20261023") + 12 * 3600 * kSec;
  const int64_t old_day = nvr::dayStartUs("20260910") + 3600 * kSec;
  const int64_t new_day = nvr::dayStartUs("20261022") + 3600 * kSec;
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
    rec.start();
    recordFile(rec, cam, old_day);
    recordFile(rec, cam, new_day);
    rec.stop();
  }
  const auto files = env.index->files();
  ASSERT_EQ(files.size(), 2u);
  const auto old_key = env.index->keyFor(cam, "20260910");
  ASSERT_TRUE(old_key);
  env.sql("UPDATE volumes SET max_use_pct=100, reserve_gb=0");

  namespace auth = nvr::server::auth;
  auth::AuditOptions o;
  o.background = false;
  auto audit = auth::AuditLog::open(env.tmp.path() / "audit.db", std::vector<uint8_t>(32, 0x42), o);
  StorageManager(*env.index, *env.keys, *env.nvrdb, audit.get()).enforce(now);
  ASSERT_FALSE(env.index->fileById(files[0].id));

  auth::AuditQuery q;
  q.action = "rec.delete";
  auto del = audit->list(q);
  ASSERT_EQ(del.size(), 1u);
  EXPECT_EQ(del[0]["target"], cam);
  EXPECT_EQ(del[0]["reason"], "retention");
  EXPECT_EQ(del[0]["username"], "system");
  EXPECT_EQ(del[0]["category"], "retention");
  EXPECT_EQ(del[0]["detail"]["file_id"], files[0].id);
  EXPECT_EQ(del[0]["detail"]["start_us"], files[0].start_us);
  EXPECT_EQ(del[0]["detail"]["end_us"], files[0].end_us);
  q.action = "crypto.shred";
  auto shred = audit->list(q);
  ASSERT_EQ(shred.size(), 1u);
  EXPECT_EQ(shred[0]["target"], cam);
  EXPECT_EQ(shred[0]["reason"], "retention");
  EXPECT_EQ(shred[0]["detail"]["day"], "20260910");
  EXPECT_EQ(shred[0]["detail"]["key_id"], old_key->id);
  EXPECT_LT(del[0]["seq"].get<int64_t>(), shred[0]["seq"].get<int64_t>());

  // 볼륨 용량 정리 — rec.delete 의 사유는 capacity, crypto.shred 는 volume_full
  env.sql("UPDATE volumes SET max_use_pct=0, reserve_gb=0");
  StorageManager(*env.index, *env.keys, *env.nvrdb, audit.get()).enforce(now);
  EXPECT_TRUE(env.index->files().empty());
  q.action = "rec.delete";
  del = audit->list(q);
  ASSERT_EQ(del.size(), 2u);
  EXPECT_EQ(del[0]["reason"], "capacity");
  EXPECT_EQ(del[0]["detail"]["file_id"], files[1].id);
  q.action = "crypto.shred";
  shred = audit->list(q);
  ASSERT_EQ(shred.size(), 2u);
  EXPECT_EQ(shred[0]["reason"], "volume_full");
  EXPECT_TRUE(audit->verifyChain());
}
