// 녹화 다운로드(S23) 화면 — 가짜 exports 서버(listen(0))로 카메라 트리(지역 · 권한 없음 ⊘ 비활성 · 검색), 빠른 선택(어제 ·
// 자정 넘김), 7일 상한 · 서브 화질 제한 · 사유, 옵션의 재인코딩 표시, 대기열(시작 → 받기 → ✓ 검증, 일시정지 · 재개, 실패 →
// 다시 시도, 노드 전환 알림 · 확인), 카메라 목록 실패의 [다시 시도]를 본다. 진행은 모두 조건 대기(상한 넉넉히).
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include <gtest/gtest.h>

#include <memory>

#include "fake_exports.h"
#include "net/rest_client.h"
#include "screens/export/download_page.h"
#include "screens/export/export_queue.h"
#include "screens/export/export_widgets.h"
#include <QSignalSpy>
#include "support/qt_test_util.h"
#include "ui/kit/screen_state.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::exporting;
using nvr::client::test::FakeExports;
using nvr::client::test::waitUntil;
using nlohmann::json;
using SState = ui::kit::ScreenState::State;
using Phase = ExportTask::Phase;

namespace {

constexpr int kWait = 30000;
const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));
// 지금 = 2026-10-23 14:32 KST
const qint64 kNow = QDateTime(QDate(2026, 10, 23), QTime(14, 32), kSeoul).toMSecsSinceEpoch() * 1000;
qint64 at(int day, int h, int m = 0) { return QDateTime(QDate(2026, 10, day), QTime(h, m), kSeoul).toMSecsSinceEpoch() * 1000; }

class DownloadPageTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    fx_.regions = json::array({{{"id", "r1"}, {"parent_id", ""}, {"name", "본관동"}}, {{"id", "r2"}, {"parent_id", ""}, {"name", "주차장"}}});
    fx_.cameras = json::array({{{"id", "cam1"}, {"name", "정문 PTZ-01"}, {"region_id", "r1"}, {"effective_perms", 1023}},
                               {{"id", "cam2"}, {"name", "BulletCam1"}, {"region_id", "r1"}, {"effective_perms", 3}},
                               {{"id", "cam6"}, {"name", "주차 BulletCam6"}, {"region_id", "r2"}, {"effective_perms", 1023},
                                {"recording", {{"dual_record", true}}}}});
    ASSERT_TRUE(fx_.start());
    ASSERT_TRUE(dir_.isValid());
    rest_.setBaseUrl(fx_.http.url());
    queue_.setPollMs(20);
  }

  std::unique_ptr<DownloadPage> make() {
    DownloadPage::Deps d;
    d.rest = &rest_;
    d.queue = &queue_;
    d.zone = kSeoul;
    d.now = [] { return kNow; };
    d.folder = dir_.path();
    d.estimate_debounce_ms = 0;
    auto page = std::make_unique<DownloadPage>(std::move(d));
    page->resize(1380, 820);
    return page;
  }

  void openReady(DownloadPage* page, const QStringList& cams) {
    page->open(openArgsFromVariant({{QStringLiteral("cameras"), cams}}));
    ASSERT_TRUE(waitUntil([&] { return page->state()->state() == SState::Ready; }, kWait));
    ASSERT_TRUE(waitUntil([&] { return page->cameraState()->state() == SState::Ready && page->picked() == cams; }, kWait));
  }

  template <typename T>
  static T* child(QWidget* w, const QString& name) {
    T* c = w->findChild<T*>(name);
    EXPECT_NE(c, nullptr) << name.toStdString();
    return c;
  }

  QTreeWidgetItem* item(DownloadPage* page, const QString& id) {
    QTreeWidget* t = page->tree();
    for (int i = 0; i < t->topLevelItemCount(); ++i)
      for (int k = 0; k < t->topLevelItem(i)->childCount(); ++k)
        if (t->topLevelItem(i)->child(k)->data(0, Qt::UserRole).toString() == id) return t->topLevelItem(i)->child(k);
    return nullptr;
  }

  FakeExports fx_;
  QTemporaryDir dir_;
  net::RestClient rest_;
  ExportQueue queue_{&rest_};
};

}  // namespace

TEST_F(DownloadPageTest, CameraTreeGroupsByRegionAndDisablesNoExport) {
  auto page = make();
  EXPECT_EQ(page->objectName(), QStringLiteral("S23"));
  openReady(page.get(), {QStringLiteral("cam1")});
  QTreeWidget* tree = page->tree();
  ASSERT_EQ(tree->topLevelItemCount(), 2);
  EXPECT_TRUE(tree->topLevelItem(0)->text(0).startsWith(QStringLiteral("본관동")));
  // 본관동은 1대만 골랐다 → "일부"
  EXPECT_EQ(tree->topLevelItem(0)->checkState(0), Qt::PartiallyChecked);
  QTreeWidgetItem* denied = item(page.get(), QStringLiteral("cam2"));
  ASSERT_NE(denied, nullptr);
  EXPECT_FALSE(denied->flags() & Qt::ItemIsEnabled);
  EXPECT_TRUE(denied->text(0).contains(QStringLiteral("권한 없음")));
  EXPECT_FALSE(denied->icon(0).isNull());  // 기호 대신 lock 아이콘
  EXPECT_TRUE(tree->topLevelItem(0)->text(0).contains(QStringLiteral("일부")));
  EXPECT_EQ(denied->toolTip(0), QStringLiteral("권한: EXPORT 필요"));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S23-01-count"))->text(), QStringLiteral("1대"));
  // 지역을 체크하면 권한 있는 카메라만 들어간다
  tree->topLevelItem(1)->setCheckState(0, Qt::Checked);
  EXPECT_EQ(page->picked(), (QStringList{QStringLiteral("cam1"), QStringLiteral("cam6")}));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S23-01-count"))->text(), QStringLiteral("2대"));
  EXPECT_FALSE(tree->topLevelItem(1)->text(0).contains(QStringLiteral("일부")));
  // 검색
  child<QLineEdit>(page.get(), QStringLiteral("S23-01-search"))->setText(QStringLiteral("주차"));
  EXPECT_TRUE(tree->topLevelItem(0)->isHidden());
  EXPECT_FALSE(tree->topLevelItem(1)->isHidden());
}

TEST_F(DownloadPageTest, QuickRangesSpanLimitAndOptions) {
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1"), QStringLiteral("cam6")});
  // 기본 = 최근 1시간
  EXPECT_EQ(page->draft().from_us, kNow - 3600LL * 1'000'000);
  EXPECT_EQ(page->draft().to_us, kNow);
  page->applyQuick(DownloadPage::Quick::Yesterday);
  EXPECT_EQ(page->draft().from_us, at(22, 0));
  EXPECT_EQ(page->draft().to_us, at(23, 0));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S23-02-dur"))->text(), QStringLiteral("1일 · 자정 넘김"));
  // 야간 22:00 ~ 06:00 직접 입력
  setEditUs(child<QDateTimeEdit>(page.get(), QStringLiteral("S23-02-from")), at(21, 22), kSeoul);
  setEditUs(child<QDateTimeEdit>(page.get(), QStringLiteral("S23-02-to")), at(22, 6), kSeoul);
  EXPECT_TRUE(child<QToolButton>(page.get(), QStringLiteral("S23-02-custom"))->isChecked());
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S23-02-dur"))->text(), QStringLiteral("8시간 · 자정 넘김"));
  ASSERT_TRUE(waitUntil([&] { return page->estimateView()->status() == EstimateView::Status::Ready; }, kWait));
  const json est = fx_.http.requests("POST", QStringLiteral("/api/v1/exports/estimate")).last().json();
  EXPECT_EQ(est["from_us"], at(21, 22));
  EXPECT_EQ(est["cameras"], json::array({"cam1", "cam6"}));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S23-07-estimate"))->text().startsWith(QStringLiteral("예상 ")));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S23-05-name"))->text(), QStringLiteral("정문PTZ-01_20261021_220000-230000.mp4"));

  auto* start = child<QPushButton>(page.get(), QStringLiteral("S23-07-start"));
  EXPECT_FALSE(start->isEnabled());  // 사유 없음
  EXPECT_TRUE(page->problem().contains(QStringLiteral("사유")));
  child<QLineEdit>(page.get(), QStringLiteral("S23-07-reason"))->setText(QStringLiteral("야간 외곽 침입 확인"));
  EXPECT_TRUE(start->isEnabled()) << page->problem().toStdString();

  // 8일 → 막음
  setEditUs(child<QDateTimeEdit>(page.get(), QStringLiteral("S23-02-from")), at(14, 0), kSeoul);
  EXPECT_FALSE(start->isEnabled());
  EXPECT_TRUE(page->problem().contains(QStringLiteral("7일")));
  page->applyQuick(DownloadPage::Quick::LastHour);
  EXPECT_TRUE(start->isEnabled());

  // 서브 화질은 이중 스트림 카메라만(cam1 은 아님)
  auto* stream = child<QComboBox>(page.get(), QStringLiteral("S23-04-stream"));
  stream->setCurrentIndex(1);
  EXPECT_FALSE(start->isEnabled());
  EXPECT_TRUE(page->problem().contains(QStringLiteral("이중 스트림")));
  page->setPicked({QStringLiteral("cam6")});
  EXPECT_TRUE(start->isEnabled()) << page->problem().toStdString();
  stream->setCurrentIndex(0);

  // 옵션 — 워터마크 · 가림 = 재인코딩, 원본이면 끔
  auto* path = child<NoticeBox>(page.get(), QStringLiteral("S23-06-path"));
  EXPECT_EQ(path->head(), QStringLiteral("✓ 리먹스 · 재인코딩 없음"));
  child<QToolButton>(page.get(), QStringLiteral("S23-06-wm"))->click();  // o.toggle
  EXPECT_EQ(path->head(), QStringLiteral("▲ 재인코딩 필요"));
  EXPECT_EQ(path->tone(), QStringLiteral("warn"));
  child<QToolButton>(page.get(), QStringLiteral("S23-06-wm"))->click();
  child<QToolButton>(page.get(), QStringLiteral("S23-06-mask"))->click();
  EXPECT_EQ(path->head(), QStringLiteral("▲ 재인코딩 필요"));
  EXPECT_TRUE(page->draft().mask);
  child<QToolButton>(page.get(), QStringLiteral("S23-04-nvb"))->click();  // f.pick 원본 — 워터마크 · 가림은 비활성 + 툴팁
  EXPECT_FALSE(child<QToolButton>(page.get(), QStringLiteral("S23-06-wm"))->isEnabled());
  EXPECT_EQ(child<QToolButton>(page.get(), QStringLiteral("S23-06-wm"))->toolTip(), QStringLiteral("원본 형식에는 넣을 수 없습니다"));
  EXPECT_EQ(path->head(), QStringLiteral("원본 묶음"));
  EXPECT_TRUE(child<QLineEdit>(page.get(), QStringLiteral("S23-04-password"))->isVisibleTo(page.get()));
  EXPECT_TRUE(page->problem().contains(QStringLiteral("비밀번호")));
  child<QLineEdit>(page.get(), QStringLiteral("S23-04-password"))->setText(QStringLiteral("Evidence-2026"));
  const json body = requestBody(page->draft());
  EXPECT_EQ(body["origin"], "download");
  EXPECT_EQ(body["format"], "nvb_player");
  EXPECT_EQ(body["watermark"], "none");
  EXPECT_EQ(body["subtitles"], false);
  EXPECT_EQ(body["split"]["minutes"], 60);
  EXPECT_EQ(body["split"]["max_bytes"], 4LL << 30);
}

TEST_F(DownloadPageTest, QueueDownloadsPausesFailsAndRetries) {
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S23-08-empty"))->isVisibleTo(page.get()));
  child<QLineEdit>(page.get(), QStringLiteral("S23-07-reason"))->setText(QStringLiteral("민원 확인"));
  auto* start = child<QPushButton>(page.get(), QStringLiteral("S23-07-start"));
  ASSERT_TRUE(start->isEnabled()) << page->problem().toStdString();
  start->click();
  ASSERT_TRUE(waitUntil([&] { return page->findChild<QWidget*>(QStringLiteral("S23-08-job-0")) != nullptr; }, kWait));
  EXPECT_FALSE(child<QLabel>(page.get(), QStringLiteral("S23-08-empty"))->isVisibleTo(page.get()));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S23-08-count"))->text(), QStringLiteral("1"));
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs.contains(QStringLiteral("ex1")); }, kWait));
  EXPECT_EQ(fx_.created[0]["origin"], "download");

  // 일시정지 → 서버가 준비해도 받지 않음 → 재개
  auto* pause = child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-pause"));
  pause->click();
  EXPECT_EQ(pause->text(), QStringLiteral("계속"));
  EXPECT_EQ(child<StatusLabel>(page.get(), QStringLiteral("S23-08-job-0-state"))->text(), QStringLiteral("‖ 일시정지"));
  fx_.setState(QStringLiteral("ex1"), "preparing", 0.5);
  ASSERT_TRUE(waitUntil([&] { return queue_.tasks().first()->job().progress == 0.5; }, kWait));
  auto* bar = child<DualProgress>(page.get(), QStringLiteral("S23-08-job-0-bar"));
  EXPECT_DOUBLE_EQ(bar->server(), 0.5);  // 옅은 막대 = 서버 준비
  EXPECT_DOUBLE_EQ(bar->received(), 0.0);
  pause->click();
  fx_.makeReady(QStringLiteral("ex1"));
  auto* state = child<StatusLabel>(page.get(), QStringLiteral("S23-08-job-0-state"));
  ASSERT_TRUE(waitUntil([&] { return state->text() == QStringLiteral("✓ 검증 완료(SHA-256)"); }, kWait)) << state->text().toStdString();
  EXPECT_DOUBLE_EQ(bar->received(), 1.0);
  EXPECT_TRUE(QFile::exists(QDir(dir_.path()).filePath(QStringLiteral("cam1_20261023_140000-140500_0.mp4"))));
  EXPECT_TRUE(child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-folder"))->isVisibleTo(page.get()));
  EXPECT_TRUE(child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-ledger"))->isVisibleTo(page.get()));

  // 두 번째 작업 — 받기 실패(무결성) → 다시 시도
  fx_.corrupt = true;
  start->click();
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs.contains(QStringLiteral("ex2")); }, kWait));
  fx_.makeReady(QStringLiteral("ex2"));
  // 새 작업이 맨 위(job-0)
  ASSERT_TRUE(waitUntil([&] {
    auto* st = page->findChild<StatusLabel*>(QStringLiteral("S23-08-job-0-state"));
    return st && st->text() == QStringLiteral("✕ 실패");
  }, kWait));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S23-08-job-0-detail"))->text().startsWith(QStringLiteral("무결성 불일치")));
  fx_.corrupt = false;
  fx_.makeReady(QStringLiteral("ex2"));
  child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-retry"))->click();
  ASSERT_TRUE(waitUntil([&] { return queue_.tasks().first()->phase() == Phase::Done; }, kWait))
      << queue_.tasks().first()->error().toStdString();
  EXPECT_EQ(fx_.created.size(), 2);  // 서버 작업은 그대로 두고 받기만 다시
}

TEST_F(DownloadPageTest, NodeSwitchShowsBannerAndWaitsForConfirm) {
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  child<QLineEdit>(page.get(), QStringLiteral("S23-07-reason"))->setText(QStringLiteral("민원 확인"));
  fx_.file_delay_ms = 10000;  // 첫 파일 응답을 늦춰 받는 중에 노드가 바뀌게 한다
  page->start();
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs.contains(QStringLiteral("ex1")); }, kWait));
  fx_.makeReady(QStringLiteral("ex1"));
  ASSERT_TRUE(waitUntil([&] { return queue_.tasks().first()->phase() == Phase::Downloading; }, kWait));
  queue_.nodeSwitched(QStringLiteral("NODE-B"));
  auto* banner = child<QWidget>(page.get(), QStringLiteral("S23-banner"));
  EXPECT_TRUE(banner->isVisibleTo(page.get()));
  EXPECT_EQ(child<StatusLabel>(page.get(), QStringLiteral("S23-banner-text"))->text(), QStringLiteral("⇄ NODE-B 로 전환됨"));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S23-banner-time"))->text().endsWith(QStringLiteral("자동 재로그인 완료")));
  EXPECT_EQ(child<StatusLabel>(page.get(), QStringLiteral("S23-08-job-0-state"))->text(), QStringLiteral("⇄ 노드 전환"));
  auto* confirm = child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-confirm"));
  EXPECT_TRUE(confirm->isVisibleTo(page.get()));
  // 새 노드에 남은 구간이 다 있으면 그냥 이어받기
  ASSERT_TRUE(waitUntil([&] { return !queue_.tasks().first()->recalcBusy(); }, kWait));
  EXPECT_EQ(confirm->text(), QStringLiteral("확인 · 이어받기"));
  confirm->click();
  ASSERT_TRUE(waitUntil([&] { return queue_.tasks().first()->phase() == Phase::Done; }, kWait));
  // hideBanner
  child<QPushButton>(page.get(), QStringLiteral("S23-banner-close"))->click();
  EXPECT_FALSE(banner->isVisibleTo(page.get()));
}

TEST_F(DownloadPageTest, NodeSwitchRecalcShowsRangesPerNode) {
  // 노드 전환 뒤 남은 구간 중 일부가 다른 노드에만 있다(estimate other_node)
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
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  child<QLineEdit>(page.get(), QStringLiteral("S23-07-reason"))->setText(QStringLiteral("민원 확인"));
  fx_.file_delay_ms = 10000;
  page->start();
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs.contains(QStringLiteral("ex1")); }, kWait));
  fx_.makeReady(QStringLiteral("ex1"));
  ASSERT_TRUE(waitUntil([&] { return queue_.tasks().first()->phase() == Phase::Downloading; }, kWait));
  queue_.nodeSwitched(QStringLiteral("NODE-B"));
  ExportTask* t = queue_.tasks().first();
  ASSERT_TRUE(waitUntil([&] { return !t->recalcBusy() && t->recalc().size() == 2; }, kWait));
  EXPECT_TRUE(t->recalc()[0].on_node);
  EXPECT_FALSE(t->recalc()[1].on_node);
  auto* confirm = child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-confirm"));
  ASSERT_TRUE(waitUntil([&] { return confirm->text() == QStringLiteral("NODE-B 에 있는 구간만 요청"); }, kWait)) << confirm->text().toStdString();
  EXPECT_TRUE(child<QWidget>(page.get(), QStringLiteral("S23-08-job-0-recalc"))->isVisibleTo(page.get()));
  EXPECT_EQ(confirm->property("kind").toString(), QStringLiteral("primary"));

  // 캔버스 node = 'requeued': 새 노드에 있는 구간만 새로 요청 — 구간이 줄고, 상태는 ◔ 준비 쪽, 남은 구간은 따로라고 알린다
  const qint64 from = t->request().from_us, to = t->request().to_us;
  const Range on = t->recalc()[0].range;
  ASSERT_EQ(on.first, from);
  ASSERT_LT(on.second, to);
  confirm->click();
  ASSERT_TRUE(waitUntil([&] { return fx_.created.size() == 2; }, kWait));
  EXPECT_EQ(fx_.created[1]["from_us"], from);
  EXPECT_EQ(fx_.created[1]["to_us"], on.second);
  EXPECT_EQ(fx_.created[1]["cameras"], json::array({"cam1"}));
  EXPECT_EQ(fx_.created[1]["reason"], "민원 확인");
  // 같은 작업을 이어받지 않는다 — 옛 작업은 서버에서 다 만들어졌으므로(ready) 지우지 않고 만료에 맡긴다(만드는 중이면 DELETE)
  EXPECT_TRUE(t->requeued());
  EXPECT_EQ(fx_.jobs[QStringLiteral("ex1")]["state"], "ready");
  EXPECT_EQ(t->request().to_us, on.second);
  ASSERT_EQ(t->leftOut().size(), 1);
  EXPECT_EQ(t->leftOut()[0], (Range{on.second, to}));
  ASSERT_TRUE(waitUntil([&] { return t->job().id == QStringLiteral("ex2") && t->phase() == Phase::Waiting && !t->job().state.isEmpty(); }, kWait));
  auto* st = child<StatusLabel>(page.get(), QStringLiteral("S23-08-job-0-state"));
  ASSERT_TRUE(waitUntil([&] { return st->text().startsWith(QStringLiteral("◔")); }, kWait)) << st->text().toStdString();
  const QString hm = QDateTime::fromMSecsSinceEpoch(on.second / 1000, kSeoul).toString(QStringLiteral("HH:mm"));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S23-08-job-0-detail"))->text(),
            QStringLiteral("NODE-B 에 재요청함 · %1 이후는 이전 노드 복구 뒤 따로").arg(hm));
  EXPECT_FALSE(confirm->isVisibleTo(page.get()));
  EXPECT_FALSE(child<QWidget>(page.get(), QStringLiteral("S23-08-job-0-recalc"))->isVisibleTo(page.get()));
  EXPECT_TRUE(child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-cancel"))->isVisibleTo(page.get()));
  // 새 작업이 준비되면 받는다
  fx_.makeReady(QStringLiteral("ex2"));
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Done; }, kWait)) << t->error().toStdString();
}

TEST_F(DownloadPageTest, FormatPickSwitchesApprovalAndSubmitLabel) {
  // 캔버스 f.pick → needApprove = isMp4: MP4 = "◔ 결재 필요" · [결재 요청], 원본 = "✓ 결재 불필요" · [다운로드 시작]
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  auto* start = child<QPushButton>(page.get(), QStringLiteral("S23-07-start"));
  auto* approval = child<StatusLabel>(page.get(), QStringLiteral("S23-07-approval"));
  EXPECT_EQ(start->text(), QStringLiteral("결재 요청"));
  EXPECT_TRUE(approval->text().startsWith(QStringLiteral("◔ 결재 필요"))) << approval->text().toStdString();
  child<QToolButton>(page.get(), QStringLiteral("S23-04-nvb"))->click();
  EXPECT_EQ(start->text(), QStringLiteral("다운로드 시작"));
  EXPECT_EQ(approval->text(), QStringLiteral("✓ 결재 불필요"));
  child<QToolButton>(page.get(), QStringLiteral("S23-04-mp4"))->click();
  EXPECT_EQ(start->text(), QStringLiteral("결재 요청"));
}

TEST_F(DownloadPageTest, ApprovalRequestWaitsWithCancelThenDownloads) {
  // 캔버스 submit(결재 필요): 대기열 맨 위 "◔ 결재 대기" · "결재자 … 승인되면 준비 시작" · [요청 취소] → 확인 줄 "결재 요청을 거둘까요?"
  fx_.initial_state = QStringLiteral("awaiting_approval");
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  child<QLineEdit>(page.get(), QStringLiteral("S23-07-reason"))->setText(QStringLiteral("민원 확인"));
  auto* start = child<QPushButton>(page.get(), QStringLiteral("S23-07-start"));
  ASSERT_EQ(start->text(), QStringLiteral("결재 요청"));
  QSignalSpy notice(page.get(), &DownloadPage::notice);
  start->click();
  ASSERT_EQ(notice.size(), 1);
  EXPECT_TRUE(notice[0][0].toString().startsWith(QStringLiteral("결재 요청을 보냈습니다")));
  ExportTask* t = queue_.tasks().first();
  ASSERT_TRUE(waitUntil([&] { return t->job().state == QStringLiteral("awaiting_approval"); }, kWait));
  auto* state = child<StatusLabel>(page.get(), QStringLiteral("S23-08-job-0-state"));
  ASSERT_TRUE(waitUntil([&] { return state->text() == QStringLiteral("◔ 결재 대기"); }, kWait)) << state->text().toStdString();
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S23-08-job-0-detail"))->text().contains(QStringLiteral("승인되면 준비 시작")));
  auto* cancel = child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-cancel"));
  EXPECT_EQ(cancel->text(), QStringLiteral("요청 취소"));
  cancel->click();
  EXPECT_EQ(child<StatusLabel>(page.get(), QStringLiteral("S23-08-job-0-ask-text"))->text(), QStringLiteral("▲ 결재 요청을 거둘까요?"));
  EXPECT_EQ(child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-ask-ok"))->text(), QStringLiteral("요청 취소"));
  child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-ask-no"))->click();
  // 승인되면 자동으로 준비 → 받기
  fx_.setState(QStringLiteral("ex1"), "queued");
  fx_.makeReady(QStringLiteral("ex1"));
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Done; }, kWait)) << t->error().toStdString();
  EXPECT_TRUE(t->approval());
}

TEST_F(DownloadPageTest, CancelAndRemoveAskFirst) {
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  child<QLineEdit>(page.get(), QStringLiteral("S23-07-reason"))->setText(QStringLiteral("민원 확인"));
  page->start();
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs.contains(QStringLiteral("ex1")); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return page->findChild<QPushButton*>(QStringLiteral("S23-08-job-0-cancel")) != nullptr; }, kWait));
  // askCancel → 확인 줄, clearAsk(그만두기) → 그대로
  child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-cancel"))->click();
  auto* ask = child<QWidget>(page.get(), QStringLiteral("S23-08-job-0-ask"));
  EXPECT_TRUE(ask->isVisibleTo(page.get()));
  EXPECT_EQ(child<StatusLabel>(page.get(), QStringLiteral("S23-08-job-0-ask-text"))->text(),
            QStringLiteral("▲ 작업을 취소할까요? 받은 파일은 남습니다."));
  EXPECT_EQ(child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-ask-ok"))->text(), QStringLiteral("작업 취소"));
  child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-ask-no"))->click();
  EXPECT_FALSE(ask->isVisibleTo(page.get()));
  EXPECT_FALSE(queue_.tasks().first()->finished());
  // 다시 열고 확인 → 서버 작업 DELETE
  child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-cancel"))->click();
  child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-ask-ok"))->click();
  EXPECT_EQ(queue_.tasks().first()->phase(), Phase::Cancelled);
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs[QStringLiteral("ex1")]["state"] == "cancelled"; }, kWait));
  // 취소된 작업 지우기 — 확인 뒤 대기열에서 빠진다
  auto* remove = child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-remove"));
  ASSERT_TRUE(remove->isVisibleTo(page.get()));
  remove->click();
  EXPECT_EQ(child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-ask-ok"))->text(), QStringLiteral("지우기"));
  child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-ask-ok"))->click();
  ASSERT_TRUE(waitUntil([&] { return queue_.tasks().isEmpty(); }, kWait));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S23-08-count"))->text(), QStringLiteral("0"));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S23-08-empty"))->isVisibleTo(page.get()));
}

TEST_F(DownloadPageTest, ConnectionDropWaitsThenResumeNow) {
  queue_.setResumeDelayMs(600000);  // 자동 이어받기를 기다리지 않고 [지금 이어받기]로
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  child<QLineEdit>(page.get(), QStringLiteral("S23-07-reason"))->setText(QStringLiteral("민원 확인"));
  fx_.file_delay_ms = 10000;  // 파일 응답 중에 서버를 끊는다
  page->start();
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs.contains(QStringLiteral("ex1")); }, kWait));
  fx_.makeReady(QStringLiteral("ex1"));
  ExportTask* t = queue_.tasks().first();
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Downloading; }, kWait));
  fx_.http.close();
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Interrupted; }, kWait)) << t->error().toStdString();
  EXPECT_EQ(child<StatusLabel>(page.get(), QStringLiteral("S23-08-job-0-state"))->text(), QStringLiteral("↻ 이어받기"));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S23-08-job-0-detail"))->text().startsWith(QStringLiteral("연결 끊김")));
  auto* now = child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-resume"));
  ASSERT_TRUE(now->isVisibleTo(page.get()));
  ASSERT_TRUE(fx_.http.restart());
  now->click();
  ASSERT_TRUE(waitUntil([&] { return t->phase() == Phase::Done; }, kWait)) << t->error().toStdString();
}

TEST_F(DownloadPageTest, CameraLoadFailureOffersRetry) {
  int calls = 0;
  fx_.http.route("GET", "/api/v1/cameras", [&](const auto&) {
    if (calls++ == 0) return FakeExports::Response::error(500, QStringLiteral("internal"), QStringLiteral("x"));
    return FakeExports::Response::json(200, fx_.cameras);
  });
  auto page = make();
  page->open({});
  ASSERT_TRUE(waitUntil([&] { return page->cameraState()->state() == SState::Error; }, kWait));
  emit page->cameraState()->retryRequested();
  ASSERT_TRUE(waitUntil([&] { return page->cameraState()->state() == SState::Ready; }, kWait));
  EXPECT_EQ(page->tree()->topLevelItemCount(), 2);
}
