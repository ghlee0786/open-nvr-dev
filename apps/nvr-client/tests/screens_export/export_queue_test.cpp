// 내보내기 대기열 — 가짜 exports 서버(listen(0))로 작업 생성 → 상태 따라가기 → 파일 받기 · SHA-256 확인, 실패 · 다시 시도,
// 무결성 불일치, 이어받기(Range · If-Range), 일시정지 · 재개, 취소(DELETE), 노드 전환 확인을 본다.
// 모든 진행 · 완료 · 실패는 신호 · 조건 대기로 확인하고 상한은 넉넉히 둔다(부하에서 흔들리지 않게).
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <gtest/gtest.h>

#include "fake_exports.h"
#include "net/rest_client.h"
#include "screens/export/export_queue.h"
#include "support/qt_test_util.h"

using namespace nvr::client;
using namespace nvr::client::screens::exporting;
using nvr::client::test::FakeExports;
using nvr::client::test::waitUntil;
using Phase = ExportTask::Phase;

namespace {

constexpr int kWait = 30000;

class ExportQueueTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ASSERT_TRUE(fx_.start());
    ASSERT_TRUE(dir_.isValid());
    rest_.setBaseUrl(fx_.http.url());
    rest_.setToken(QStringLiteral("tok"));
    queue_.setPollMs(20);
  }

  ExportRequest request() const {
    ExportRequest r;
    r.cameras = {QStringLiteral("cam1")};
    r.from_us = 1'000'000;
    r.to_us = 301'000'000;
    r.reason = QStringLiteral("시험");
    return r;
  }

  // 작업을 만들고 서버가 id 를 줄 때까지 기다린다
  ExportTask* add() {
    ExportTask* t = queue_.add(request(), dir_.path());
    EXPECT_TRUE(waitUntil([&] { return !t->job().id.isEmpty() || t->phase() == Phase::Failed; }, kWait));
    return t;
  }

  QString saved(int n = 0) const { return QDir(dir_.path()).filePath(QStringLiteral("cam1_20261023_140000-140500_%1.mp4").arg(n)); }

  FakeExports fx_;
  QTemporaryDir dir_;
  net::RestClient rest_;
  ExportQueue queue_{&rest_};
};

}  // namespace

TEST_F(ExportQueueTest, CreatesPollsDownloadsAndVerifies) {
  ExportTask* t = add();
  ASSERT_EQ(t->job().id, QStringLiteral("ex1"));
  ASSERT_EQ(fx_.created.size(), 1);
  EXPECT_EQ(fx_.created[0]["reason"], "시험");
  EXPECT_EQ(queue_.activeCount(), 1);
  fx_.setState(QStringLiteral("ex1"), "preparing", 0.4);
  ASSERT_TRUE(waitUntil([&] { return t->job().state == QLatin1String("preparing"); }, kWait));
  EXPECT_EQ(t->label(), QStringLiteral("◔ 준비 40%"));
  fx_.makeReady(QStringLiteral("ex1"), 2);
  QSignalSpy changed(t, &ExportTask::changed);
  ASSERT_TRUE(waitUntil([&] { return t->finished(); }, kWait)) << t->label().toStdString();
  EXPECT_EQ(t->phase(), Phase::Done) << t->error().toStdString();
  EXPECT_EQ(t->label(), QStringLiteral("✓ 검증 완료(SHA-256)"));
  EXPECT_EQ(t->verifiedFiles(), 2);
  EXPECT_EQ(t->receivedBytes(), t->totalBytes());
  ASSERT_EQ(t->savedPaths().size(), 2);
  for (const QString& p : t->savedPaths()) {
    QFile f(p);
    ASSERT_TRUE(f.open(QIODevice::ReadOnly)) << p.toStdString();
    EXPECT_EQ(f.readAll(), fx_.file);
    EXPECT_FALSE(QFile::exists(p + QStringLiteral(".part")));
  }
  EXPECT_GT(changed.count(), 0);
  EXPECT_EQ(queue_.activeCount(), 0);
  // 파일 받기마다 토큰을 싣는다
  for (const auto& r : fx_.fileRequests()) EXPECT_EQ(r.header("authorization"), QByteArray("Bearer tok"));
}

TEST_F(ExportQueueTest, ServerFailureThenRetrySendsAgain) {
  ExportTask* t = add();
  fx_.jobs[QStringLiteral("ex1")]["error"] = {{"code", "mask_failed"}, {"message", "가림 적용 실패 — 원본은 내보내지 않았습니다"}};
  fx_.setState(QStringLiteral("ex1"), "failed");
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Failed; }, kWait));
  EXPECT_TRUE(t->error().contains(QStringLiteral("가림 적용 실패"))) << t->error().toStdString();
  EXPECT_EQ(t->label(), QStringLiteral("✕ 실패"));
  t->retry();
  ASSERT_TRUE(waitUntil([&] { return t->job().id == QLatin1String("ex2"); }, kWait));
  EXPECT_EQ(fx_.created.size(), 2);
  EXPECT_EQ(fx_.created[1], fx_.created[0]);  // 같은 요청을 다시 보낸다
  fx_.makeReady(QStringLiteral("ex2"));
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Done; }, kWait)) << t->error().toStdString();
}

TEST_F(ExportQueueTest, CreateRejectedShowsReason) {
  fx_.create_status = 404;
  ExportTask* t = queue_.add(request(), dir_.path());
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Failed; }, kWait));
  EXPECT_TRUE(t->error().startsWith(QStringLiteral("서버 준비 중"))) << t->error().toStdString();
  fx_.create_status = 403;
  t->retry();
  ASSERT_TRUE(waitUntil([&] { return fx_.created.size() == 2 && t->phase() == Phase::Failed; }, kWait));
  EXPECT_EQ(t->error(), QStringLiteral("권한: EXPORT 필요"));
}

TEST_F(ExportQueueTest, IntegrityMismatchFailsAndLeavesNoFile) {
  fx_.corrupt = true;
  ExportTask* t = add();
  fx_.makeReady(QStringLiteral("ex1"));
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Failed; }, kWait));
  EXPECT_TRUE(t->error().startsWith(QStringLiteral("무결성 불일치"))) << t->error().toStdString();
  EXPECT_FALSE(QFile::exists(saved()));
  EXPECT_FALSE(QFile::exists(saved() + QStringLiteral(".part")));
}

TEST_F(ExportQueueTest, ResumesPartialFileWithRange) {
  // 앞서 끊긴 받기 — .part 에 앞 1000 바이트가 있다
  {
    QFile part(saved() + QStringLiteral(".part"));
    ASSERT_TRUE(part.open(QIODevice::WriteOnly));
    part.write(fx_.file.left(1000));
  }
  ExportTask* t = add();
  fx_.makeReady(QStringLiteral("ex1"));
  ASSERT_TRUE(waitUntil([&] { return t->finished(); }, kWait));
  EXPECT_EQ(t->phase(), Phase::Done) << t->error().toStdString();
  const auto reqs = fx_.fileRequests();
  ASSERT_EQ(reqs.size(), 1);
  EXPECT_EQ(reqs[0].header("range"), QByteArray("bytes=1000-"));
  EXPECT_EQ(reqs[0].header("if-range"), "\"" + fx_.sha().toLatin1() + "\"");
  QFile f(saved());
  ASSERT_TRUE(f.open(QIODevice::ReadOnly));
  EXPECT_EQ(f.readAll(), fx_.file);
}

TEST_F(ExportQueueTest, PauseHoldsDownloadUntilResume) {
  ExportTask* t = add();
  t->pause();
  EXPECT_EQ(t->phase(), Phase::Paused);
  EXPECT_EQ(t->label(), QStringLiteral("‖ 일시정지"));
  fx_.makeReady(QStringLiteral("ex1"));
  // 멈춘 동안에도 상태는 따라가지만 파일은 받지 않는다
  ASSERT_TRUE(waitUntil([&] { return t->job().state == QLatin1String("ready"); }, kWait));
  EXPECT_TRUE(fx_.fileRequests().isEmpty());
  EXPECT_EQ(t->phase(), Phase::Paused);
  t->resume();
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Done; }, kWait)) << t->error().toStdString();
  EXPECT_EQ(fx_.fileRequests().size(), 1);
}

TEST_F(ExportQueueTest, CancelDeletesServerJob) {
  ExportTask* t = add();
  t->cancel();
  EXPECT_EQ(t->phase(), Phase::Cancelled);
  EXPECT_TRUE(t->finished());
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs[QStringLiteral("ex1")]["state"] == "cancelled"; }, kWait));
  EXPECT_EQ(fx_.http.requests("DELETE", QStringLiteral("/api/v1/exports/ex1")).size(), 1);
  EXPECT_EQ(queue_.activeCount(), 0);
  queue_.remove(t);
  EXPECT_TRUE(queue_.tasks().isEmpty());
}

TEST_F(ExportQueueTest, NodeSwitchWaitsForConfirmThenResumes) {
  ExportTask* t = add();
  fx_.file_delay_ms = 10000;  // 첫 파일 응답을 늦춰 받는 중에 노드가 바뀌게 한다
  fx_.makeReady(QStringLiteral("ex1"));
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Downloading; }, kWait));
  QSignalSpy notice(&queue_, &ExportQueue::switchNoticeChanged);
  queue_.nodeSwitched(QStringLiteral("NODE-B"));
  EXPECT_EQ(notice.count(), 1);
  EXPECT_EQ(queue_.switchedNode(), QStringLiteral("NODE-B"));
  EXPECT_EQ(t->phase(), Phase::NodeSwitch);
  EXPECT_EQ(t->label(), QStringLiteral("⇄ 노드 전환"));
  t->confirmNodeSwitch();
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Done; }, kWait))
      << t->label().toStdString() << " " << t->error().toStdString() << " files=" << fx_.fileRequests().size();
  queue_.clearSwitchNotice();
  EXPECT_TRUE(queue_.switchedNode().isEmpty());
}

TEST_F(ExportQueueTest, NodeSwitchRequeueAsksOnlyNewNodeRangesAndDropsUnfinishedJob) {
  // 남은 구간의 뒤 1/3 은 다른 노드에만 있다(estimate other_node) — 확인하면 앞 2/3 만 새로 요청하고 만들던 옛 작업은 DELETE
  using nlohmann::json;
  fx_.http.route("POST", "/api/v1/exports/estimate", [](const FakeExports::Request& req) {
    const json b = req.json();
    const qint64 from = b.value("from_us", qint64(0)), to = b.value("to_us", qint64(0));
    const qint64 mid = from + (to - from) * 2 / 3;
    json out = json::array();
    for (const json& c : b.value("cameras", json::array()))
      out.push_back({{"camera", c}, {"recorded_us", to - from}, {"bytes", 1024}, {"files", 1}, {"gaps", json::array()},
                     {"forbidden", json::array()}, {"other_node", json::array({json::array({mid, to})})}});
    return FakeExports::Response::json(200, {{"cameras", out}});
  });
  ExportTask* t = add();
  fx_.file_delay_ms = 10000;
  fx_.makeReady(QStringLiteral("ex1"), 1, "preparing");  // 서버는 아직 만드는 중, 첫 파일만 준비됨
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Downloading; }, kWait));
  queue_.nodeSwitched(QStringLiteral("NODE-B"));
  ASSERT_TRUE(waitUntil([&] { return !t->recalcBusy() && t->recalc().size() == 2; }, kWait));
  const qint64 mid = t->recalc()[0].range.second;
  t->confirmNodeSwitch();
  ASSERT_TRUE(waitUntil([&] { return fx_.created.size() == 2; }, kWait));
  EXPECT_EQ(fx_.created[1]["from_us"], request().from_us);
  EXPECT_EQ(fx_.created[1]["to_us"], mid);
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs[QStringLiteral("ex1")]["state"] == "cancelled"; }, kWait));
  EXPECT_FALSE(QFile::exists(saved() + QStringLiteral(".part")));  // 받다 만 조각은 새 작업과 섞이지 않게 지움
  EXPECT_TRUE(t->requeued());
  ASSERT_EQ(t->leftOut().size(), 1);
  EXPECT_EQ(t->leftOut()[0].second, request().to_us);
  fx_.makeReady(QStringLiteral("ex2"));
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Done; }, kWait)) << t->error().toStdString();
  EXPECT_EQ(t->job().id, QStringLiteral("ex2"));
  EXPECT_TRUE(QFile::exists(saved()));
}

TEST_F(ExportQueueTest, ApprovalFlowMarksTask) {
  fx_.initial_state = QStringLiteral("awaiting_approval");
  ExportTask* t = add();
  ASSERT_TRUE(waitUntil([&] { return t->approval(); }, kWait));
  EXPECT_EQ(t->label(), QStringLiteral("◔ 결재 대기"));
  fx_.makeReady(QStringLiteral("ex1"));
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Done; }, kWait)) << t->error().toStdString();
  EXPECT_TRUE(t->approval());
}
