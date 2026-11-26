// 자주 바뀌는 카메라 값은 복제하지 않는다(PRD R7.4 · U-019 H2 C3): time_offset_ms · probe_state · probed_us 는 노드 로컬
// (camera_runtime) — oplog · 스냅숏에 싣지 않고 이 열만 바뀌면 항목을 남기지 않는다. rtsp_cache 는 값이 바뀔 때만 ·
// 카메라마다 1분에 1건까지 남긴다.
#include <gtest/gtest.h>

#include "db/database.h"
#include "support/test_support.h"

using namespace nvr::server::db;
using nlohmann::json;

namespace {

class CameraRuntimeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    db_ = Database::open(dir_.path() / "nvr.db");
    db_->setClock([this] { return now_; });
  }
  void camera(Database& d, const std::string& id) { d.upsert("cameras", {{"id", id}, {"name", id}, {"host", "10.0.0.1"}}); }
  int64_t entries() { return db_->lastSeq(); }
  nvr::test::TempDir dir_;
  std::unique_ptr<Database> db_;
  int64_t now_ = 1'000'000'000'000;
};

}  // namespace

TEST_F(CameraRuntimeTest, LocalColumnsStayOutOfOplog) {
  camera(*db_, "c1");
  const int64_t n = entries();
  db_->upsert("cameras", {{"id", "c1"}, {"time_offset_ms", 30}, {"probe_state", "ok"}, {"probed_us", 5}});
  EXPECT_EQ(entries(), n);  // 노드 로컬 열만 바뀜 — 항목 없음
  EXPECT_EQ(db_->query("SELECT time_offset_ms FROM cameras WHERE id='c1'")[0]["time_offset_ms"], 30);
  const auto rt = db_->query("SELECT * FROM camera_runtime WHERE camera_id='c1'");
  ASSERT_EQ(rt.size(), 1u);
  EXPECT_EQ(rt[0]["time_offset_ms"], 30);
  EXPECT_EQ(rt[0]["probe_state"], "ok");

  db_->upsert("cameras", {{"id", "c1"}, {"name", "본관"}, {"time_offset_ms", 40}});
  ASSERT_EQ(entries(), n + 1);
  const auto e = db_->oplogAfter(n, 1).at(0);
  EXPECT_EQ(e.row["name"], "본관");
  for (const char* c : {"time_offset_ms", "probe_state", "probed_us"}) EXPECT_FALSE(e.row.contains(c)) << c;
  EXPECT_EQ(db_->query("SELECT time_offset_ms FROM camera_runtime WHERE camera_id='c1'")[0]["time_offset_ms"], 40);
}

TEST_F(CameraRuntimeTest, SnapshotKeepsMyLocalColumns) {
  camera(*db_, "c1");
  db_->upsert("cameras", {{"id", "c1"}, {"time_offset_ms", 10}});
  // 다른 노드(B) — 같은 카메라를 자기 시계로 99 로 쟀다
  auto b = Database::open(dir_.path() / "b.db");
  camera(*b, "c1");
  b->upsert("cameras", {{"id", "c1"}, {"name", "B 이름"}, {"time_offset_ms", 99}});
  const json snap = b->snapshot();
  for (const auto& row : snap["tables"]["cameras"]) EXPECT_FALSE(row.contains("time_offset_ms")) << row.dump();
  db_->loadSnapshot(snap);
  const auto r = db_->query("SELECT name, time_offset_ms FROM cameras WHERE id='c1'");
  ASSERT_EQ(r.size(), 1u);
  EXPECT_EQ(r[0]["name"], "B 이름");      // 설정은 받는다
  EXPECT_EQ(r[0]["time_offset_ms"], 10);  // 내 로컬 값은 그대로
}

TEST_F(CameraRuntimeTest, RtspCacheOnlyWhenChangedAndAtMostOncePerMinute) {
  camera(*db_, "c1");
  camera(*db_, "c2");
  int64_t n = entries();
  db_->upsert("cameras", {{"id", "c1"}, {"rtsp_cache", json{{"record", {{"sdp", "v=0 a"}}}}.dump()}});
  EXPECT_EQ(entries(), ++n);  // 첫 값
  db_->upsert("cameras", {{"id", "c1"}, {"rtsp_cache", json{{"record", {{"sdp", "v=0 a"}}}}.dump()}});
  EXPECT_EQ(entries(), n);  // 같은 값
  now_ += 30'000'000;
  db_->upsert("cameras", {{"id", "c1"}, {"rtsp_cache", json{{"record", {{"sdp", "v=0 b"}}}}.dump()}});
  EXPECT_EQ(entries(), n);  // 바뀌었지만 1분 안 — 남기지 않음(행은 바뀜)
  EXPECT_NE(db_->query("SELECT rtsp_cache FROM cameras WHERE id='c1'")[0]["rtsp_cache"].get<std::string>().find("v=0 b"),
            std::string::npos);
  db_->upsert("cameras", {{"id", "c2"}, {"rtsp_cache", json{{"record", {{"sdp", "v=0 c"}}}}.dump()}});
  EXPECT_EQ(entries(), ++n);  // 다른 카메라는 따로 센다
  now_ += 31'000'000;
  db_->upsert("cameras", {{"id", "c1"}, {"rtsp_cache", json{{"record", {{"sdp", "v=0 d"}}}}.dump()}});
  EXPECT_EQ(entries(), ++n);  // 1분 지남
  // SDP 지움(invalidateSdp — 카메라가 SDP 를 바꿈)은 1분 안이어도 바로 남긴다 — 전환 뒤 새 노드가 옛 SDP 로 빠른 시작을
  // 시도하지 않게(리뷰2 MINOR 1)
  now_ += 1'000'000;
  db_->upsert("cameras", {{"id", "c1"}, {"rtsp_cache", json{{"record", json::object()}}.dump()}});
  EXPECT_EQ(entries(), ++n);
  // rtsp_cache 와 다른 설정이 함께 바뀌면 언제나 남긴다
  db_->upsert("cameras", {{"id", "c1"}, {"name", "새 이름"}, {"rtsp_cache", json{{"record", {{"sdp", "v=0 e"}}}}.dump()}});
  EXPECT_EQ(entries(), ++n);
}
