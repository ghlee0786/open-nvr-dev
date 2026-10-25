// 와이어프레임 대조용 화면 찍기(offscreen) — S5(새 내보내기 · 반출 요청 탭) · S23 을 가짜 exports 서버(listen(0))의 데이터로
// 띄워 1440×900 판에 놓고 PNG 로 남긴다. NVR_GRAB_DIR 이 있으면 그 폴더, 없으면 임시 폴더(시험은 그림이 비지 않았는지만 본다).
// 판의 위 72px 은 AppBar 자리(주 창 부품 — 이 화면 밖)라 ch 로 칠해 둔다. S5 는 캔버스처럼 1000px 대화 상자를 가운데 둔다.
//   scripts/e2e-compare.ps1 -Board Export -Client <dir>/s5-new.png
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QFrame>
#include <QImage>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QTemporaryDir>
#include <QToolButton>
#include <gtest/gtest.h>

#include <memory>

#include "fake_exports.h"
#include "net/rest_client.h"
#include "screens/export/download_page.h"
#include "screens/export/export_page.h"
#include "screens/export/export_queue.h"
#include "screens/export/export_widgets.h"
#include "screens/export/requests_panel.h"
#include "support/qt_test_util.h"
#include "ui/kit/screen_state.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::exporting;
using nvr::client::test::FakeExports;
using nvr::client::test::waitUntil;
using nlohmann::json;
using SState = ui::kit::ScreenState::State;

namespace {

constexpr int kWait = 30000;
constexpr int kBoardW = 1440, kBoardH = 900, kAppBar = 72;
constexpr qint64 kMin = 60'000'000;
const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));
qint64 at(int day, int h, int m = 0) { return QDateTime(QDate(2026, 10, day), QTime(h, m), kSeoul).toMSecsSinceEpoch() * 1000; }

QString outDir() {
  static QTemporaryDir tmp;
  const QString env = qEnvironmentVariable("NVR_GRAB_DIR");
  if (!env.isEmpty()) {
    QDir().mkpath(env);
    return env;
  }
  return tmp.path();
}

// page 를 place 크기로 찍어 1440×900 판에 놓는다
QImage board(QWidget* page, const QRect& place, QStringView backdrop) {
  page->resize(place.size());
  page->show();
  QCoreApplication::processEvents();
  QImage img(kBoardW, kBoardH, QImage::Format_ARGB32);
  img.fill(ui::ThemeManager::instance().color(backdrop));
  QPainter p(&img);
  p.fillRect(QRect(0, 0, kBoardW, kAppBar), ui::ThemeManager::instance().color(u"ch"));
  p.drawPixmap(place.topLeft(), page->grab());
  return img;
}

json camera(const char* id, const char* name, int perms = 1023) {
  return {{"id", id}, {"name", name}, {"effective_perms", perms}};
}

class ExportGrab : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    // offscreen 은 Qt 글꼴 폴더만 본다 — 한글이 네모로 나오지 않게 시스템 글꼴(맑은 고딕)을 더한다(없으면 그대로)
    for (const char* f : {"C:/Windows/Fonts/malgun.ttf", "C:/Windows/Fonts/malgunbd.ttf", "C:/Windows/Fonts/consola.ttf",
                          "C:/Windows/Fonts/seguisym.ttf"})
      if (QFile::exists(QString::fromLatin1(f))) QFontDatabase::addApplicationFont(QString::fromLatin1(f));
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    fx_.regions = json::array({{{"id", "r1"}, {"name", "본관동"}}, {{"id", "r2"}, {"name", "주차장"}}});
    fx_.cameras = json::array({camera("gate", "정문 PTZ-01"), camera("bullet", "BulletCam1", 3), camera("lobby", "로비 DomeCam1"),
                               camera("park6", "주차 BulletCam6"), camera("park7", "주차 BulletCam7"), camera("dome8", "지하 DomeCam8")});
    fx_.cameras[0]["region_id"] = "r1";
    fx_.cameras[1]["region_id"] = "r1";
    fx_.cameras[2]["region_id"] = "r1";
    for (int i = 3; i < 6; ++i) fx_.cameras[i]["region_id"] = "r2";
    ASSERT_TRUE(fx_.start());
    ASSERT_TRUE(dir_.isValid());
    rest_.setBaseUrl(fx_.http.url());
    queue_.setPollMs(20);
  }

  void addJob(const char* id, const char* state, const char* by, json extra) {
    json j = {{"id", id},          {"state", state}, {"created_by", by}, {"kind", "export"}, {"format", "mp4"},
              {"cameras", json::array({"gate"})}, {"from_us", at(23, 14, 3)}, {"to_us", at(23, 14, 8)}};
    for (auto it = extra.begin(); it != extra.end(); ++it) j[it.key()] = it.value();
    fx_.jobs[QString::fromLatin1(id)] = j;
  }

  void save(const QImage& img, const QString& name) {
    ASSERT_FALSE(img.isNull());
    EXPECT_TRUE(img.save(QDir(outDir()).filePath(name))) << name.toStdString();
  }

  FakeExports fx_;
  QTemporaryDir dir_;
  net::RestClient rest_;
  ExportQueue queue_{&rest_};
};

}  // namespace

TEST_F(ExportGrab, ExportNewAndRequests) {
  addJob("EX-20261023-0031", "awaiting_approval", "kim",
         {{"purpose", "investigation"}, {"reason", "경찰서 수사 협조 요청(공문 2026-1023-17호)"}, {"cameras", json::array({"gate", "bullet"})}});
  addJob("SR-12", "awaiting_approval", "kim",
         {{"kind", "subject_request"}, {"purpose", "subject_request"}, {"mask", true}, {"due_us", at(24, 23, 59)},
          {"reason", "정보주체 열람 요구 #12 — 본인 외 얼굴 가림"}, {"cameras", json::array({"lobby"})},
          {"from_us", at(9, 12)}, {"to_us", at(9, 13)}});
  addJob("EX-20261016-0012", "ready", "lee",
         {{"purpose", "general"}, {"format", "nvb_player"}, {"ledger_state", "open"}, {"approved_by", "이보안"},
          {"reason", "보험 접수 — 보험사 제출"}, {"cameras", json::array({"park6"})}, {"from_us", at(15, 18, 21)}, {"to_us", at(15, 18, 40)}});
  addJob("EX-20261023-0034", "awaiting_approval", "op1",
         {{"purpose", "general"}, {"reason", "내부 2026-118 — 경찰 신고 대비"}, {"cameras", json::array({"park7", "dome8"})},
          {"from_us", at(23, 2, 40)}, {"to_us", at(23, 2, 50)}});

  ExportPage::Deps d;
  d.rest = &rest_;
  d.queue = &queue_;
  d.can = [](const QString&) { return true; };
  d.me = [] { return QStringList{QStringLiteral("op1"), QStringLiteral("admin")}; };
  d.zone = kSeoul;
  d.now = [] { return at(23, 15); };
  d.folder = QStringLiteral("D:/Export");
  d.estimate_debounce_ms = 0;
  auto page = std::make_unique<ExportPage>(std::move(d));
  page->open(openArgsFromVariant({{QStringLiteral("cameras"), QStringList{QStringLiteral("gate"), QStringLiteral("bullet"),
                                                                          QStringLiteral("lobby"), QStringLiteral("park6")}},
                                  {QStringLiteral("from_us"), at(23, 14, 3)},
                                  {QStringLiteral("to_us"), at(23, 14, 8)},
                                  {QStringLiteral("reason"), QStringLiteral("경찰서 수사 협조 요청(공문 2026-1023-17호) — 정문 차량 출입 확인")}}));
  ASSERT_TRUE(waitUntil([&] { return page->state()->state() == SState::Ready; }, kWait));
  ASSERT_TRUE(waitUntil([&] { return page->findChild<QToolButton*>(QStringLiteral("S5-02-cam-0")) &&
                                     page->findChild<QToolButton*>(QStringLiteral("S5-02-cam-0"))->text().contains(QStringLiteral("정문")); },
                        kWait));
  // 캔버스처럼 앞의 두 대만
  page->findChild<QToolButton*>(QStringLiteral("S5-02-cam-2"))->click();
  page->findChild<QToolButton*>(QStringLiteral("S5-02-cam-3"))->click();
  ASSERT_TRUE(waitUntil([&] { return page->estimateView()->status() == EstimateView::Status::Ready; }, kWait));
  const QRect dialog((kBoardW - 1000) / 2, kAppBar + 18, 1000, 640);  // install 이 여는 창 크기와 같다
  save(board(page.get(), dialog, u"ch"), QStringLiteral("s5-new.png"));

  page->showTab(ExportPage::Tab::Requests);
  ASSERT_TRUE(waitUntil([&] { return page->requests()->findChild<QFrame*>(QStringLiteral("S5-08-card-SR-12")) != nullptr; }, kWait));
  save(board(page.get(), dialog, u"ch"), QStringLiteral("s5-requests.png"));
}

TEST_F(ExportGrab, Download) {
  DownloadPage::Deps d;
  d.rest = &rest_;
  d.queue = &queue_;
  d.zone = kSeoul;
  d.now = [] { return at(23, 14, 32); };
  d.folder = QStringLiteral("D:/Download/NVR");  // 칸에 보이는 글만(찍기는 [다운로드 시작]을 누르지 않는다)
  d.estimate_debounce_ms = 0;
  auto page = std::make_unique<DownloadPage>(std::move(d));
  page->open(openArgsFromVariant({{QStringLiteral("cameras"), QStringList{QStringLiteral("gate"), QStringLiteral("park6"), QStringLiteral("park7")}},
                                  {QStringLiteral("from_us"), at(21, 22)},
                                  {QStringLiteral("to_us"), at(22, 6)},
                                  {QStringLiteral("reason"), QStringLiteral("야간 주차장 차량 파손 확인 — 보험사 제출")}}));
  ASSERT_TRUE(waitUntil([&] { return page->state()->state() == SState::Ready && page->picked().size() == 3; }, kWait));
  ASSERT_TRUE(waitUntil([&] { return page->estimateView()->status() == EstimateView::Status::Ready; }, kWait));
  // 대기열 — 준비 중 하나 · 받아서 검증한 것 하나
  ExportRequest r = page->draft();
  r.cameras = {QStringLiteral("gate")};
  ExportTask* done = queue_.add(r, dir_.path());
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs.contains(QStringLiteral("ex1")); }, kWait));
  fx_.makeReady(QStringLiteral("ex1"), 2);
  ASSERT_TRUE(waitUntil([&] { return done->phase() == ExportTask::Phase::Done; }, kWait));
  queue_.add(r, dir_.path());
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs.contains(QStringLiteral("ex2")); }, kWait));
  ExportTask* preparing = queue_.tasks().first();
  fx_.setState(QStringLiteral("ex2"), "preparing", 0.38);
  ASSERT_TRUE(waitUntil([&] { return preparing->job().progress > 0.3; }, kWait));
  // 받는 중에 노드가 바뀐 작업(캔버스 "⇄ 노드 전환" 카드) — 첫 파일 응답을 늦춰 받는 중에 둔다
  fx_.file_delay_ms = 10000;
  r.cameras = {QStringLiteral("park7")};
  ExportTask* moving = queue_.add(r, dir_.path());
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs.contains(QStringLiteral("ex3")); }, kWait));
  fx_.makeReady(QStringLiteral("ex3"), 2);
  ASSERT_TRUE(waitUntil([&] { return moving->phase() == ExportTask::Phase::Downloading; }, kWait));
  queue_.nodeSwitched(QStringLiteral("NODE-B"));
  ASSERT_TRUE(waitUntil([&] { return !moving->recalcBusy(); }, kWait));
  save(board(page.get(), QRect(0, kAppBar, kBoardW, kBoardH - kAppBar), u"bg"), QStringLiteral("s23.png"));
}
