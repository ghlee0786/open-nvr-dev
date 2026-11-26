// 내보내기 작업의 요청 검사 · 계획 · 상태 기계(PRD R16 · E3-5) — 녹화 색인에 세그먼트 행만 넣고 ExportRunner 를 직접 부른다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <functional>

#include "db/repos.h"
#include "export/export_runner.h"
#include "nvrcore/time.h"
#include "nvrstore/recindex.h"
#include "support/test_support.h"

using namespace nvr::server;
using nlohmann::json;
namespace fs = std::filesystem;
namespace store = nvr::store;
namespace perm = nvr::perm;

namespace {

constexpr int64_t kSec = 1'000'000, kHour = 3600 * kSec;
const std::string kCamA = "bbbbbbbb-0000-4000-8000-00000000000a";
const std::string kCamB = "bbbbbbbb-0000-4000-8000-00000000000b";  // EXPORT 없음

class ExportRunnerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);  // 감사 체인(HMAC)이 암호 모듈을 쓴다
    db_ = db::Database::open(dir_.path() / "nvr.db");
    perms_ = std::make_unique<auth::PermissionEvaluator>(*db_);
    index_ = store::RecIndex::open(dir_.path() / "recindex.db");
    vol_ = index_->ensureVolume(dir_.path() / "vol0", "record");
    auth::AuditOptions ao;
    ao.node_id = "node-export-test";
    ao.background = false;
    audit_ = auth::AuditLog::open(dir_.path() / "audit.db", std::vector<uint8_t>(32, 0x5A), ao);
    db::CameraRepo cams(*db_);
    for (const auto& id : {kCamA, kCamB}) {
      nvr::dto::Camera c;
      c.id = id;
      c.name = "정문";
      c.host = "10.0.0.1";
      cams.put(c, std::nullopt);
    }
    now_ = nvr::nowUs();
    opts_.data_dir = dir_.path();
    opts_.now_us = [this] { return now_; };
  }

  auth::Principal user(const std::string& id, int limit_hours = 0) {
    auth::Principal p;
    p.user_id = id;
    p.username = "user-" + id;
    nvr::dto::RoleProfile role;
    role.id = "role-" + id;
    role.camera_rules = {{"camera", kCamA, perm::LIVE | perm::PLAYBACK | perm::EXPORT, 0}};
    role.playback_limit_hours = limit_hours;
    p.profiles = {role};
    return p;
  }

  // 카메라 A 에 [start, start + secs) 녹화 한 파일(세그먼트 4초씩, 세그먼트 바이트 seg_bytes).
  void record(int64_t start, int secs, int64_t seg_bytes = 1 << 20) {
    store::FileRow f;
    f.id = ++file_id_;
    f.camera_id = kCamA;
    f.volume_id = vol_;
    f.path = "vol0/" + std::to_string(f.id) + ".nvb";
    f.start_us = start;
    f.end_us = start + secs * kSec;
    f.state = "closed";
    index_->createFile(f);
    for (int s = 0; s < secs; s += 4) {
      store::SegmentRow seg;
      seg.camera_id = kCamA;
      seg.file_id = f.id;
      seg.seg_no = s / 4;
      seg.start_us = start + s * kSec;
      seg.end_us = start + std::min(s + 4, secs) * kSec;
      seg.length = seg_bytes;
      index_->addSegment(seg);
    }
  }

  exports::ExportRunner& runner() {
    if (!runner_) runner_ = std::make_unique<exports::ExportRunner>(*db_, *index_, *perms_, audit_.get(), opts_);
    return *runner_;
  }
  json body(int64_t from, int64_t to) {
    return {{"cameras", {kCamA}}, {"from_us", from}, {"to_us", to}, {"reason", "수사 협조"}};
  }
  // 걸린 오류의 {status, code, details}
  json fail(const std::function<void()>& fn) {
    try {
      fn();
    } catch (const exports::ExportError& e) {
      return {{"status", e.status}, {"code", e.code}, {"details", e.details}};
    }
    return nullptr;
  }
  size_t audits(const std::string& action) {
    auth::AuditQuery q;
    q.action = action;
    return audit_->list(q).size();
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_;
  std::unique_ptr<auth::PermissionEvaluator> perms_;
  std::unique_ptr<store::RecIndex> index_;
  std::unique_ptr<auth::AuditLog> audit_;
  int64_t vol_ = 0, file_id_ = 0, now_ = 0;
  exports::ExportOptions opts_;
  std::unique_ptr<exports::ExportRunner> runner_;
};

}  // namespace

using exports::ExportRunner;

// 3초 공백(> 2초) → 파일 둘 · 공백 하나, 작업은 queued 로 남고 excluded 에 no_recording.
TEST_F(ExportRunnerTest, GapMakesTwoFilesAndCreateQueuesTheJob) {
  const int64_t t0 = now_ - kHour;
  record(t0, 20);
  record(t0 + 23 * kSec, 20);
  const auto est = runner().estimate(user("u1"), body(t0, t0 + 43 * kSec));
  EXPECT_EQ(est["cameras"][0]["files"], 2);
  EXPECT_EQ(est["cameras"][0]["gaps"], json::array({{t0 + 20 * kSec, t0 + 23 * kSec}}));
  EXPECT_EQ(est["cameras"][0]["recorded_us"], 40 * kSec);

  const std::string id = runner().create(user("u1"), body(t0, t0 + 43 * kSec));
  const auto job = runner().get(user("u1"), id);
  ASSERT_TRUE(job);
  EXPECT_EQ((*job)["state"], "queued");
  EXPECT_EQ((*job)["excluded"][0]["why"], "no_recording");
  EXPECT_FALSE(runner().get(user("u2"), id));  // 남의 작업은 보이지 않는다
}

TEST_F(ExportRunnerTest, RejectsBadAndUnsupportedRequests) {
  const auto p = user("u1");
  const int64_t t0 = now_ - kHour;
  auto with = [&](json extra) {
    json b = body(t0, t0 + 60 * kSec);
    b.update(extra);
    return fail([&] { runner().create(p, b); });
  };
  EXPECT_EQ(with({{"reason", "  "}})["details"]["field"], "reason");
  EXPECT_EQ(with({{"to_us", t0 + 8 * 24 * kHour}})["details"]["field"], "to_us");  // 7일 넘음
  EXPECT_EQ(with({{"from_us", "x"}})["code"], "bad_request");
  EXPECT_EQ(with({{"format", "nvb_player"}})["details"]["what"], "format");
  EXPECT_EQ(with({{"watermark", "burn_in"}})["details"]["what"], "watermark");
  EXPECT_EQ(with({{"mask", true}})["details"]["what"], "mask");
  EXPECT_EQ(with({{"cameras", {kCamB}}})["status"], 403);
  EXPECT_TRUE(db_->query("SELECT id FROM exports").empty());
}

// 인증 구성은 평문 MP4 반출을 거부한다(R16 형식 정책).
TEST_F(ExportRunnerTest, CertifiedProfileRejectsMp4) {
  opts_.certified = true;
  const int64_t t0 = now_ - kHour;
  const auto e = fail([&] { runner().create(user("u1"), body(t0, t0 + 60 * kSec)); });
  EXPECT_EQ(e["status"], 400);
  EXPECT_EQ(e["code"], "format_not_allowed");
}

// playback_limit_hours 72 인 사용자가 100시간 전부터 → 72시간 앞은 excluded why=forbidden.
TEST_F(ExportRunnerTest, RangeOutsidePlaybackLimitIsExcludedAsForbidden) {
  const auto p = user("u1", 72);
  record(now_ - 100 * kHour, 40);
  record(now_ - 2 * kHour, 40);
  const int64_t from = now_ - 100 * kHour, to = now_ - kHour;
  const auto est = runner().estimate(p, body(from, to));
  EXPECT_EQ(est["cameras"][0]["forbidden"], json::array({{from, now_ - 72 * kHour}}));
  EXPECT_EQ(est["cameras"][0]["recorded_us"], 40 * kSec);  // 100시간 전 녹화는 빠진다
  const auto job = runner().get(p, runner().create(p, body(from, to)));
  EXPECT_EQ((*job)["excluded"][0]["why"], "forbidden");
  EXPECT_EQ((*job)["excluded"][0]["ranges"], json::array({{from, now_ - 72 * kHour}}));
}

// review b944: split.max_bytes 하한(0 또는 1 MiB 이상)과 부분 수 상한 — planParts 가 부분 수억 개를 만들지 않게.
TEST_F(ExportRunnerTest, SplitHasByteFloorAndPartLimit) {
  const auto p = user("u1");
  const int64_t t0 = now_ - 2 * kHour;
  record(t0, 400, int64_t{64} << 20);  // 100세그먼트 · 6.4 GiB
  auto est = [&](json split, int64_t to) {
    json b = body(t0, to);
    b["split"] = split;
    return fail([&] { runner().estimate(p, b); });
  };
  EXPECT_EQ(est({{"max_bytes", 1}}, t0 + 400 * kSec)["details"]["field"], "split.max_bytes");
  EXPECT_EQ(est({{"max_bytes", (1 << 20) - 1}}, t0 + 400 * kSec)["details"]["field"], "split.max_bytes");
  EXPECT_EQ(est({{"max_bytes", 1 << 20}}, t0 + 400 * kSec)["details"]["reason"], "too_many_parts");  // 6.4 GiB / 1 MiB
  EXPECT_EQ(est({{"minutes", 1}, {"max_bytes", 0}}, t0 + 7 * 24 * kHour - kSec)["details"]["reason"], "too_many_parts");
  EXPECT_TRUE(est({{"max_bytes", 0}}, t0 + 400 * kSec).is_null());
  EXPECT_TRUE(est({{"max_bytes", int64_t{256} << 20}}, t0 + 400 * kSec).is_null());
}

TEST_F(ExportRunnerTest, ConcurrencyLimitsAre429) {
  opts_.total = 3;
  const int64_t t0 = now_ - kHour;
  const auto b = body(t0, t0 + 60 * kSec);
  runner().create(user("u1"), b);
  runner().create(user("u1"), b);
  const auto mine = fail([&] { runner().create(user("u1"), b); });
  EXPECT_EQ(mine["status"], 429);
  EXPECT_EQ(mine["code"], "rate_limited");
  runner().create(user("u2"), b);
  EXPECT_EQ(fail([&] { runner().create(user("u3"), b); })["status"], 429);  // 전체 3
  runner().cancel(user("u1"), runner().list(user("u1"), {})["exports"][0]["id"].get<std::string>(), "10.0.0.9");
  EXPECT_TRUE(fail([&] { runner().create(user("u3"), b); }).is_null());  // 끝난 작업은 세지 않는다
}

TEST_F(ExportRunnerTest, ListCancelSweepAndRestart) {
  const auto p = user("u1");
  const int64_t t0 = now_ - kHour;
  const std::string a = runner().create(p, body(t0, t0 + 60 * kSec));
  now_ += kSec;
  const std::string b = runner().create(p, body(t0, t0 + 60 * kSec));
  ExportRunner::ListQuery first;
  first.limit = 1;
  const auto page = runner().list(p, first);
  EXPECT_EQ(page["exports"][0]["id"], b);  // 최근 것부터
  ExportRunner::ListQuery next;
  next.cursor = page["next_cursor"].get<std::string>();
  EXPECT_EQ(runner().list(p, next)["exports"][0]["id"], a);

  // 받을 수 있는 작업(ready)을 취소하면 폴더를 지운다.
  db_->exec("UPDATE exports SET state='ready' WHERE id=?", {a});
  fs::create_directories(runner().jobDir(a) / "files");
  EXPECT_EQ(runner().cancel(p, a, "10.0.0.9"), "cancelled");
  EXPECT_FALSE(fs::exists(runner().jobDir(a)));
  EXPECT_EQ(audits("export.cancel"), 1u);
  EXPECT_FALSE(runner().cancel(user("u2"), b, "10.0.0.9"));  // 남의 작업

  // ready 는 expires_us(24시간) 뒤 expired — 행은 대장으로 남는다.
  db_->exec("UPDATE exports SET state='ready' WHERE id=?", {b});
  fs::create_directories(runner().jobDir(b));
  runner().sweep(now_ + 23 * kHour);
  EXPECT_EQ((*runner().get(p, b))["state"], "ready");
  runner().sweep(now_ + 25 * kHour);
  EXPECT_EQ((*runner().get(p, b))["state"], "expired");
  EXPECT_FALSE(fs::exists(runner().jobDir(b)));
  EXPECT_EQ(audits("export.expire"), 1u);

  // 다시 시작하면 끝나지 않은 작업은 failed(server_restarted).
  const std::string c = runner().create(p, body(t0, t0 + 60 * kSec));
  runner_.reset();
  EXPECT_EQ((*runner().get(p, c))["state"], "failed");
  EXPECT_EQ((*runner().get(p, c))["error"], "server_restarted");
}
