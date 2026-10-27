// 녹화 볼륨 감사(V4 storage.volume_attach · storage.volume_detach)와 녹화기 자체시험(V8 record 항목).
#include <gtest/gtest.h>

#include "auth/audit_log.h"
#include "record/paths.h"
#include "record/selftest.h"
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

nlohmann::json rows(auth::AuditLog& audit) {
  auth::AuditQuery q;
  q.action = "storage.volume_attach,storage.volume_detach";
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
  Recorder rec(*env.nvrdb, *env.index, *env.keys, RecorderOptions{{env.vol}, nvr::Uuid::generate()});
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
