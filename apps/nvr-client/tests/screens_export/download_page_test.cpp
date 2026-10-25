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
  EXPECT_EQ(tree->topLevelItem(0)->text(0), QStringLiteral("본관동"));
  // 본관동은 1대만 골랐다 → "일부"
  EXPECT_EQ(tree->topLevelItem(0)->checkState(0), Qt::PartiallyChecked);
  QTreeWidgetItem* denied = item(page.get(), QStringLiteral("cam2"));
  ASSERT_NE(denied, nullptr);
  EXPECT_FALSE(denied->flags() & Qt::ItemIsEnabled);
  EXPECT_TRUE(denied->text(0).contains(QStringLiteral("⊘ 권한 없음")));
  EXPECT_EQ(denied->toolTip(0), QStringLiteral("권한: EXPORT 필요"));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S23-01-count"))->text(), QStringLiteral("3대 중 2대 가능"));
  // 지역을 체크하면 권한 있는 카메라만 들어간다
  tree->topLevelItem(1)->setCheckState(0, Qt::Checked);
  EXPECT_EQ(page->picked(), (QStringList{QStringLiteral("cam1"), QStringLiteral("cam6")}));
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
  auto* path = child<QLabel>(page.get(), QStringLiteral("S23-06-path"));
  EXPECT_EQ(path->text(), QStringLiteral("✓ 리먹스 · 재인코딩 없음"));
  child<QCheckBox>(page.get(), QStringLiteral("S23-06-wm"))->setChecked(true);
  EXPECT_TRUE(path->text().startsWith(QStringLiteral("▲ 재인코딩 필요")));
  child<QToolButton>(page.get(), QStringLiteral("S23-04-nvb"))->click();
  EXPECT_FALSE(child<QCheckBox>(page.get(), QStringLiteral("S23-06-wm"))->isEnabled());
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
  EXPECT_EQ(pause->text(), QStringLiteral("재개"));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S23-08-job-0-state"))->text(), QStringLiteral("‖ 일시정지"));
  fx_.setState(QStringLiteral("ex1"), "preparing", 0.5);
  ASSERT_TRUE(waitUntil([&] { return queue_.tasks().first()->job().progress == 0.5; }, kWait));
  auto* bar = child<DualProgress>(page.get(), QStringLiteral("S23-08-job-0-bar"));
  EXPECT_DOUBLE_EQ(bar->server(), 0.5);  // 옅은 막대 = 서버 준비
  EXPECT_DOUBLE_EQ(bar->received(), 0.0);
  pause->click();
  fx_.makeReady(QStringLiteral("ex1"));
  auto* state = child<QLabel>(page.get(), QStringLiteral("S23-08-job-0-state"));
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
    auto* st = page->findChild<QLabel*>(QStringLiteral("S23-08-job-0-state"));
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
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S23-banner-text"))->text().startsWith(QStringLiteral("⇄ NODE-B 로 전환됨")));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S23-08-job-0-state"))->text(), QStringLiteral("⇄ 노드 전환"));
  auto* confirm = child<QPushButton>(page.get(), QStringLiteral("S23-08-job-0-confirm"));
  EXPECT_TRUE(confirm->isVisibleTo(page.get()));
  confirm->click();
  ASSERT_TRUE(waitUntil([&] { return queue_.tasks().first()->phase() == Phase::Done; }, kWait));
  child<QPushButton>(page.get(), QStringLiteral("S23-banner-close"))->click();
  EXPECT_FALSE(banner->isVisibleTo(page.get()));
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
