// 내보내기 · 반출 요청(S5) 화면 — 가짜 exports 서버(listen(0))로 서버 준비 중 · 구간 미리보기 · 입력 검증 · 형식 · 재인코딩 표시
// · 권한 부족 → 반출 요청(결재) → 만들기 → 받기 · SHA-256 · 실패 → 다시 시도 · 반출 요청 탭(승인 · 반려 · 종결 = 사유 + 2차 확인,
// 본인 요청 · 권한 없음은 비활성)과 설치(의도 · 동작 · 메뉴)를 본다. 진행은 모두 조건 대기(상한 넉넉히).
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QFrame>
#include <QLabel>
#include <QKeySequence>
#include <QLineEdit>
#include <QPushButton>
#include <QStandardItemModel>
#include <QTemporaryDir>
#include <QToolButton>
#include <gtest/gtest.h>

#include <memory>

#include "actions/action_registry.h"
#include "fake_exports.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/export/download_page.h"
#include "screens/export/export_page.h"
#include "screens/export/export_queue.h"
#include "screens/export/export_widgets.h"
#include "screens/export/requests_panel.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/qt_test_util.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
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
constexpr qint64 kMin = 60'000'000;
const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));
const qint64 kT0 = QDateTime(QDate(2026, 10, 23), QTime(14, 3), kSeoul).toMSecsSinceEpoch() * 1000;

class ExportPageTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    fx_.cameras = json::array({{{"id", "cam1"}, {"name", "정문 PTZ-01"}, {"effective_perms", 1023}},
                               {{"id", "cam2"}, {"name", "BulletCam1"}, {"effective_perms", 1023}},
                               {{"id", "cam3"}, {"name", "로비 DomeCam1"}, {"effective_perms", 3}}});
    ASSERT_TRUE(fx_.start());
    ASSERT_TRUE(dir_.isValid());
    rest_.setBaseUrl(fx_.http.url());
    queue_.setPollMs(20);
  }

  std::unique_ptr<ExportPage> make() {
    ExportPage::Deps d;
    d.rest = &rest_;
    d.queue = &queue_;
    d.can = [this](const QString& p) { return p == QLatin1String("export.approve") && can_approve_; };
    d.me = [] { return QStringList{QStringLiteral("op1"), QStringLiteral("박관제")}; };
    d.zone = kSeoul;
    d.now = [] { return kT0 + 60 * kMin; };
    d.folder = dir_.path();
    d.estimate_debounce_ms = 0;
    auto page = std::make_unique<ExportPage>(std::move(d));
    page->resize(1180, 780);
    return page;
  }

  // 의도로 열고 서버 확인 · 카메라 · 미리보기가 끝날 때까지
  void openReady(ExportPage* page, const QStringList& cams, const QString& reason = QStringLiteral("경찰서 제출")) {
    page->open(openArgsFromVariant({{QStringLiteral("cameras"), cams},
                                    {QStringLiteral("start_us"), kT0},
                                    {QStringLiteral("end_us"), kT0 + 5 * kMin},
                                    {QStringLiteral("reason"), reason}}));
    ASSERT_TRUE(waitUntil([&] { return page->state()->state() == SState::Ready; }, kWait));
    ASSERT_TRUE(waitUntil([&] { return page->findChild<QToolButton*>(QStringLiteral("S5-02-cam-%1").arg(cams.first())) &&
                                       page->findChild<QToolButton*>(QStringLiteral("S5-02-cam-%1").arg(cams.first()))->text() !=
                                           cams.first(); },
                          kWait));  // 이름이 들어왔다 = 카메라 목록을 받았다
    ASSERT_TRUE(waitUntil([&] { return page->estimateView()->status() == EstimateView::Status::Ready; }, kWait));
  }

  template <typename T>
  static T* child(QWidget* w, const QString& name) {
    T* c = w->findChild<T*>(name);
    EXPECT_NE(c, nullptr) << name.toStdString();
    return c;
  }

  FakeExports fx_;
  QTemporaryDir dir_;
  net::RestClient rest_;
  ExportQueue queue_{&rest_};
  bool can_approve_ = true;
};

}  // namespace

TEST_F(ExportPageTest, ServerWithoutExportsShowsServerPending) {
  fx_.http.route("GET", "/api/v1/exports", [](const auto&) {
    return FakeExports::Response::error(404, QStringLiteral("not_found"), QStringLiteral("없음"));
  });
  auto page = make();
  EXPECT_EQ(page->objectName(), QStringLiteral("S5"));
  page->open(openArgsFromVariant({{QStringLiteral("cameras"), QStringList{QStringLiteral("cam1")}}}));
  ASSERT_TRUE(waitUntil([&] { return page->state()->state() == SState::ServerPending; }, kWait));
  EXPECT_EQ(page->state()->property("screenState").toString(), QStringLiteral("server_pending"));
  EXPECT_FALSE(page->findChild<QPushButton*>(QStringLiteral("S5-submit"))->isEnabled());
}

TEST_F(ExportPageTest, OpenFillsRangeAndPreviewsLanes) {
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1"), QStringLiteral("cam2")});
  const auto est = fx_.http.requests("POST", QStringLiteral("/api/v1/exports/estimate"));
  ASSERT_FALSE(est.isEmpty());
  EXPECT_EQ(est.last().json()["cameras"], json::array({"cam1", "cam2"}));
  EXPECT_EQ(est.last().json()["from_us"], kT0);
  EXPECT_EQ(est.last().json()["to_us"], kT0 + 5 * kMin);
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-01-dur"))->text(), QStringLiteral("5분"));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-01-sum-0"))->text(), QStringLiteral("5분 · 공백 없음"));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-01-sum-1"))->text(), QStringLiteral("4분 50초 · 공백 1"));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S5-01-warn"))->text().contains(QStringLiteral("공백 1곳")));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-06-cams"))->text(), QStringLiteral("2대"));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-06-files"))->text(), QStringLiteral("3개 · 공백 1"));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-06-approval"))->text(), QStringLiteral("불필요"));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S5-06-folder"))->text().contains(QStringLiteral("20261023_정문PTZ-01_1403-1408")));
  auto* submit = child<QPushButton>(page.get(), QStringLiteral("S5-submit"));
  EXPECT_TRUE(submit->isEnabled()) << page->problem().toStdString();
  EXPECT_EQ(submit->text(), QStringLiteral("내보내기"));

  // 카메라를 모두 빼면 막고 안내
  child<QToolButton>(page.get(), QStringLiteral("S5-02-cam-cam1"))->click();
  child<QToolButton>(page.get(), QStringLiteral("S5-02-cam-cam2"))->click();
  EXPECT_FALSE(submit->isEnabled());
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S5-02-empty"))->isVisibleTo(page.get()));
  EXPECT_EQ(page->problem(), QStringLiteral("카메라를 하나 이상 고르세요"));
}

TEST_F(ExportPageTest, ReasonPasswordAndReencodeRules) {
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")}, QString());
  auto* submit = child<QPushButton>(page.get(), QStringLiteral("S5-submit"));
  EXPECT_FALSE(submit->isEnabled());
  EXPECT_TRUE(page->problem().contains(QStringLiteral("사유")));
  child<QLineEdit>(page.get(), QStringLiteral("S5-05-reason"))->setText(QStringLiteral("내부 조사"));
  EXPECT_TRUE(submit->isEnabled());

  auto* path = child<QLabel>(page.get(), QStringLiteral("S5-04-path"));
  EXPECT_EQ(path->text(), QStringLiteral("✓ 리먹스 · 재인코딩 없음"));
  child<QCheckBox>(page.get(), QStringLiteral("S5-04-watermark"))->setChecked(true);
  EXPECT_TRUE(path->text().startsWith(QStringLiteral("▲ 재인코딩 필요"))) << path->text().toStdString();
  EXPECT_EQ(page->draft().watermark, Watermark::BurnIn);
  // 자동 가림은 2단계 — 보이되 고를 수 없다
  auto* mask = child<QComboBox>(page.get(), QStringLiteral("S5-04-mask"));
  EXPECT_FALSE(qobject_cast<QStandardItemModel*>(mask->model())->item(2)->isEnabled());
  mask->setCurrentIndex(1);
  EXPECT_TRUE(page->draft().mask);

  // 원본: 비밀번호 필수, 가림 · 워터마크는 넣지 않는다
  child<QToolButton>(page.get(), QStringLiteral("S5-03-nvb"))->click();
  EXPECT_EQ(path->text(), QStringLiteral("원본 형식 — 가림 · 워터마크 없음"));
  EXPECT_FALSE(page->findChild<QComboBox*>(QStringLiteral("S5-04-mask"))->isEnabledTo(page.get()));
  EXPECT_TRUE(child<QLineEdit>(page.get(), QStringLiteral("S5-04-password"))->isVisibleTo(page.get()));
  EXPECT_FALSE(submit->isEnabled());
  EXPECT_TRUE(page->problem().contains(QStringLiteral("비밀번호")));
  child<QLineEdit>(page.get(), QStringLiteral("S5-04-password"))->setText(QStringLiteral("Evidence-2026"));
  EXPECT_TRUE(submit->isEnabled());
  const json body = requestBody(page->draft());
  EXPECT_EQ(body["format"], "nvb_player");
  EXPECT_EQ(body["mask"], false);
  EXPECT_EQ(body["watermark"], "none");
}

TEST_F(ExportPageTest, MissingPermissionTurnsIntoApprovalRequestAndCompletes) {
  fx_.initial_state = QStringLiteral("awaiting_approval");
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam3")});
  auto* submit = child<QPushButton>(page.get(), QStringLiteral("S5-submit"));
  EXPECT_TRUE(page->needsApproval());
  EXPECT_EQ(submit->text(), QStringLiteral("반출 요청"));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S5-06-approval"))->text().startsWith(QStringLiteral("필요")));
  EXPECT_TRUE(child<QToolButton>(page.get(), QStringLiteral("S5-02-cam-cam3"))->text().startsWith(QStringLiteral("⊘")));
  auto* steps = child<QLabel>(page.get(), QStringLiteral("S5-07-steps"));
  EXPECT_EQ(steps->text(), QStringLiteral("요청 › 결재 › 만들기 › 받기 · 종결"));

  submit->click();
  ASSERT_NE(page->currentTask(), nullptr);
  ASSERT_TRUE(waitUntil([&] { return page->currentTask()->approval(); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return steps->text().contains(QStringLiteral("● 결재")); }, kWait)) << steps->text().toStdString();
  EXPECT_TRUE(steps->text().startsWith(QStringLiteral("✓ 요청")));
  ASSERT_EQ(fx_.created.size(), 1);
  EXPECT_EQ(fx_.created[0]["cameras"], json::array({"cam3"}));
  EXPECT_EQ(fx_.created[0]["reason"], "경찰서 제출");

  fx_.makeReady(QStringLiteral("ex1"));
  ASSERT_TRUE(waitUntil([&] { return page->currentTask()->phase() == Phase::Done; }, kWait))
      << page->currentTask()->error().toStdString();
  ASSERT_TRUE(waitUntil([&] { return steps->text().contains(QStringLiteral("✓ 받기 · 종결")); }, kWait)) << steps->text().toStdString();
  auto* detail = child<QLabel>(page.get(), QStringLiteral("S5-07-job-detail"));
  EXPECT_TRUE(detail->text().contains(fx_.sha())) << detail->text().toStdString();  // 결과 무결성 해시
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-07-job-state"))->text(), QStringLiteral("✓ 검증 완료(SHA-256)"));
  EXPECT_TRUE(child<QPushButton>(page.get(), QStringLiteral("S5-07-job-folder"))->isVisibleTo(page.get()));
}

TEST_F(ExportPageTest, FailureShowsCauseAndRetry) {
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  child<QPushButton>(page.get(), QStringLiteral("S5-submit"))->click();
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs.contains(QStringLiteral("ex1")); }, kWait));
  auto* cancel = child<QPushButton>(page.get(), QStringLiteral("S5-07-job-cancel"));
  EXPECT_TRUE(cancel->isVisibleTo(page.get()));
  fx_.jobs[QStringLiteral("ex1")]["error"] = {{"message", "가림 적용 실패 — 원본은 내보내지 않았습니다"}};
  fx_.setState(QStringLiteral("ex1"), "failed");
  auto* retry = child<QPushButton>(page.get(), QStringLiteral("S5-07-job-retry"));
  ASSERT_TRUE(waitUntil([&] { return retry->isVisibleTo(page.get()); }, kWait));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S5-07-job-detail"))->text().contains(QStringLiteral("가림 적용 실패")));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-07-job-state"))->text(), QStringLiteral("✕ 실패"));
  EXPECT_FALSE(cancel->isVisibleTo(page.get()));
  retry->click();
  ASSERT_TRUE(waitUntil([&] { return fx_.created.size() == 2; }, kWait));
  fx_.makeReady(QStringLiteral("ex2"));
  ASSERT_TRUE(waitUntil([&] { return page->currentTask()->phase() == Phase::Done; }, kWait));
}

TEST_F(ExportPageTest, CancelRunningJobDeletesIt) {
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  child<QPushButton>(page.get(), QStringLiteral("S5-submit"))->click();
  ASSERT_TRUE(waitUntil([&] { return !page->currentTask()->job().id.isEmpty(); }, kWait));
  child<QPushButton>(page.get(), QStringLiteral("S5-07-job-cancel"))->click();
  EXPECT_EQ(page->currentTask()->phase(), Phase::Cancelled);
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs[QStringLiteral("ex1")]["state"] == "cancelled"; }, kWait));
}

TEST_F(ExportPageTest, RequestsTabApproveRejectCloseWithReasonAndConfirm) {
  const json base = {{"cameras", json::array({"cam1"})}, {"from_us", kT0}, {"to_us", kT0 + 5 * kMin}, {"format", "mp4"}, {"kind", "export"}};
  auto add = [&](const char* id, const char* state, const char* by, const char* reason) {
    json j = base;
    j["id"] = id;
    j["state"] = state;
    j["created_by"] = by;
    j["reason"] = reason;
    fx_.jobs[QString::fromLatin1(id)] = j;
  };
  add("r1", "awaiting_approval", "kim", "경찰 요청");
  add("r2", "awaiting_approval", "op1", "본인 요청");
  add("r4", "awaiting_approval", "lee", "중복 요청");
  add("r3", "ready", "kim", "열람 요구 처리");
  fx_.jobs[QStringLiteral("r3")]["kind"] = "subject_request";
  fx_.jobs[QStringLiteral("r3")]["ledger_state"] = "open";
  fx_.jobs[QStringLiteral("r3")]["due_us"] = kT0 + 60 * kMin + 3 * 86400LL * 1'000'000;

  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  page->showTab(ExportPage::Tab::Requests);
  RequestsPanel* req = page->requests();
  ASSERT_TRUE(waitUntil([&] { return req->findChild<QFrame*>(QStringLiteral("S5-08-card-r1")) != nullptr; }, kWait));
  EXPECT_EQ(child<QToolButton>(page.get(), QStringLiteral("S5-tab-requests"))->text(), QStringLiteral("반출 요청 3"));
  // 본인 요청 — 결재 불가(숨기지 않고 비활성 + 안내)
  EXPECT_FALSE(child<QPushButton>(req, QStringLiteral("S5-08-card-r2-approve"))->isEnabled());
  EXPECT_NE(req->findChild<QLabel*>(QStringLiteral("S5-08-card-r2-own")), nullptr);
  EXPECT_EQ(req->askApprove(QStringLiteral("r2")), nullptr);
  EXPECT_TRUE(child<QPushButton>(req, QStringLiteral("S5-08-card-r1-approve"))->isEnabled());
  // 열람 요구 기한
  QStringList texts;
  for (QLabel* l : req->findChild<QFrame*>(QStringLiteral("S5-08-card-r3"))->findChildren<QLabel*>()) texts << l->text();
  EXPECT_TRUE(texts.join(QLatin1Char('|')).contains(QStringLiteral("기한 D-3"))) << texts.join(QLatin1Char('|')).toStdString();

  // 승인 — 대상 이름 + 사유가 있어야 실행 단추가 켜진다
  ui::kit::DangerConfirm* dlg = req->askApprove(QStringLiteral("r1"));
  ASSERT_NE(dlg, nullptr);
  EXPECT_FALSE(dlg->executeButton()->isEnabled());
  dlg->nameEdit()->setText(QStringLiteral("r1"));
  EXPECT_FALSE(dlg->executeButton()->isEnabled());
  dlg->reasonEdit()->setText(QStringLiteral("수사 협조 공문 확인"));
  ASSERT_TRUE(dlg->executeButton()->isEnabled());
  dlg->executeButton()->click();
  ASSERT_TRUE(waitUntil([&] { return !fx_.http.requests("POST", QStringLiteral("/api/v1/exports/r1/approve")).isEmpty(); }, kWait));
  EXPECT_EQ(fx_.http.requests("POST", QStringLiteral("/api/v1/exports/r1/approve"))[0].json()["reason"], "수사 협조 공문 확인");
  ASSERT_TRUE(waitUntil([&] {
    auto* st = req->findChild<QLabel*>(QStringLiteral("S5-08-card-r1-state"));
    return st && st->text() == QStringLiteral("◔ 대기");
  }, kWait));

  // 반려 — 사유 필수
  dlg = req->askReject(QStringLiteral("r4"));
  ASSERT_NE(dlg, nullptr);
  dlg->nameEdit()->setText(QStringLiteral("r4"));
  dlg->reasonEdit()->setText(QStringLiteral("같은 구간 중복"));
  dlg->executeButton()->click();
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs[QStringLiteral("r4")]["state"] == "rejected"; }, kWait));
  EXPECT_EQ(fx_.http.requests("POST", QStringLiteral("/api/v1/exports/r4/reject"))[0].json()["reason"], "같은 구간 중복");

  // 제공 · 종결 — 경고 문구 + 확인
  dlg = req->askClose(QStringLiteral("r3"));
  ASSERT_NE(dlg, nullptr);
  QStringList dtexts;
  for (QLabel* l : dlg->findChildren<QLabel*>()) dtexts << l->text();
  EXPECT_TRUE(dtexts.join(QLatin1Char('|')).contains(QStringLiteral("종결하면 더 받을 수 없고 대장이 닫힙니다")));
  dlg->nameEdit()->setText(QStringLiteral("r3"));
  dlg->reasonEdit()->setText(QStringLiteral("USB 로 제공"));
  dlg->executeButton()->click();
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs[QStringLiteral("r3")]["ledger_state"] == "closed"; }, kWait));
  const json close = fx_.http.requests("POST", QStringLiteral("/api/v1/exports/r3/close"))[0].json();
  EXPECT_EQ(close["method"], "download");
  EXPECT_EQ(close["note"], "USB 로 제공");
  EXPECT_EQ(close["delivered_us"], kT0 + 60 * kMin);

  // 거름
  ASSERT_TRUE(waitUntil([&] { return req->jobs().size() == 4 && req->waitingCount() == 1; }, kWait));
  req->setFilter(RequestFilter::Closed);
  EXPECT_NE(req->findChild<QFrame*>(QStringLiteral("S5-08-card-r3")), nullptr);
  EXPECT_EQ(req->findChild<QFrame*>(QStringLiteral("S5-08-card-r1")), nullptr);
  req->setFilter(RequestFilter::Waiting);
  EXPECT_NE(req->findChild<QFrame*>(QStringLiteral("S5-08-card-r2")), nullptr);
  EXPECT_EQ(req->findChild<QFrame*>(QStringLiteral("S5-08-card-r3")), nullptr);
}

TEST_F(ExportPageTest, RequestsWithoutApprovePermissionAreDisabledWithTooltip) {
  can_approve_ = false;
  json j = {{"id", "r1"}, {"state", "awaiting_approval"}, {"created_by", "kim"}, {"cameras", json::array({"cam1"})}};
  fx_.jobs[QStringLiteral("r1")] = j;
  auto page = make();
  page->showTab(ExportPage::Tab::Requests);
  RequestsPanel* req = page->requests();
  ASSERT_TRUE(waitUntil([&] { return req->findChild<QPushButton*>(QStringLiteral("S5-08-card-r1-approve")) != nullptr; }, kWait));
  auto* approve = req->findChild<QPushButton*>(QStringLiteral("S5-08-card-r1-approve"));
  EXPECT_FALSE(approve->isEnabled());
  EXPECT_EQ(approve->toolTip(), QStringLiteral("권한: export.approve 필요"));
  EXPECT_FALSE(req->findChild<QPushButton*>(QStringLiteral("S5-08-card-r1-reject"))->isEnabled());
  EXPECT_EQ(req->askApprove(QStringLiteral("r1")), nullptr);
}

TEST(ExportInstall, RegistersIntentsActionsAndFileMenu) {
  test::tempDataDir();
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installExport(ctx);

  for (const char* id : {"export.open", "download.open", "export.requests"}) EXPECT_TRUE(host.hasIntent(QString::fromLatin1(id))) << id;
  EXPECT_EQ(host.menuActions(QStringLiteral("파일")),
            (QStringList{QStringLiteral("export.open"), QStringLiteral("download.open"), QStringLiteral("export.requests")}));
  ASSERT_NE(registry.action(QStringLiteral("download.open")), nullptr);
  EXPECT_EQ(registry.key(QStringLiteral("download.open")), QKeySequence(QStringLiteral("Ctrl+Shift+X")));
  EXPECT_TRUE(registry.conflicts().isEmpty());
  // 재생 X 는 기본 동작 그대로(이름 · 키를 바꾸지 않는다)
  EXPECT_EQ(registry.key(QStringLiteral("playback.export")), QKeySequence(QStringLiteral("X")));

  EXPECT_EQ(window.toolWindow(QStringLiteral("export")), nullptr);  // 처음 열 때 만든다
  host.invoke(QStringLiteral("export.open"), {{QStringLiteral("cameras"), QStringList{QStringLiteral("cam1")}},
                                              {QStringLiteral("from_us"), kT0},
                                              {QStringLiteral("to_us"), kT0 + 5 * kMin}});
  QWidget* tool = window.toolWindow(QStringLiteral("export"));
  ASSERT_NE(tool, nullptr);
  auto* s5 = tool->findChild<ExportPage*>(QStringLiteral("S5"));
  ASSERT_NE(s5, nullptr);
  EXPECT_EQ(s5->tab(), ExportPage::Tab::New);
  EXPECT_EQ(s5->draft().cameras, QStringList{QStringLiteral("cam1")});
  host.invoke(QStringLiteral("export.requests"));
  EXPECT_EQ(s5->tab(), ExportPage::Tab::Requests);
  // 동작(메뉴 항목)도 같은 의도를 연다
  registry.action(QStringLiteral("download.open"))->trigger();
  QWidget* dl = window.toolWindow(QStringLiteral("download"));
  ASSERT_NE(dl, nullptr);
  EXPECT_NE(dl->findChild<DownloadPage*>(QStringLiteral("S23")), nullptr);
  tool->close();
  dl->close();
}
