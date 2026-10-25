// 내보내기 · 반출 요청(S5) 화면 — 가짜 exports 서버(listen(0))로 서버 준비 중 · 구간 미리보기 · 입력 검증 · 형식 · 재인코딩 안내
// · 권한 부족 → 결재 요청(단계 pending) → 요청 취소 · 만들기 → 받기 · SHA-256 · 실패 → 다시 시도 · 반출 요청 탭(와이어프레임 DCLogic
// 핸들러: 승인 · 반려 사유 줄 · 종결 확인 줄 · 그만두기 · 탭 전환이 확인 줄을 닫음 · 본인 요청 · 권한 없음 비활성)과 설치를 본다.
// 진행은 모두 조건 대기(상한 넉넉히).
#include <QAction>
#include <QComboBox>
#include <QDateTime>
#include <QFrame>
#include <QKeySequence>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QToolButton>
#include <gtest/gtest.h>

#include <algorithm>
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
using Step = ExportPage::Step;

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
    d.can = [this](const QString& p) {
      return (p == QLatin1String("export.approve") && can_approve_) || (p == QLatin1String("request.manage") && can_request_);
    };
    d.me = [] { return QStringList{QStringLiteral("op1"), QStringLiteral("박관제")}; };
    d.zone = kSeoul;
    d.now = [] { return kT0 + 60 * kMin; };
    d.folder = dir_.path();
    d.estimate_debounce_ms = 0;
    auto page = std::make_unique<ExportPage>(std::move(d));
    page->resize(1000, 780);
    return page;
  }

  // 의도로 열고 서버 확인 · 카메라 · 미리보기가 끝날 때까지
  void openReady(ExportPage* page, const QStringList& cams, const QString& reason = QStringLiteral("경찰서 제출")) {
    page->open(openArgsFromVariant({{QStringLiteral("cameras"), cams},
                                    {QStringLiteral("start_us"), kT0},
                                    {QStringLiteral("end_us"), kT0 + 5 * kMin},
                                    {QStringLiteral("reason"), reason}}));
    ASSERT_TRUE(waitUntil([&] { return page->state()->state() == SState::Ready; }, kWait));
    ASSERT_TRUE(waitUntil([&] { return page->findChild<QToolButton*>(QStringLiteral("S5-02-cam-0")) &&
                                       page->findChild<QToolButton*>(QStringLiteral("S5-02-cam-0"))->text() !=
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

  void addRequest(const char* id, const char* state, const char* by, const char* reason) {
    json j = {{"cameras", json::array({"cam1"})}, {"from_us", kT0}, {"to_us", kT0 + 5 * kMin}, {"format", "mp4"}, {"kind", "export"}};
    j["id"] = id;
    j["state"] = state;
    j["created_by"] = by;
    j["reason"] = reason;
    fx_.jobs[QString::fromLatin1(id)] = j;
  }

  FakeExports fx_;
  QTemporaryDir dir_;
  net::RestClient rest_;
  ExportQueue queue_{&rest_};
  bool can_approve_ = true;
  bool can_request_ = true;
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
  EXPECT_TRUE(child<NoticeBox>(page.get(), QStringLiteral("S5-01-warn"))->text().contains(QStringLiteral("공백 1곳")));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-02-count"))->text(), QStringLiteral("재생 중 2대"));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-06-cams"))->text(), QStringLiteral("2대"));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-06-files"))->text(), QStringLiteral("3개 · 공백 1"));
  // 기본 형식 MP4 = 결재 필요(캔버스 needApprove = isMp4)
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S5-06-approval"))->text().startsWith(QStringLiteral("필요")));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-06-path"))->text(), QStringLiteral("리먹스 · 약 1분"));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S5-06-folder"))->text().contains(QStringLiteral("20261023_정문PTZ-01_1403-1408")));
  // 반출 종류 기본 = 캔버스 첫 항목(수사기관 제공)
  EXPECT_EQ(child<QComboBox>(page.get(), QStringLiteral("S5-05-kind"))->currentText(), QStringLiteral("수사기관 제공"));
  auto* submit = child<QPushButton>(page.get(), QStringLiteral("S5-submit"));
  EXPECT_TRUE(submit->isEnabled()) << page->problem().toStdString();
  EXPECT_EQ(submit->text(), QStringLiteral("결재 요청"));
  EXPECT_EQ(page->step(), Step::Draft);
  EXPECT_EQ(child<StepRow>(page.get(), QStringLiteral("S5-07-steps"))->text(), QStringLiteral("● 요청 › 결재 › 만들기 › 받기 · 종결"));

  // c.toggle — 카메라를 모두 빼면 레인 상자 안에 안내, 보내기 막음
  child<QToolButton>(page.get(), QStringLiteral("S5-02-cam-0"))->click();
  child<QToolButton>(page.get(), QStringLiteral("S5-02-cam-1"))->click();
  EXPECT_FALSE(child<QToolButton>(page.get(), QStringLiteral("S5-02-cam-0"))->isChecked());
  EXPECT_FALSE(submit->isEnabled());
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-01-status"))->text(), QStringLiteral("카메라를 하나 이상 고르세요"));
  EXPECT_EQ(page->problem(), QStringLiteral("카메라를 하나 이상 고르세요"));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-06-cams"))->text(), QStringLiteral("0대"));
}

TEST_F(ExportPageTest, FormatMaskWatermarkHandlers) {
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")}, QString());
  auto* submit = child<QPushButton>(page.get(), QStringLiteral("S5-submit"));
  EXPECT_FALSE(submit->isEnabled());
  EXPECT_TRUE(page->problem().contains(QStringLiteral("사유")));
  child<QLineEdit>(page.get(), QStringLiteral("S5-05-reason"))->setText(QStringLiteral("내부 조사"));
  EXPECT_TRUE(submit->isEnabled());

  // toggleWm — 재인코딩 안내(wb · wl · evt)로 바뀐다
  auto* path = child<NoticeBox>(page.get(), QStringLiteral("S5-04-path"));
  EXPECT_EQ(path->head(), QStringLiteral("✓ 리먹스 · 재인코딩 없음"));
  EXPECT_EQ(path->tone(), QStringLiteral("ok"));
  auto* wm = child<QToolButton>(page.get(), QStringLiteral("S5-04-watermark"));
  wm->click();
  EXPECT_TRUE(wm->isChecked());
  EXPECT_EQ(path->head(), QStringLiteral("▲ 재인코딩 필요"));
  EXPECT_EQ(path->tone(), QStringLiteral("warn"));
  EXPECT_TRUE(path->text().contains(QStringLiteral("화질 약간 저하")));
  EXPECT_EQ(page->draft().watermark, Watermark::BurnIn);
  wm->click();
  EXPECT_EQ(path->head(), QStringLiteral("✓ 리먹스 · 재인코딩 없음"));

  // m.pick — 자동 가림은 2단계: 보이되 고를 수 없다(비활성 + 툴팁)
  auto* automask = child<QToolButton>(page.get(), QStringLiteral("S5-04-mask-auto"));
  EXPECT_FALSE(automask->isEnabled());
  EXPECT_EQ(automask->toolTip(), QStringLiteral("2단계 기능"));
  child<QToolButton>(page.get(), QStringLiteral("S5-04-mask-manual"))->click();
  EXPECT_TRUE(page->draft().mask);
  EXPECT_EQ(path->head(), QStringLiteral("▲ 재인코딩 필요"));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-06-path"))->text().left(4), QStringLiteral("재인코딩"));
  child<QToolButton>(page.get(), QStringLiteral("S5-04-mask-none"))->click();
  EXPECT_FALSE(page->draft().mask);

  // f.pick 원본 — 비밀번호 칸이 나오고 가림 · 워터마크 대신 안내 한 줄
  child<QToolButton>(page.get(), QStringLiteral("S5-03-nvb"))->click();
  EXPECT_FALSE(child<QWidget>(page.get(), QStringLiteral("S5-04-mask"))->isVisibleTo(page.get()));
  EXPECT_FALSE(path->isVisibleTo(page.get()));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S5-04-nvb-note"))->isVisibleTo(page.get()));
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-06-path"))->text(), QStringLiteral("원본 묶음"));
  EXPECT_TRUE(child<QLineEdit>(page.get(), QStringLiteral("S5-04-password"))->isVisibleTo(page.get()));
  EXPECT_FALSE(submit->isEnabled());
  EXPECT_TRUE(page->problem().contains(QStringLiteral("비밀번호")));
  child<QLineEdit>(page.get(), QStringLiteral("S5-04-password"))->setText(QStringLiteral("Evidence-2026"));
  EXPECT_TRUE(submit->isEnabled());
  const json body = requestBody(page->draft());
  EXPECT_EQ(body["format"], "nvb_player");
  EXPECT_EQ(body["mask"], false);
  EXPECT_EQ(body["watermark"], "none");
  // f.pick MP4 — 다시 가림 · 워터마크
  child<QToolButton>(page.get(), QStringLiteral("S5-03-mp4"))->click();
  EXPECT_TRUE(child<QWidget>(page.get(), QStringLiteral("S5-04-mask"))->isVisibleTo(page.get()));
  EXPECT_FALSE(child<QLineEdit>(page.get(), QStringLiteral("S5-04-password"))->isVisibleTo(page.get()));
}

TEST_F(ExportPageTest, FormatPickSwitchesApprovalLabelStepsAndSubmit) {
  // 캔버스 f.pick → needApprove = isMp4: MP4 = "필요" · [결재 요청] · 4단계(● 요청), 원본 = "불필요" · [내보내기 시작] · 2단계
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  auto* submit = child<QPushButton>(page.get(), QStringLiteral("S5-submit"));
  auto* approval = child<QLabel>(page.get(), QStringLiteral("S5-06-approval"));
  auto* steps = child<StepRow>(page.get(), QStringLiteral("S5-07-steps"));
  EXPECT_TRUE(page->needsApproval());
  EXPECT_TRUE(approval->text().startsWith(QStringLiteral("필요")));
  EXPECT_EQ(approval->property("tone").toString(), QStringLiteral("warn"));
  EXPECT_EQ(submit->text(), QStringLiteral("결재 요청"));
  EXPECT_EQ(steps->text(), QStringLiteral("● 요청 › 결재 › 만들기 › 받기 · 종결"));

  child<QToolButton>(page.get(), QStringLiteral("S5-03-nvb"))->click();
  EXPECT_FALSE(page->needsApproval());
  EXPECT_EQ(approval->text(), QStringLiteral("불필요"));
  EXPECT_EQ(approval->property("tone").toString(), QStringLiteral("ok"));
  EXPECT_EQ(submit->text(), QStringLiteral("내보내기 시작"));
  EXPECT_EQ(steps->text(), QStringLiteral("만들기 › 받기 · 종결"));

  child<QToolButton>(page.get(), QStringLiteral("S5-03-mp4"))->click();
  EXPECT_EQ(submit->text(), QStringLiteral("결재 요청"));
  EXPECT_EQ(steps->text(), QStringLiteral("● 요청 › 결재 › 만들기 › 받기 · 종결"));

  // 원본으로 보내면 결재 없이 바로 running(캔버스 submit: step = running)
  child<QToolButton>(page.get(), QStringLiteral("S5-03-nvb"))->click();
  child<QLineEdit>(page.get(), QStringLiteral("S5-04-password"))->setText(QStringLiteral("Evidence-2026"));
  ASSERT_TRUE(submit->isEnabled()) << page->problem().toStdString();
  submit->click();
  ASSERT_NE(page->currentTask(), nullptr);
  EXPECT_NE(page->step(), Step::Pending);
  ASSERT_TRUE(waitUntil([&] { return page->step() == Step::Running; }, kWait));
  ASSERT_TRUE(waitUntil([&] { return fx_.created.size() == 1 && !page->currentTask()->job().state.isEmpty(); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return steps->text().startsWith(QStringLiteral("● 만들기")); }, kWait)) << steps->text().toStdString();
  EXPECT_FALSE(page->currentTask()->approval());
  EXPECT_EQ(fx_.created[0]["format"], "nvb_player");
}

TEST_F(ExportPageTest, CameraWithoutExportIsDisabledWithTooltip) {
  // 권한 규칙: EXPORT 없는 카메라는 숨기지 않고 비활성 + 툴팁, 의도로 받아도 고르지 않는다
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1"), QStringLiteral("cam3")});
  auto* denied = child<QToolButton>(page.get(), QStringLiteral("S5-02-cam-1"));
  EXPECT_EQ(denied->text(), QStringLiteral("로비 DomeCam1"));
  EXPECT_FALSE(denied->isEnabled());
  EXPECT_FALSE(denied->isChecked());
  EXPECT_EQ(denied->toolTip(), QStringLiteral("권한: EXPORT 필요"));
  EXPECT_EQ(page->draft().cameras, QStringList{QStringLiteral("cam1")});
}

TEST_F(ExportPageTest, SubmitNeedingApprovalGoesPendingThenRunsAndCompletes) {
  fx_.initial_state = QStringLiteral("awaiting_approval");
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  auto* submit = child<QPushButton>(page.get(), QStringLiteral("S5-submit"));
  EXPECT_TRUE(page->needsApproval());  // MP4
  EXPECT_EQ(submit->text(), QStringLiteral("결재 요청"));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S5-06-approval"))->text().startsWith(QStringLiteral("필요")));
  auto* steps = child<StepRow>(page.get(), QStringLiteral("S5-07-steps"));
  EXPECT_EQ(steps->text(), QStringLiteral("● 요청 › 결재 › 만들기 › 받기 · 종결"));  // draft = 요청 단계

  // submit → step pending: "결재 대기" + [요청 취소], 아래 단추 줄이 바뀐다
  submit->click();
  ASSERT_NE(page->currentTask(), nullptr);
  ASSERT_TRUE(waitUntil([&] { return page->step() == Step::Pending && page->currentTask()->approval(); }, kWait));
  EXPECT_TRUE(child<QWidget>(page.get(), QStringLiteral("S5-pending"))->isVisibleTo(page.get()));
  EXPECT_FALSE(child<QWidget>(page.get(), QStringLiteral("S5-draft"))->isVisibleTo(page.get()));
  ASSERT_TRUE(waitUntil([&] { return steps->text().contains(QStringLiteral("● 결재")); }, kWait)) << steps->text().toStdString();
  EXPECT_TRUE(steps->text().startsWith(QStringLiteral("✓ 요청")));
  ASSERT_EQ(fx_.created.size(), 1);
  EXPECT_EQ(fx_.created[0]["cameras"], json::array({"cam1"}));
  EXPECT_EQ(fx_.created[0]["reason"], "경찰서 제출");
  EXPECT_EQ(fx_.created[0]["purpose"], "investigation");

  // 승인 → running: "서버에서 만드는 중" + [닫기]
  fx_.setState(QStringLiteral("ex1"), "preparing", 0.1);
  ASSERT_TRUE(waitUntil([&] { return page->step() == Step::Running; }, kWait));
  EXPECT_TRUE(child<QWidget>(page.get(), QStringLiteral("S5-running"))->isVisibleTo(page.get()));
  fx_.makeReady(QStringLiteral("ex1"));
  ASSERT_TRUE(waitUntil([&] { return page->currentTask()->phase() == Phase::Done; }, kWait))
      << page->currentTask()->error().toStdString();
  ASSERT_TRUE(waitUntil([&] { return steps->text().contains(QStringLiteral("✓ 받기 · 종결")); }, kWait)) << steps->text().toStdString();
  auto* detail = child<QLabel>(page.get(), QStringLiteral("S5-07-job-detail"));
  EXPECT_TRUE(detail->text().contains(QStringLiteral("SHA-256 일치"))) << detail->text().toStdString();
  EXPECT_TRUE(detail->toolTip().contains(fx_.sha())) << detail->toolTip().toStdString();  // 파일별 무결성 해시
  EXPECT_EQ(child<QLabel>(page.get(), QStringLiteral("S5-07-job-title"))->text(), QStringLiteral("정문 PTZ-01 10-23 14:03 · MP4"));
  EXPECT_EQ(child<StatusLabel>(page.get(), QStringLiteral("S5-07-job-state"))->text(), QStringLiteral("✓ 검증 완료(SHA-256)"));
  EXPECT_TRUE(child<QPushButton>(page.get(), QStringLiteral("S5-07-job-folder"))->isVisibleTo(page.get()));
  // 끝나면 다시 draft(새 내보내기)
  EXPECT_EQ(page->step(), Step::Draft);
}

TEST_F(ExportPageTest, CancelRequestReturnsToDraft) {
  fx_.initial_state = QStringLiteral("awaiting_approval");
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  child<QPushButton>(page.get(), QStringLiteral("S5-submit"))->click();
  ASSERT_TRUE(waitUntil([&] { return page->step() == Step::Pending && !page->currentTask()->job().id.isEmpty(); }, kWait));
  // cancelReq — step = draft, 서버 작업은 DELETE
  child<QPushButton>(page.get(), QStringLiteral("S5-cancel-request"))->click();
  EXPECT_EQ(page->currentTask()->phase(), Phase::Cancelled);
  EXPECT_EQ(page->step(), Step::Draft);
  EXPECT_TRUE(child<QWidget>(page.get(), QStringLiteral("S5-draft"))->isVisibleTo(page.get()));
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs[QStringLiteral("ex1")]["state"] == "cancelled"; }, kWait));
}

TEST_F(ExportPageTest, FailureShowsCauseAndRetry) {
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  child<QPushButton>(page.get(), QStringLiteral("S5-submit"))->click();
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs.contains(QStringLiteral("ex1")); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return page->step() == Step::Running; }, kWait));
  // 진행 중 다시 보내기 막음(캔버스 running 에는 [닫기]만)
  EXPECT_FALSE(child<QWidget>(page.get(), QStringLiteral("S5-draft"))->isVisibleTo(page.get()));
  fx_.jobs[QStringLiteral("ex1")]["error"] = {{"message", "가림 적용 실패 — 원본은 내보내지 않았습니다"}};
  fx_.setState(QStringLiteral("ex1"), "failed");
  auto* retry = child<QPushButton>(page.get(), QStringLiteral("S5-07-job-retry"));
  ASSERT_TRUE(waitUntil([&] { return retry->isVisibleTo(page.get()); }, kWait));
  EXPECT_TRUE(child<QLabel>(page.get(), QStringLiteral("S5-07-job-detail"))->text().contains(QStringLiteral("가림 적용 실패")));
  EXPECT_EQ(child<StatusLabel>(page.get(), QStringLiteral("S5-07-job-state"))->text(), QStringLiteral("✕ 실패"));
  EXPECT_EQ(page->step(), Step::Draft);
  retry->click();
  ASSERT_TRUE(waitUntil([&] { return fx_.created.size() == 2; }, kWait));
  fx_.makeReady(QStringLiteral("ex2"));
  ASSERT_TRUE(waitUntil([&] { return page->currentTask()->phase() == Phase::Done; }, kWait));
}

TEST_F(ExportPageTest, RecentJobsListFromServer) {
  addRequest("old1", "preparing", "op1", "로비 점심");
  fx_.jobs[QStringLiteral("old1")]["progress"] = 0.62;
  addRequest("old2", "failed", "op1", "주차 사고");
  fx_.jobs[QStringLiteral("old2")]["error"] = "가림 적용 실패 — 원본은 내보내지 않음";
  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  ASSERT_TRUE(waitUntil([&] { return page->findChild<StatusLabel*>(QStringLiteral("S5-07-recent-1-state")) != nullptr; }, kWait));
  QStringList states;
  for (int i = 0; i < 2; ++i) states << page->findChild<StatusLabel*>(QStringLiteral("S5-07-recent-%1-state").arg(i))->text();
  EXPECT_TRUE(states.contains(QStringLiteral("◔ 준비 62%"))) << states.join(QLatin1Char('|')).toStdString();
  EXPECT_TRUE(states.contains(QStringLiteral("✕ 실패")));
  EXPECT_FALSE(child<QLabel>(page.get(), QStringLiteral("S5-07-recent-empty"))->isVisibleTo(page.get()));
}

TEST_F(ExportPageTest, RequestsTabHandlersFollowWireframe) {
  addRequest("r1", "awaiting_approval", "kim", "경찰 요청");
  addRequest("r2", "awaiting_approval", "op1", "본인 요청");
  addRequest("r4", "awaiting_approval", "lee", "중복 요청");
  addRequest("r3", "ready", "kim", "열람 요구 처리");
  fx_.jobs[QStringLiteral("r1")]["purpose"] = "investigation";
  fx_.jobs[QStringLiteral("r3")]["kind"] = "subject_request";
  fx_.jobs[QStringLiteral("r3")]["ledger_state"] = "open";
  fx_.jobs[QStringLiteral("r3")]["due_us"] = kT0 + 60 * kMin + 3 * 86400LL * 1'000'000;

  auto page = make();
  openReady(page.get(), {QStringLiteral("cam1")});
  // tabReq
  child<QToolButton>(page.get(), QStringLiteral("S5-tab-requests"))->click();
  EXPECT_EQ(page->tab(), ExportPage::Tab::Requests);
  RequestsPanel* req = page->requests();
  ASSERT_TRUE(waitUntil([&] { return req->findChild<QFrame*>(QStringLiteral("S5-08-card-r1")) != nullptr; }, kWait));
  // 탭 숫자 = 캔버스 waitCount: 내가 결재할 대기만(본인 요청 r2 는 빼고) — 대기 3건 중 2
  EXPECT_EQ(child<QToolButton>(page.get(), QStringLiteral("S5-tab-requests"))->text(), QStringLiteral("반출 요청 2"));
  EXPECT_EQ(req->waitingCount(), 2);
  // 카드 순서: 내가 결재할 대기(r1 · r4) → 그 밖(r3) → 본인 요청(r2) — 서버 순서와 상관없이
  {
    QList<QFrame*> cards;
    for (QFrame* f : req->findChildren<QFrame*>())
      if (f->objectName().startsWith(QStringLiteral("S5-08-card-")) && f->property("card").isValid()) cards << f;
    auto at = [](QFrame* f) { return f->parentWidget()->layout()->indexOf(f); };  // 목록 레이아웃 안 순서 = 위에서 아래
    std::sort(cards.begin(), cards.end(), [&](QFrame* a, QFrame* b) { return at(a) < at(b); });
    QStringList order;
    for (QFrame* f : cards) order << f->objectName().mid(QStringLiteral("S5-08-card-").size());
    EXPECT_EQ(order.size(), 4);
    EXPECT_EQ(order.last(), QStringLiteral("r2")) << order.join(QLatin1Char(',')).toStdString();
    EXPECT_EQ(order.value(2), QStringLiteral("r3")) << order.join(QLatin1Char(',')).toStdString();
  }
  // 카드: 종류 꼬리표 · 요청자 · 카메라 · 구간 · 형식 · 기한
  EXPECT_EQ(child<QLabel>(req, QStringLiteral("S5-08-card-r1-kind"))->text(), QStringLiteral("수사기관 제공"));
  EXPECT_EQ(child<QLabel>(req, QStringLiteral("S5-08-card-r3-kind"))->text(), QStringLiteral("열람 요구"));
  EXPECT_EQ(child<QLabel>(req, QStringLiteral("S5-08-card-r3-due"))->text(), QStringLiteral("기한 10-26 · D-3"));
  EXPECT_EQ(child<StatusLabel>(req, QStringLiteral("S5-08-card-r1-state"))->text(), QStringLiteral("◔ 결재 대기"));
  // 본인 요청 — 결재 단추 대신 안내(캔버스 r.own)
  EXPECT_EQ(req->findChild<QPushButton*>(QStringLiteral("S5-08-card-r2-approve")), nullptr);
  EXPECT_NE(req->findChild<QLabel*>(QStringLiteral("S5-08-card-r2-own")), nullptr);
  EXPECT_FALSE(req->approve(QStringLiteral("r2")));

  // r.approve — 바로 승인, 상태 "✓ 승인 · 나"
  child<QPushButton>(req, QStringLiteral("S5-08-card-r1-approve"))->click();
  ASSERT_TRUE(waitUntil([&] { return !fx_.http.requests("POST", QStringLiteral("/api/v1/exports/r1/approve")).isEmpty(); }, kWait));
  ASSERT_TRUE(waitUntil([&] {
    auto* st = req->findChild<StatusLabel*>(QStringLiteral("S5-08-card-r1-state"));
    return st && st->text() == QStringLiteral("✓ 승인 · 박관제");
  }, kWait));

  // r.askReject → 반려 사유 줄(사유 없으면 [반려 확정] 꺼짐) → clearAsk(그만두기) → 다시 열고 r.reject
  child<QPushButton>(req, QStringLiteral("S5-08-card-r4-reject"))->click();
  EXPECT_EQ(req->ask(), QStringLiteral("rj-r4"));
  auto* ok = child<QPushButton>(req, QStringLiteral("S5-08-card-r4-rj-ok"));
  EXPECT_FALSE(ok->isEnabled());
  child<QPushButton>(req, QStringLiteral("S5-08-card-r4-rj-no"))->click();
  EXPECT_TRUE(req->ask().isEmpty());
  ASSERT_TRUE(waitUntil([&] { return req->findChild<QPushButton*>(QStringLiteral("S5-08-card-r4-reject")) != nullptr; }, kWait));
  child<QPushButton>(req, QStringLiteral("S5-08-card-r4-reject"))->click();
  child<QLineEdit>(req, QStringLiteral("S5-08-card-r4-rj-input"))->setText(QStringLiteral("같은 구간 중복"));
  ok = child<QPushButton>(req, QStringLiteral("S5-08-card-r4-rj-ok"));
  ASSERT_TRUE(ok->isEnabled());
  ok->click();
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs[QStringLiteral("r4")]["state"] == "rejected"; }, kWait));
  EXPECT_EQ(fx_.http.requests("POST", QStringLiteral("/api/v1/exports/r4/reject"))[0].json()["reason"], "같은 구간 중복");
  ASSERT_TRUE(waitUntil([&] {
    auto* st = req->findChild<StatusLabel*>(QStringLiteral("S5-08-card-r4-state"));
    return st && st->text() == QStringLiteral("✕ 반려");
  }, kWait));

  // r.askClose → 확인 줄("▲ 종결하면 …") → r.close
  child<QPushButton>(req, QStringLiteral("S5-08-card-r3-close"))->click();
  EXPECT_EQ(req->ask(), QStringLiteral("cl-r3"));
  EXPECT_EQ(child<StatusLabel>(req, QStringLiteral("S5-08-card-r3-cl-text"))->text(),
            QStringLiteral("▲ 종결하면 더 받을 수 없고 대장이 닫힙니다."));
  // 탭을 바꾸면 확인 줄이 닫힌다(tabNew · tabReq — ask = null)
  child<QToolButton>(page.get(), QStringLiteral("S5-tab-new"))->click();
  EXPECT_TRUE(req->ask().isEmpty());
  child<QToolButton>(page.get(), QStringLiteral("S5-tab-requests"))->click();
  ASSERT_TRUE(waitUntil([&] { return req->findChild<QPushButton*>(QStringLiteral("S5-08-card-r3-close")) != nullptr; }, kWait));
  child<QPushButton>(req, QStringLiteral("S5-08-card-r3-close"))->click();
  child<QPushButton>(req, QStringLiteral("S5-08-card-r3-cl-ok"))->click();
  ASSERT_TRUE(waitUntil([&] { return fx_.jobs[QStringLiteral("r3")]["ledger_state"] == "closed"; }, kWait));
  const json close = fx_.http.requests("POST", QStringLiteral("/api/v1/exports/r3/close"))[0].json();
  EXPECT_EQ(close["method"], "download");
  EXPECT_EQ(close["delivered_us"], kT0 + 60 * kMin);
  ASSERT_TRUE(waitUntil([&] {
    auto* st = req->findChild<StatusLabel*>(QStringLiteral("S5-08-card-r3-state"));
    return st && st->text() == QStringLiteral("■ 종결");
  }, kWait));

  // 증거 보존 보기 → S21 의도(승인돼 받을 수 있는 r1 은 아직 준비 전이라 없음 — 새 준비 완료 요청으로)
  addRequest("r5", "ready", "kim", "보험");
  fx_.jobs[QStringLiteral("r5")]["ledger_state"] = "open";
  req->reload();
  ASSERT_TRUE(waitUntil([&] { return req->findChild<QPushButton*>(QStringLiteral("S5-08-card-r5-evidence")) != nullptr; }, kWait));
  QSignalSpy intent(page.get(), &ExportPage::intentRequested);
  child<QPushButton>(req, QStringLiteral("S5-08-card-r5-evidence"))->click();
  ASSERT_EQ(intent.size(), 1);
  EXPECT_EQ(intent[0][0].toString(), QStringLiteral("bookmark.list"));

  // 거름
  ASSERT_TRUE(waitUntil([&] { return req->jobs().size() == 5 && req->waitingCount() == 0; }, kWait));
  req->setFilter(RequestFilter::Closed);
  EXPECT_NE(req->findChild<QFrame*>(QStringLiteral("S5-08-card-r3")), nullptr);
  EXPECT_EQ(req->findChild<QFrame*>(QStringLiteral("S5-08-card-r1")), nullptr);
  req->setFilter(RequestFilter::Waiting);
  EXPECT_NE(req->findChild<QFrame*>(QStringLiteral("S5-08-card-r2")), nullptr);
  EXPECT_EQ(req->findChild<QFrame*>(QStringLiteral("S5-08-card-r3")), nullptr);
}

TEST_F(ExportPageTest, RequestsWithoutPermissionAreDisabledWithTooltip) {
  can_approve_ = false;
  can_request_ = false;
  addRequest("r1", "awaiting_approval", "kim", "x");
  addRequest("r3", "ready", "kim", "y");
  fx_.jobs[QStringLiteral("r3")]["kind"] = "subject_request";
  fx_.jobs[QStringLiteral("r3")]["ledger_state"] = "open";
  auto page = make();
  page->showTab(ExportPage::Tab::Requests);
  RequestsPanel* req = page->requests();
  ASSERT_TRUE(waitUntil([&] { return req->findChild<QPushButton*>(QStringLiteral("S5-08-card-r1-approve")) != nullptr; }, kWait));
  auto* approve = req->findChild<QPushButton*>(QStringLiteral("S5-08-card-r1-approve"));
  EXPECT_FALSE(approve->isEnabled());
  EXPECT_EQ(approve->toolTip(), QStringLiteral("권한: export.approve 필요"));
  EXPECT_FALSE(req->findChild<QPushButton*>(QStringLiteral("S5-08-card-r1-reject"))->isEnabled());
  EXPECT_FALSE(req->approve(QStringLiteral("r1")));
  EXPECT_FALSE(req->askReject(QStringLiteral("r1")));
  // 열람 요구 종결은 request.manage
  auto* close = req->findChild<QPushButton*>(QStringLiteral("S5-08-card-r3-close"));
  ASSERT_NE(close, nullptr);
  EXPECT_FALSE(close->isEnabled());
  EXPECT_EQ(close->toolTip(), QStringLiteral("권한: request.manage 필요"));
  EXPECT_FALSE(req->askClose(QStringLiteral("r3")));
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
