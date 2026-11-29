// 녹화 볼륨 감사(V4 storage.volume_attach · storage.volume_detach)와 녹화기 자체시험(V8 record 항목).
#include <gtest/gtest.h>
#include <algorithm>
#include <optional>

#include "auth/audit_log.h"
#include "record/paths.h"
#include "record/selftest.h"
#include "record/storage_manager.h"
#include "record/volume_watch.h"
#include "record_env.h"

using nvr::server::record::Recorder;
using nvr::server::record::RecorderOptions;
using nvr::server::record::VolumeWatch;
namespace auth = nvr::server::auth;
namespace fs = std::filesystem;

namespace {

std::unique_ptr<auth::AuditLog> openAudit(const fs::path& dir) {
  auth::AuditOptions o;
  o.background = false;
  return auth::AuditLog::open(dir / "audit.db", std::vector<uint8_t>(32, 0x42), o);
}

nlohmann::json rows(auth::AuditLog& audit, const std::string& actions = "storage.volume_attach,storage.volume_detach") {
  auth::AuditQuery q;
  q.action = actions;
  q.sort = "seq";
  q.order = "asc";
  return audit.list(q);
}

}  // namespace

TEST(VolumeWatch, AttachAtFirstPollThenDetachAndReattach) {
  ASSERT_EQ(kc_init(), KC_OK);
  nvr::test::TempDir tmp;
  auto audit = openAudit(tmp.path());
  const fs::path vol = tmp.path() / "vol0", missing = tmp.path() / "usb";
  fs::create_directories(vol);
  VolumeWatch watch({vol, missing}, audit.get());
  watch.poll();
  auto r = rows(*audit);
  ASSERT_EQ(r.size(), 1u);  // 붙어 있는 볼륨만
  EXPECT_EQ(r[0]["action"], "storage.volume_attach");
  EXPECT_EQ(r[0]["target"], nvr::server::record::utf8Path(vol));
  EXPECT_EQ(r[0]["category"], "retention");
  EXPECT_GT(r[0]["detail"]["capacity_bytes"].get<int64_t>(), 0);
  watch.poll();
  EXPECT_EQ(rows(*audit).size(), 1u);  // 바뀐 것이 없으면 남기지 않는다

  fs::create_directories(missing);  // 매체를 꽂았다
  fs::remove_all(vol);              // 매체를 뽑았다
  watch.poll();
  r = rows(*audit);
  ASSERT_EQ(r.size(), 3u);
  EXPECT_EQ(r[1]["action"], "storage.volume_detach");
  EXPECT_EQ(r[1]["target"], nvr::server::record::utf8Path(vol));
  EXPECT_EQ(r[2]["action"], "storage.volume_attach");
  EXPECT_EQ(r[2]["target"], nvr::server::record::utf8Path(missing));
}

TEST(Recorder, SelfTestNeedsStartedWritableVolumes) {
  rectest::Env env;
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
  auto provider = nvr::server::record::makeSelfTestProvider(rec);
  EXPECT_EQ(provider->name(), "record");
  auto r = provider->run();
  EXPECT_FALSE(r.ok);  // 시작 전
  rec.start();
  r = provider->run();
  EXPECT_TRUE(r.ok) << r.detail;
  EXPECT_FALSE(fs::exists(env.vol / ".nvr-selftest.tmp"));  // 시험 파일은 지운다
  rec.stop();
  EXPECT_FALSE(provider->run().ok);
}

// S5 R8b — 파일을 닫으면 감사 rec.file_close{file_id, camera, key_id, last_seq, file_end_tag}(파일 밖 무결성 앵커, PRD R2.2 ·
// R8.11) 가 HMAC 체인에 남는다. 값은 recindex 행 · 파일의 FILE_END 와 같다.
TEST(Recorder, ClosingAFileLeavesTheFileCloseAnchorInTheAuditChain) {
  rectest::Env env;
  auto audit = openAudit(env.tmp.path());
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub");
  RecorderOptions o{{env.vol}, env.node};
  o.audit = audit.get();
  Recorder rec(*env.nvrdb, *env.index, *env.keys, o);
  rec.start();
  rec.onStreamInfo(cam, 0, rectest::h264Params());
  const int64_t t0 = rectest::pastStartUs(600'000'000, 10'000'000);
  for (int i = 0; i < 90; ++i) rec.onFrame(cam, 0, rectest::h264Frame(t0 + i * 1'000'000 / 30, i % 30 == 0));
  rec.onChannelDown(cam, 0);
  rec.stop();
  const auto files = env.index->files();
  ASSERT_EQ(files.size(), 1u);
  ASSERT_TRUE(files[0].last_seq);
  const auto r = rows(*audit, "rec.file_close");
  ASSERT_EQ(r.size(), 1u);
  EXPECT_EQ(r[0]["category"], "retention");
  const auto& d = r[0]["detail"];
  EXPECT_EQ(d["file_id"], files[0].id);
  EXPECT_EQ(d["camera"], cam);
  EXPECT_EQ(d["key_id"], files[0].key_id);
  EXPECT_EQ(d["last_seq"], *files[0].last_seq);
  ASSERT_TRUE(d["file_end_tag"].is_string());
  EXPECT_EQ(d["file_end_tag"].get<std::string>().size(), 32u);
  EXPECT_NE(d["file_end_tag"], std::string(32, '0'));
  EXPECT_TRUE(audit->verifyChain());
}

// S5 R8b — 보존 삭제와 DEK 파기는 텍스트 로그가 아니라 감사 체인에 남는다: rec.delete{camera, file_id, start_us, end_us, reason} ·
// crypto.shred{camera, day, key_id, reason}(PRD R2.6 삭제 순서 7 · 파기 절차).
TEST(StorageManager, RetentionDeleteAndShredAreInTheAuditChain) {
  rectest::Env env;
  auto audit = openAudit(env.tmp.path());
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.retention_days = 30; });
  const int64_t day = 86'400LL * 1'000'000;
  const int64_t now = nvr::dayStartUs("20261023") + day / 2;
  const int64_t old = nvr::dayStartUs("20260910") + 3600LL * 1'000'000;
  {
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
    rec.start();
    rec.onStreamInfo(cam, 0, rectest::h264Params());
    for (int i = 0; i < 90; ++i) rec.onFrame(cam, 0, rectest::h264Frame(old + i * 1'000'000 / 30, i % 30 == 0));
    rec.onChannelDown(cam, 0);
    rec.stop();
  }
  const auto files = env.index->files();
  ASSERT_EQ(files.size(), 1u);
  env.sql("UPDATE volumes SET max_use_pct=100, reserve_gb=0");
  nvr::server::record::StorageManager sm(*env.index, *env.keys, *env.nvrdb, audit.get(), env.node.str());
  sm.enforce(now);
  ASSERT_FALSE(env.index->fileById(files[0].id));

  const auto del = rows(*audit, "rec.delete");
  ASSERT_EQ(del.size(), 1u);
  EXPECT_EQ(del[0]["category"], "retention");
  EXPECT_EQ(del[0]["detail"]["camera"], cam);
  EXPECT_EQ(del[0]["detail"]["file_id"], files[0].id);
  EXPECT_EQ(del[0]["detail"]["start_us"], files[0].start_us);
  EXPECT_EQ(del[0]["detail"]["end_us"], files[0].end_us);
  EXPECT_EQ(del[0]["detail"]["reason"], "retention");
  const auto shred = rows(*audit, "crypto.shred");
  ASSERT_EQ(shred.size(), 1u);
  EXPECT_EQ(shred[0]["detail"]["camera"], cam);
  EXPECT_EQ(shred[0]["detail"]["day"], files[0].day);
  EXPECT_EQ(shred[0]["detail"]["key_id"], files[0].key_id);
  EXPECT_EQ(shred[0]["detail"]["reason"], "retention");
  EXPECT_TRUE(audit->verifyChain());
}

// U-054 K9 ③(총괄 08:1x): rec.delete 행마다 detail.files 1 을 싣고, 보존 한 바퀴에서 증거 잠금으로 건너뛴 파일이 있으면 카메라마다
// 한 번 요약 행(result ok · files 0 · excluded_locked n). 클라이언트 audit_logic.cpp 의 합(files 는 없으면 1 · excluded_locked)이
// 지운 파일 1 · 잠금 건너뜀 1 로 맞아야 한다.
TEST(StorageManager, RetentionDeleteRowsCountFilesAndLockedSkips) {
  rectest::Env env;
  auto audit = openAudit(env.tmp.path());
  const auto cam = env.addCamera("rtsp://x/main", "rtsp://x/sub", [](auto& c) { c.recording.retention_days = 30; });
  const int64_t day = 86'400LL * 1'000'000;
  const int64_t now = nvr::dayStartUs("20261023") + day / 2;
  for (const char* d : {"20260910", "20260912"}) {
    const int64_t old = nvr::dayStartUs(d) + 3600LL * 1'000'000;
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
    rec.start();
    rec.onStreamInfo(cam, 0, rectest::h264Params());
    for (int i = 0; i < 90; ++i) rec.onFrame(cam, 0, rectest::h264Frame(old + i * 1'000'000 / 30, i % 30 == 0));
    rec.onChannelDown(cam, 0);
    rec.stop();
  }
  auto files = env.index->files();
  ASSERT_EQ(files.size(), 2u);
  std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) { return a.start_us < b.start_us; });
  env.sql("UPDATE rec_files SET locked=1 WHERE id=" + std::to_string(files[1].id));  // 증거 잠금
  env.sql("UPDATE volumes SET max_use_pct=100, reserve_gb=0");
  nvr::server::record::StorageManager sm(*env.index, *env.keys, *env.nvrdb, audit.get(), env.node.str());
  sm.enforce(now);
  ASSERT_FALSE(env.index->fileById(files[0].id));
  ASSERT_TRUE(env.index->fileById(files[1].id));

  const auto del = rows(*audit, "rec.delete");
  ASSERT_EQ(del.size(), 2u) << del.dump();
  int64_t sum_files = 0, sum_excluded = 0;
  for (const auto& r : del) {
    EXPECT_EQ(r["result"], "ok") << r.dump();
    EXPECT_EQ(r["detail"]["camera"], cam) << r.dump();
    ASSERT_TRUE(r["detail"].contains("files")) << r.dump();
    sum_files += r["detail"]["files"].get<int64_t>();
    sum_excluded += r["detail"].value("excluded_locked", int64_t{0});
  }
  EXPECT_EQ(sum_files, 1);
  EXPECT_EQ(sum_excluded, 1);
  EXPECT_TRUE(audit->verifyChain());
  // 리뷰 50c9 MINOR 1 — 총괄 14:0x 결정 변경(08:1x ③ 「바퀴마다」 → 「바뀔 때만」): 요약은 그 카메라의 excluded_locked 가 바뀔
  // 때만 — 같은 값이면 다음 주기(60초)에 행 0, 하루 한 번도 다시 내지 않는다. 0 으로 돌아가면 한 번 0 을 낸다
  // (증거 잠금이 몇 달이면 하루 1,440 행 · 잠금 제외 합계 부풀림을 막는다)
  sm.enforce(now + 60'000'000);
  EXPECT_EQ(rows(*audit, "rec.delete").size(), 2u) << rows(*audit, "rec.delete").dump();
  // 잠긴 파일이 하나 더 생기면(1 → 2) 그 주기에 한 번 낸다
  {
    const int64_t old = nvr::dayStartUs("20260914") + 3600LL * 1'000'000;
    Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, env.node});
    rec.start();
    rec.onStreamInfo(cam, 0, rectest::h264Params());
    for (int i = 0; i < 90; ++i) rec.onFrame(cam, 0, rectest::h264Frame(old + i * 1'000'000 / 30, i % 30 == 0));
    rec.onChannelDown(cam, 0);
    rec.stop();
  }
  env.sql("UPDATE rec_files SET locked=1");
  sm.enforce(now + 120'000'000);
  const auto after = rows(*audit, "rec.delete");
  ASSERT_EQ(after.size(), 3u) << after.dump();
  EXPECT_EQ(after[2]["detail"].value("excluded_locked", int64_t{0}), 2) << after.dump();
  sm.enforce(now + 180'000'000);
  EXPECT_EQ(rows(*audit, "rec.delete").size(), 3u);
  // 잠금을 풀면 그 파일들이 지워지고(files 1 씩) 잠금 제외가 0 으로 돌아간 것을 한 번 낸다. 그 뒤로는 내지 않는다
  env.sql("UPDATE rec_files SET locked=0");
  sm.enforce(now + 240'000'000);
  const auto unlocked = rows(*audit, "rec.delete");
  int zero = 0;
  for (size_t i = 3; i < unlocked.size(); ++i)
    if (unlocked[i]["detail"].contains("excluded_locked")) {
      EXPECT_EQ(unlocked[i]["detail"]["excluded_locked"], 0) << unlocked.dump();
      EXPECT_EQ(unlocked[i]["detail"]["files"], 0) << unlocked.dump();
      ++zero;
    }
  EXPECT_EQ(zero, 1) << unlocked.dump();
  sm.enforce(now + 300'000'000);
  EXPECT_EQ(rows(*audit, "rec.delete").size(), unlocked.size());
  EXPECT_TRUE(audit->verifyChain());
}

// 주 루프의 저장 감시는 공간을 직접 재지 않고 캐시(작업 스레드가 잼)를 읽는다. 캐시가 모르면(오래됨 · 아직 안 잼) 그 볼륨은 앞 상태
// 그대로 — 끊긴 네트워크 볼륨을 '뽑힘'으로 잘못 남기지 않는다. 캐시가 안다고 하면 지금처럼 attach · detach(볼륨 공간 캐시 카드 · 총괄).
TEST(VolumeWatch, UnknownSpaceKeepsStateWithoutAudit) {
  ASSERT_EQ(kc_init(), KC_OK);
  nvr::test::TempDir tmp;
  auto audit = openAudit(tmp.path());
  const fs::path vol = tmp.path() / "nas";
  std::optional<VolumeWatch::Reading> now = VolumeWatch::Reading{true, 1000, 400};
  VolumeWatch watch({vol}, audit.get(), [&](const fs::path& p) {
    EXPECT_EQ(p, vol);
    return now;
  });
  watch.poll();
  auto r = rows(*audit);
  ASSERT_EQ(r.size(), 1u);
  EXPECT_EQ(r[0]["action"], "storage.volume_attach");
  EXPECT_EQ(r[0]["detail"]["capacity_bytes"], 1000);
  now.reset();  // 모름
  watch.poll();
  watch.poll();
  EXPECT_EQ(rows(*audit).size(), 1u);
  now = VolumeWatch::Reading{false, 0, 0};  // 안다 — 없다
  watch.poll();
  r = rows(*audit);
  ASSERT_EQ(r.size(), 2u);
  EXPECT_EQ(r[1]["action"], "storage.volume_detach");
}
