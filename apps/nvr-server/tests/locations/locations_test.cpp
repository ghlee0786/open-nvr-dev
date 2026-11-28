#include <gtest/gtest.h>

#include <fstream>

#include "db/database.h"
#include "locations/recording_locations.h"
#include "nvrstore/recindex.h"
#include "support/test_support.h"

using nlohmann::json;
using nvr::server::db::Database;
namespace loc = nvr::server::locations;

namespace {

// H4-2(PRD R7.5 녹화 위치 표): 행은 실제로 녹화된 구간. 노드가 올린 span 을 Active 가 기록한다(to_us null = 녹화 중).
class LocationsTest : public ::testing::Test {
 protected:
  void SetUp() override {
    db_ = Database::open(dir_.path() / "nvr.db");
    index_ = nvr::store::RecIndex::open(dir_.path() / "recindex.db");
  }
  // 녹화 파일 하나 + 세그먼트 하나 → recindex span
  int64_t addSeg(const std::string& cam, int64_t start, int64_t end) {
    nvr::store::FileRow f;
    f.camera_id = cam;
    f.path = cam + std::to_string(start);
    f.start_us = start;
    f.end_us = end;
    f.state = "closed";
    nvr::store::SegmentRow s;
    s.camera_id = cam;
    s.file_id = index_->createFile(f);
    s.start_us = start;
    s.end_us = end;
    s.length = 1;
    s.frames = 1;
    index_->addSegment(s);
    return s.file_id;
  }
  std::vector<json> rows() { return db_->query("SELECT * FROM recording_locations ORDER BY camera_id, from_us"); }

  loc::SpanReporter::Deps deps(bool* active, std::vector<json>* sent, bool* reachable) {
    loc::SpanReporter::Deps d;
    d.index = index_.get();
    d.db = db_.get();
    d.node_id = "node-b";
    d.recording = [this] { return recording_; };
    d.is_active = [active] { return *active; };
    d.epoch = [] { return int64_t{3}; };
    d.send_to_active = [sent, reachable](const json& body) {
      if (!*reachable) return false;
      sent->push_back(body);
      return true;
    };
    d.queue_path = dir_.path() / "spans-queue.json";
    return d;
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<Database> db_;
  std::unique_ptr<nvr::store::RecIndex> index_;
  std::vector<std::pair<std::string, std::string>> recording_;
};

TEST_F(LocationsTest, AcceptReportRecordsRowsFromPeerAndRefusesOffActive) {
  const json body = {{"spans", json::array({{{"camera_id", "c1"}, {"stream", 0}, {"from_us", 1000}, {"to_us", nullptr}, {"reason", "dual"}}})}};
  json out;
  EXPECT_EQ(loc::acceptReport(*db_, "node-b", 7, false, body, &out), 409);  // Active 만 기록한다
  EXPECT_TRUE(rows().empty());
  ASSERT_EQ(loc::acceptReport(*db_, "node-b", 7, true, body, &out), 200) << out.dump();
  ASSERT_EQ(rows().size(), 1u);
  EXPECT_EQ(rows()[0]["node_id"], "node-b");  // 보낸 노드는 본문이 아니라 피어 인증서의 id
  EXPECT_EQ(rows()[0]["epoch"], 7);
  EXPECT_TRUE(rows()[0]["to_us"].is_null());  // 녹화 중
  EXPECT_EQ(rows()[0]["reason"], "dual");
  EXPECT_GT(rows()[0]["reported_us"].get<int64_t>(), 0);
  // 같은 구간이 닫히면 같은 행의 to_us 를 채운다(복제 표 — oplog 에 남는다)
  const int64_t seq = db_->lastSeq();
  json closed = body;
  closed["spans"][0]["to_us"] = 9000;
  ASSERT_EQ(loc::acceptReport(*db_, "node-b", 7, true, closed, &out), 200);
  ASSERT_EQ(rows().size(), 1u);
  EXPECT_EQ(rows()[0]["to_us"], 9000);
  EXPECT_GT(db_->lastSeq(), seq);
  // 틀린 본문 · 모르는 reason 은 400(아무것도 쓰지 않음)
  EXPECT_EQ(loc::acceptReport(*db_, "node-b", 7, true, json{{"spans", "x"}}, &out), 400);
  json bad = body;
  bad["spans"][0]["reason"] = "whatever";
  EXPECT_EQ(loc::acceptReport(*db_, "node-b", 7, true, bad, &out), 400);
  EXPECT_TRUE(std::find(Database::replicatedTables().begin(), Database::replicatedTables().end(), "recording_locations") !=
              Database::replicatedTables().end());
}

TEST_F(LocationsTest, ReporterWritesOpenThenClosedSpanOnActive) {
  bool active = true, reachable = true;
  std::vector<json> sent;
  loc::SpanReporter r(deps(&active, &sent, &reachable));
  recording_ = {{"c1", "active"}};
  const int64_t now = 100'000'000;
  addSeg("c1", now - 6'000'000, now - 1'000'000);  // 끝이 1초 전 — 아직 녹화 중
  r.tick(now);
  ASSERT_EQ(rows().size(), 1u);
  EXPECT_EQ(rows()[0]["node_id"], "node-b");
  EXPECT_EQ(rows()[0]["from_us"], now - 6'000'000);
  EXPECT_TRUE(rows()[0]["to_us"].is_null());
  EXPECT_EQ(rows()[0]["reason"], "active");
  EXPECT_TRUE(sent.empty());  // 자기가 Active 면 보내지 않고 바로 기록
  r.tick(now + 500'000);      // 바뀐 것이 없으면 다시 쓰지 않는다
  const int64_t seq = db_->lastSeq();
  r.tick(now + 600'000);
  EXPECT_EQ(db_->lastSeq(), seq);
  recording_.clear();         // 녹화가 멈췄다 — 끝에서 2초가 지나면 닫힌 구간
  r.tick(now + 3'000'000);
  ASSERT_EQ(rows().size(), 1u);
  EXPECT_EQ(rows()[0]["to_us"], now - 1'000'000);
}

TEST_F(LocationsTest, ReporterQueuesWhileActiveUnreachableAndFlushesAfterRestart) {
  bool active = false, reachable = false;
  std::vector<json> sent;
  const int64_t now = 100'000'000;
  addSeg("c2", now - 4'000'000, now - 500'000);
  recording_ = {{"c2", "dual"}};
  {
    loc::SpanReporter r(deps(&active, &sent, &reachable));
    r.tick(now);
    EXPECT_EQ(r.queued(), 1u);  // Active 에 닿지 않는다(fenced · Active 없음) — 디스크 큐에
    EXPECT_TRUE(std::filesystem::exists(dir_.path() / "spans-queue.json"));
    EXPECT_TRUE(rows().empty());  // Standby 는 표에 직접 쓰지 않는다
  }
  reachable = true;
  loc::SpanReporter again(deps(&active, &sent, &reachable));  // 다시 시동해도 큐가 남아 있다
  EXPECT_EQ(again.queued(), 1u);
  again.tick(now + 100'000);
  EXPECT_EQ(again.queued(), 0u);
  ASSERT_EQ(sent.size(), 1u);
  ASSERT_EQ(sent[0]["spans"].size(), 1u);
  EXPECT_EQ(sent[0]["spans"][0]["camera_id"], "c2");
  EXPECT_EQ(sent[0]["spans"][0]["reason"], "dual");
  EXPECT_TRUE(sent[0]["spans"][0]["to_us"].is_null());
  EXPECT_FALSE(sent[0]["spans"][0].contains("node_id"));  // 노드는 받는 쪽이 피어 인증서로 정한다
}

// t183 5f12 리뷰 M1 ①: 세그먼트는 닫힐 때만 색인된다(기본 4초) — 연속 녹화 중 세그먼트 사이에 span 끝이 2초 넘게 뒤처져도
// 녹화 중인 카메라의 마지막 span 은 열린 행 그대로다(닫힘 ↔ 열림을 오가며 복제 쓰기를 하지 않는다).
TEST_F(LocationsTest, ReporterKeepsRowOpenAcrossFourSecondSegments) {
  bool active = true, reachable = true;
  std::vector<json> sent;
  loc::SpanReporter r(deps(&active, &sent, &reachable));
  recording_ = {{"c1", "active"}};
  const int64_t t = 100'000'000;
  addSeg("c1", t, t + 4'000'000);
  r.tick(t + 4'500'000);
  ASSERT_EQ(rows().size(), 1u);
  const int64_t seq = db_->lastSeq();
  r.tick(t + 7'500'000);  // 다음 세그먼트가 닫히기 전(끝에서 3.5초)
  EXPECT_TRUE(rows()[0]["to_us"].is_null()) << rows()[0].dump();
  addSeg("c1", t + 4'000'000, t + 8'000'000);
  r.tick(t + 8'500'000);
  ASSERT_EQ(rows().size(), 1u);
  EXPECT_TRUE(rows()[0]["to_us"].is_null());
  EXPECT_EQ(db_->lastSeq(), seq);  // 바뀐 것이 없다 — 다시 쓰지 않는다
}

// M1 ②: 보존 정리가 열린 span 의 맨 앞 파일을 지우면 recindex 가 span 시작을 뒤로 옮긴다 — 같은 행을 이어 쓴다(새 열린 행을
// 만들지 않고, 옛 행을 「녹화 중」 으로 버려 두지 않는다).
TEST_F(LocationsTest, ReporterKeepsSameRowWhenRetentionMovesSpanStart) {
  bool active = true, reachable = true;
  std::vector<json> sent;
  loc::SpanReporter r(deps(&active, &sent, &reachable));
  recording_ = {{"c1", "active"}};
  const int64_t t = 100'000'000;
  const int64_t first = addSeg("c1", t, t + 4'000'000);
  addSeg("c1", t + 4'000'000, t + 8'000'000);
  r.tick(t + 8'500'000);
  ASSERT_EQ(rows().size(), 1u);
  index_->deleteFile(first);  // 맨 앞 파일 보존 정리 → span [t+4, t+8]
  ASSERT_EQ(index_->spans("c1", 0, 0, t + 9'000'000).front().start_us, t + 4'000'000);
  addSeg("c1", t + 8'000'000, t + 12'000'000);
  r.tick(t + 12'500'000);
  ASSERT_EQ(rows().size(), 1u) << json(rows()).dump();
  EXPECT_EQ(rows()[0]["from_us"], t);
  EXPECT_TRUE(rows()[0]["to_us"].is_null());
  // 녹화가 멈추면 그 행이 마지막 끝으로 닫힌다
  recording_.clear();
  r.tick(t + 13'000'000);
  ASSERT_EQ(rows().size(), 1u);
  EXPECT_EQ(rows()[0]["to_us"], t + 12'000'000);
}

// M1 ③(노드 쪽): 열린 행을 보낸 뒤 노드가 오래(3분) 꺼졌다 돌아오면 그 행을 닫는다 — 열린 행은 디스크에 남겨 다시 시동한 뒤에도
// 안다.
TEST_F(LocationsTest, ReporterClosesOpenRowAfterLongStop) {
  bool active = true, reachable = true;
  std::vector<json> sent;
  const int64_t t = 100'000'000;
  recording_ = {{"c1", "active"}};
  addSeg("c1", t, t + 4'000'000);
  {
    loc::SpanReporter r(deps(&active, &sent, &reachable));
    r.tick(t + 4'500'000);
    ASSERT_EQ(rows().size(), 1u);
    EXPECT_TRUE(rows()[0]["to_us"].is_null());
  }  // 꺼짐
  const int64_t back = t + 184'000'000;
  addSeg("c1", back, back + 4'000'000);  // 돌아와 새로 녹화
  loc::SpanReporter again(deps(&active, &sent, &reachable));
  again.tick(back + 4'500'000);
  ASSERT_EQ(rows().size(), 2u) << json(rows()).dump();
  EXPECT_EQ(rows()[0]["from_us"], t);
  EXPECT_EQ(rows()[0]["to_us"], t + 4'000'000);  // 옛 행은 그 span 의 끝으로 닫힘
  EXPECT_TRUE(rows()[1]["to_us"].is_null());
}

// M1 ③(Active 쪽): 같은 노드 · 카메라의 새 열린 행이 오면 그 앞의 열린 행을 닫는다(노드가 열린 행을 잊었어도). 하트비트가 끊긴
// 노드(cluster 의 role unknown)의 열린 행은 Active 가 마지막으로 녹화를 알린 때(reported_us)로 닫는다 — 노드는 열린 행을 1분마다
// 다시 알려 reported_us 를 새로 한다.
TEST_F(LocationsTest, ActiveClosesStaleOpenRows) {
  json out;
  const auto open = [](int64_t from) {
    return json{{"spans", json::array({{{"camera_id", "c1"}, {"stream", 0}, {"from_us", from}, {"to_us", nullptr}, {"reason", "dual"}}})}};
  };
  ASSERT_EQ(loc::acceptReport(*db_, "node-b", 7, true, open(1000), &out), 200);
  ASSERT_EQ(loc::acceptReport(*db_, "node-b", 7, true, open(5000), &out), 200);
  ASSERT_EQ(rows().size(), 2u);
  EXPECT_EQ(rows()[0]["to_us"], 5000);  // 앞 열린 행은 새 행의 시작으로
  EXPECT_TRUE(rows()[1]["to_us"].is_null());
  ASSERT_EQ(loc::acceptReport(*db_, "node-c", 7, true, open(3000), &out), 200);  // 다른 노드는 건드리지 않는다
  EXPECT_TRUE(rows()[1]["to_us"].is_null());

  EXPECT_EQ(loc::closeOpenRows(*db_, "node-b"), 1);
  for (const auto& r : rows())
    if (r["node_id"] == "node-b" && r["from_us"] == 5000) EXPECT_EQ(r["to_us"], r["reported_us"]);
    else if (r["node_id"] == "node-c") EXPECT_TRUE(r["to_us"].is_null());
  EXPECT_EQ(loc::closeOpenRows(*db_, "node-b"), 0);  // 닫을 것이 없다
}

// 녹화 중인 열린 행은 1분마다 다시 알린다(Active 의 reported_us — 하트비트가 끊긴 노드의 행을 닫을 때 쓴다)
TEST_F(LocationsTest, ReporterRefreshesOpenRowEveryMinute) {
  bool active = false, reachable = true;
  std::vector<json> sent;
  loc::SpanReporter r(deps(&active, &sent, &reachable));
  recording_ = {{"c1", "dual"}};
  const int64_t t = 100'000'000;
  addSeg("c1", t, t + 4'000'000);
  r.tick(t + 4'500'000);
  ASSERT_EQ(sent.size(), 1u);
  for (int64_t k = 1; k <= 15; ++k) {  // 4초 세그먼트로 1분 남짓 이어 녹화
    addSeg("c1", t + 4'000'000 * k, t + 4'000'000 * (k + 1));
    r.tick(t + 4'000'000 * (k + 1) + 500'000);
  }
  ASSERT_EQ(sent.size(), 2u);  // 1분이 지나 한 번 다시
  EXPECT_EQ(sent[1]["spans"][0]["from_us"], t);
  EXPECT_TRUE(sent[1]["spans"][0]["to_us"].is_null());
}

}  // namespace
