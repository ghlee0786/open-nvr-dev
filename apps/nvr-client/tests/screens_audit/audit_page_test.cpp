// 감사(S20) 화면 시험 — 가짜 감사 서버로 캔버스 DCLogic 핸들러(t.pick · toggleFail · r.pick · verify)와 같은 상태 전환,
// [필터 풀기] · 기간 · CSV 내려받기(.sig) · 화면 상태(불러오는 중 · 빈 · 오류 · 권한 없음 · 서버 준비 중 · 서버 전환 중) ·
// 세션(감사자 이름 · 직무 분리) · 설치(audit.view 가 있을 때만 설정 목록에)를 본다.
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QHeaderView>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/audit/audit_page.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "screens_audit/audit_fixture.h"
#include "support/qt_test_util.h"
#include "ui/help_button.h"
#include "ui/kit/data_table.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::audit;
namespace fx = nvr::client::test::audit;
using nvr::client::test::waitUntil;
using nlohmann::json;
using SState = ui::kit::ScreenState::State;

namespace {

class AuditPageTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(srv_.start(&rest_));
  }

  std::unique_ptr<AuditPage> page(bool wait_ready = true, net::SessionManager* session = nullptr) {
    AuditPage::Deps d;
    d.rest = session ? session->rest() : &rest_;
    d.session = session;
    d.zone = fx::seoul();
    d.now_us = fx::nowUs();
    d.pick_save_path = [this](const QString&) { return save_path_; };
    auto p = std::make_unique<AuditPage>(std::move(d));
    p->resize(1440, 828);
    p->show();
    if (wait_ready) {
      EXPECT_TRUE(waitUntil([&] { return state(p.get())->state() == SState::Ready && !p->rows().isEmpty(); }, 10000));
      EXPECT_TRUE(waitUntil([&] { return p->verifyState().kind != Verify::Kind::None; }, 10000));
    }
    return p;
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const char* name) {
    T* w = root->findChild<T*>(QString::fromLatin1(name));
    EXPECT_NE(w, nullptr) << name;
    return w;
  }
  static ui::kit::ScreenState* state(QWidget* p) { return find<ui::kit::ScreenState>(p, "S20-state"); }
  static QString text(QWidget* p, const char* name) { return find<QLabel>(p, name)->text(); }
  static int tableRows(QWidget* p) { return find<ui::kit::DataTable>(p, "S20-01-table")->model()->rowCount(); }
  static QString cell(QWidget* p, int r, int c) {
    auto* t = find<ui::kit::DataTable>(p, "S20-01-table");
    return t->model()->index(r, c).data().toString();
  }
  // 마지막 목록 요청의 질의 값(체인 검증 요청 — action=audit.verify — 은 뺀다)
  QString lastListParam(const char* key) const {
    QString out = QStringLiteral("<없음>");
    for (const auto& r : srv_.http.requests("GET", QStringLiteral("/api/v1/audit")))
      if (r.query.queryItemValue(QStringLiteral("action")).isEmpty()) out = r.query.queryItemValue(QString::fromLatin1(key));
    return out;
  }
  int listRequests(const QString& category) const {
    int n = 0;
    for (const auto& r : srv_.http.requests("GET", QStringLiteral("/api/v1/audit")))
      if (r.query.queryItemValue(QStringLiteral("action")).isEmpty() && r.query.queryItemValue(QStringLiteral("category")) == category)
        ++n;
    return n;
  }

  fx::AuditServer srv_;
  net::RestClient rest_;
  QString save_path_;
};

}  // namespace

TEST_F(AuditPageTest, LoadsCanvasInitialState) {
  auto p = page();
  EXPECT_EQ(p->objectName(), QStringLiteral("S20"));
  EXPECT_EQ(text(p.get(), "S20-badge"), QStringLiteral("조회 전용"));
  EXPECT_EQ(p->tab(), Tab::Log);
  EXPECT_TRUE(find<QPushButton>(p.get(), "S20-tab-log")->isChecked());
  EXPECT_EQ(text(p.get(), "S20-01-title"), QStringLiteral("감사 로그"));
  EXPECT_EQ(text(p.get(), "S20-01-count"), QStringLiteral("11건"));
  EXPECT_EQ(tableRows(p.get()), 11);
  EXPECT_EQ(cell(p.get(), 0, 0), QStringLiteral("10-23 14:31:02"));
  EXPECT_EQ(cell(p.get(), 0, 5), QStringLiteral("✕ 실패"));  // 캔버스 1행
  EXPECT_EQ(cell(p.get(), 1, 3), QStringLiteral("내보내기 · 암호화 원본"));
  EXPECT_EQ(cell(p.get(), 10, 3), QStringLiteral("장애 조치 A→B"));
  EXPECT_FALSE(find(p.get(), "S20-who")->isVisible());  // 세션 없음 — 이름 없음
  EXPECT_EQ(find<QLineEdit>(p.get(), "S20-01-period")->text(), QStringLiteral("2026-10-17 ~ 2026-10-23"));
  // 서버 마지막 자동 검증 = 캔버스 "✓ 체인 검증 통과 · 48,213행 · 14:30 검증"
  EXPECT_EQ(text(p.get(), "S20-02-status"), QStringLiteral("✓ 체인 검증 통과"));
  EXPECT_EQ(text(p.get(), "S20-02-sub"), QStringLiteral("48,213행 · 14:30 검증"));
  // 처음 고른 행 = 0(캔버스 sel: 0) → 상세 · 사슬
  EXPECT_EQ(p->selected(), 0);
  EXPECT_TRUE(find(p.get(), "S20-03-detail")->isVisible());
  EXPECT_FALSE(find(p.get(), "S20-03-none")->isVisible());
  EXPECT_EQ(text(p.get(), "S20-03-v-1"), QStringLiteral("park.op · 10.0.1.23"));
  EXPECT_TRUE(find(p.get(), "S20-03-v-1")->isVisible());
  EXPECT_EQ(text(p.get(), "S20-03-k-0"), QStringLiteral("시각"));
  // 상세 = 캔버스처럼 열 7개 · 표와 같은 글(전체 시각 · 행위 코드는 툴팁)
  EXPECT_EQ(text(p.get(), "S20-03-v-0"), QStringLiteral("10-23 14:31:02"));
  EXPECT_EQ(find(p.get(), "S20-03-v-0")->toolTip(), QStringLiteral("2026-10-23 14:31:02"));
  EXPECT_EQ(text(p.get(), "S20-03-v-3"), QStringLiteral("재생"));
  EXPECT_EQ(find(p.get(), "S20-03-v-3")->toolTip(), QStringLiteral("playback.view"));
  EXPECT_EQ(text(p.get(), "S20-03-k-6"), QStringLiteral("사유 · 세부"));
  EXPECT_EQ(p->findChild<QLabel*>(QStringLiteral("S20-03-v-7")), nullptr);
  EXPECT_EQ(text(p.get(), "S20-03-seq"), QStringLiteral("#48,213"));
  EXPECT_EQ(text(p.get(), "S20-03-prev"), shortHash(qs(fx::hexOf(48212))));
  EXPECT_EQ(text(p.get(), "S20-03-self"), shortHash(qs(fx::hexOf(48213))));
  EXPECT_EQ(text(p.get(), "S20-03-verify"), QStringLiteral("✓ 일치"));
  // 조회 조건: 기간 [10-17 0시, 10-24 0시) · 분류 없음
  const auto reqs = srv_.http.requests("GET", QStringLiteral("/api/v1/audit"));
  bool saw = false;
  for (const auto& r : reqs) {
    if (!r.query.queryItemValue(QStringLiteral("action")).isEmpty()) continue;
    saw = true;
    EXPECT_EQ(r.query.queryItemValue(QStringLiteral("from")).toLongLong(), fx::kst(2026, 10, 17, 0, 0));
    EXPECT_EQ(r.query.queryItemValue(QStringLiteral("to")).toLongLong(), fx::kst(2026, 10, 24, 0, 0));
    EXPECT_FALSE(r.query.hasQueryItem(QStringLiteral("category")));
  }
  EXPECT_TRUE(saw);
  // S20-04 처리 안내 — 고치거나 처리하는 버튼이 없다
  EXPECT_EQ(text(p.get(), "S20-04-where"), QStringLiteral("S5 내보내기 · S23 녹화 다운로드 · S21 증거 보존"));
  EXPECT_EQ(find(p.get(), "S20-04")->findChildren<QPushButton*>().size(), 0);
  // 사용자 콤보는 받은 행의 이름으로 채운다
  EXPECT_GE(find<QComboBox>(p.get(), "S20-01-user")->findData(QStringLiteral("park.op")), 1);
}

// t.pick — tab = k, sel = 0. 대장은 서버 분류 조건으로 다시 받는다.
TEST_F(AuditPageTest, TabPickSwitchesLedger) {
  auto p = page();
  p->selectRow(4);
  QTest::mouseClick(find<QPushButton>(p.get(), "S20-tab-view"), Qt::LeftButton);
  EXPECT_EQ(p->tab(), Tab::View);
  EXPECT_EQ(p->selected(), 0);
  EXPECT_TRUE(find<QPushButton>(p.get(), "S20-tab-view")->isChecked());
  EXPECT_FALSE(find<QPushButton>(p.get(), "S20-tab-log")->isChecked());
  EXPECT_EQ(text(p.get(), "S20-01-title"), QStringLiteral("열람 대장"));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), "S20-01-count") == QStringLiteral("2건"); }, 10000))
      << text(p.get(), "S20-01-count").toStdString();
  EXPECT_EQ(listRequests(QStringLiteral("view")), 1);
  EXPECT_EQ(find<ui::kit::DataTable>(p.get(), "S20-01-table")->model()->headerData(4, Qt::Horizontal).toString(),
            QStringLiteral("시청 시간"));
  EXPECT_EQ(cell(p.get(), 1, 4), QStringLiteral("6분 40초"));
  EXPECT_FALSE(find<QComboBox>(p.get(), "S20-01-category")->isEnabled());  // 대장은 분류가 정해져 있다
  bool help = false;
  for (auto* h : p->findChildren<ui::HelpButton*>()) help |= h->property("nvrId").toString() == QStringLiteral("S20-01-help");
  EXPECT_TRUE(help);

  p->setTab(Tab::Export);
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), "S20-01-count") == QStringLiteral("3건"); }, 10000));
  EXPECT_EQ(cell(p.get(), 0, 5), QStringLiteral("✓ 제공됨"));
  EXPECT_EQ(cell(p.get(), 1, 5), QStringLiteral("! 결재 대기 · D-8"));
  EXPECT_EQ(text(p.get(), "S20-03-v-1"), QStringLiteral("EX-1023-03"));

  p->setTab(Tab::Destroy);
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), "S20-01-count") == QStringLiteral("2건"); }, 10000));
  EXPECT_EQ(cell(p.get(), 0, 1), QStringLiteral("2026-09-22"));
  EXPECT_EQ(listRequests(QStringLiteral("retention")), 1);

  p->setTab(Tab::Log);
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), "S20-01-count") == QStringLiteral("11건"); }, 10000));
  EXPECT_TRUE(find<QComboBox>(p.get(), "S20-01-category")->isEnabled());
}

// toggleFail — 실패 · 반려만. 고른 행이 걸러지면 상세 대신 "행을 고르면 상세가 보입니다".
TEST_F(AuditPageTest, ToggleFailFiltersRowsAndDetail) {
  auto p = page();
  p->selectRow(1);  // ✓ 성공 행
  auto* fail = find<QPushButton>(p.get(), "S20-01-fail");
  QTest::mouseClick(fail, Qt::LeftButton);
  EXPECT_TRUE(p->failOnly());
  EXPECT_TRUE(fail->isChecked());
  // 감사 로그 탭은 서버가 거른다(V4) — 다시 받은 뒤에 센다
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), "S20-01-count") == QStringLiteral("3건 · 실패 · 반려만"); }, 10000))
      << text(p.get(), "S20-01-count").toStdString();
  EXPECT_EQ(tableRows(p.get()), 3);
  EXPECT_FALSE(find(p.get(), "S20-03-detail")->isVisible());
  EXPECT_TRUE(find(p.get(), "S20-03-none")->isVisible());
  EXPECT_EQ(text(p.get(), "S20-03-none"), QStringLiteral("행을 고르면 상세가 보입니다"));
  for (int r = 0; r < 3; ++r) EXPECT_TRUE(cell(p.get(), r, 5).startsWith(QStringLiteral("✕")));
  QTest::mouseClick(fail, Qt::LeftButton);
  EXPECT_FALSE(p->failOnly());
  ASSERT_TRUE(waitUntil([&] { return tableRows(p.get()) == 11; }, 10000));
  EXPECT_TRUE(find(p.get(), "S20-03-detail")->isVisible());
  EXPECT_EQ(p->selected(), 1);
}

// V4 · R8.12: 감사 로그 탭의 「실패 · 반려만」 은 서버에 result=failed,denied 로 묻는다 — 받은 1000행 안에서만 거르지 않는다
TEST_F(AuditPageTest, FailOnlyAsksServerOnLogTab) {
  auto p = page();
  EXPECT_EQ(lastListParam("result"), QString());
  auto* fail = find<QPushButton>(p.get(), "S20-01-fail");
  QTest::mouseClick(fail, Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return lastListParam("result") == QStringLiteral("failed,denied"); }, 10000)) << lastListParam("result").toStdString();
  ASSERT_TRUE(waitUntil([&] { return tableRows(p.get()) == 3; }, 10000));
  QTest::mouseClick(fail, Qt::LeftButton);
  ASSERT_TRUE(waitUntil([&] { return lastListParam("result").isEmpty() && tableRows(p.get()) == 11; }, 10000));
}

// V4 · R8.12: 조건 결합(모두 · 하나라도)과 정렬 머리글(시각 · 사용자 · 분류 · 행위 · 결과)이 서버 질의 인자로 간다
TEST_F(AuditPageTest, MatchAndSortHeaderGoToServer) {
  auto p = page();
  auto* match = find<QComboBox>(p.get(), "S20-01-match");
  ASSERT_NE(match, nullptr);
  EXPECT_EQ(match->currentData().toString(), QStringLiteral("all"));
  match->setCurrentIndex(match->findData(QStringLiteral("any")));
  emit match->activated(match->currentIndex());
  ASSERT_TRUE(waitUntil([&] { return lastListParam("match") == QStringLiteral("any"); }, 10000)) << lastListParam("match").toStdString();

  auto* table = find<ui::kit::DataTable>(p.get(), "S20-01-table");
  QHeaderView* head = table->horizontalHeader();
  emit head->sectionClicked(3);  // 행위
  ASSERT_TRUE(waitUntil([&] { return lastListParam("sort") == QStringLiteral("action") && lastListParam("order") == QStringLiteral("desc"); }, 10000));
  emit head->sectionClicked(3);  // 같은 열 — 방향만 바꾼다
  ASSERT_TRUE(waitUntil([&] { return lastListParam("order") == QStringLiteral("asc"); }, 10000));
  EXPECT_TRUE(head->isSortIndicatorShown());
  EXPECT_EQ(head->sortIndicatorSection(), 3);
  EXPECT_EQ(head->sortIndicatorOrder(), Qt::AscendingOrder);
  emit head->sectionClicked(4);  // 대상 — 서버가 정렬하지 않는 열은 그대로
  QTest::qWait(200);
  EXPECT_EQ(lastListParam("sort"), QStringLiteral("action"));
  EXPECT_EQ(lastListParam("match"), QStringLiteral("any"));  // 정렬해도 조건 결합은 남는다
}

// r.pick — 행을 고르면 상세 · 사슬. 표의 현재 행을 바꿔도 같다.
TEST_F(AuditPageTest, RowPickShowsDetailAndChain) {
  auto p = page();
  auto* table = find<ui::kit::DataTable>(p.get(), "S20-01-table");
  table->setCurrentIndex(table->model()->index(3, 2));
  EXPECT_EQ(p->selected(), 3);
  EXPECT_EQ(text(p.get(), "S20-03-v-1"), QStringLiteral("choi.op · 10.0.1.24"));
  EXPECT_EQ(text(p.get(), "S20-03-v-5"), QStringLiteral("✕ 실패"));
  EXPECT_EQ(text(p.get(), "S20-03-seq"), QStringLiteral("#48,210"));
  p->selectRow(10);  // 가장 오래된 행 — 앞 행이 조회 범위 밖
  EXPECT_EQ(text(p.get(), "S20-03-seq"), QStringLiteral("#48,203"));
  EXPECT_EQ(text(p.get(), "S20-03-prev"), QStringLiteral("—"));
  EXPECT_EQ(table->currentIndex().row(), 10);
  p->selectRow(99);  // 없는 행은 무시
  EXPECT_EQ(p->selected(), 10);
}

// verify — 검증 중(버튼 잠김 · 두 번 눌러도 한 번 · 진행 "n / N") → 통과 "방금 검증"
TEST_F(AuditPageTest, VerifyRunsThenPasses) {
  srv_.verify_delay_ms = 300;
  auto p = page();
  auto* btn = find<QPushButton>(p.get(), "S20-02-verify");
  QTest::mouseClick(btn, Qt::LeftButton);
  EXPECT_EQ(p->verifyState().kind, Verify::Kind::Running);
  EXPECT_EQ(text(p.get(), "S20-02-status"), QStringLiteral("○ 검증 중…"));
  // 캔버스 "○ 검증 중… 31,200 / 48,213" — 아는 마지막 행(48,213)까지 2만 행씩 나눠 검증하며 진행 수를 올린다
  EXPECT_EQ(text(p.get(), "S20-02-sub"), QStringLiteral("0 / 48,213"));
  EXPECT_EQ(find<QLabel>(p.get(), "S20-02-status")->accessibleName(), QStringLiteral("○ 검증 중… 0 / 48,213"));
  EXPECT_FALSE(btn->isEnabled());
  p->verify();  // 검증 중이면 무시(캔버스: if run return)
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), "S20-02-sub") == QStringLiteral("20,000 / 48,213"); }, 10000))
      << text(p.get(), "S20-02-sub").toStdString();
  EXPECT_EQ(text(p.get(), "S20-02-status"), QStringLiteral("○ 검증 중…"));
  EXPECT_EQ(find<QLabel>(p.get(), "S20-02-status")->accessibleName(), QStringLiteral("○ 검증 중… 20,000 / 48,213"));
  EXPECT_FALSE(btn->isEnabled());
  ASSERT_TRUE(waitUntil([&] { return p->verifyState().kind == Verify::Kind::Ok; }, 10000));
  EXPECT_EQ(text(p.get(), "S20-02-status"), QStringLiteral("✓ 체인 검증 통과"));
  EXPECT_EQ(text(p.get(), "S20-02-sub"), QStringLiteral("48,215행 · 방금 검증"));
  EXPECT_TRUE(btn->isEnabled());
  const auto posts = srv_.http.requests("POST", QStringLiteral("/api/v1/audit/verify"));
  ASSERT_EQ(posts.size(), 3);  // {0,20000} {20001,40000} {40001,끝}
  EXPECT_FALSE(posts[0].json().contains("from_seq"));
  EXPECT_EQ(posts[0].json()["to_seq"], 20000);
  EXPECT_EQ(posts[1].json()["from_seq"], 20001);
  EXPECT_EQ(posts[2].json()["from_seq"], 40001);
  EXPECT_FALSE(posts[2].json().contains("to_seq"));
}

TEST_F(AuditPageTest, VerifyBrokenMarksRowsAfterFirstBad) {
  srv_.verify_bad = 48211;
  auto p = page();
  p->verify();
  ASSERT_TRUE(waitUntil([&] { return p->verifyState().kind == Verify::Kind::Broken; }, 10000));
  EXPECT_EQ(text(p.get(), "S20-02-status"), QStringLiteral("✕ 체인 끊김"));
  EXPECT_EQ(text(p.get(), "S20-02-sub"), QStringLiteral("처음 어긋난 행 #48,211 · 방금 검증"));
  EXPECT_EQ(find<QLabel>(p.get(), "S20-02-status")->property("tone").toString(), QStringLiteral("bad"));
  EXPECT_TRUE(text(p.get(), "S20-03-verify").startsWith(QStringLiteral("✕ 불일치")));  // 48213 ≥ 48211
  p->selectRow(5);  // 48208
  EXPECT_EQ(text(p.get(), "S20-03-verify"), QStringLiteral("✓ 일치"));
}

TEST_F(AuditPageTest, VerifyRequestFailureShowsCause) {
  srv_.verify_status = 404;
  auto p = page();
  p->verify();
  ASSERT_TRUE(waitUntil([&] { return p->verifyState().kind == Verify::Kind::Failed; }, 10000));
  EXPECT_EQ(text(p.get(), "S20-02-status"), QStringLiteral("✕ 검증 요청 실패"));
  EXPECT_EQ(text(p.get(), "S20-02-sub"), QStringLiteral("서버 준비 중 — POST /api/v1/audit/verify"));
  EXPECT_TRUE(find<QPushButton>(p.get(), "S20-02-verify")->isEnabled());  // 다시 시도할 수 있다
}

// 빈 상태 — "조건에 맞는 기록이 없습니다" + [필터 풀기]
TEST_F(AuditPageTest, EmptyStateClearsFilters) {
  auto p = page();
  auto* user = find<QComboBox>(p.get(), "S20-01-user");
  srv_.log = json::array();
  user->setCurrentIndex(user->findData(QStringLiteral("park.op")));
  emit user->activated(user->currentIndex());
  auto* stack = find(p.get(), "S20-01-card")->findChild<QStackedWidget*>();
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), "S20-01-count") == QStringLiteral("0건"); }, 10000));
  EXPECT_EQ(stack->currentWidget()->objectName(), QStringLiteral("S20-01-empty"));
  EXPECT_EQ(text(p.get(), "S20-01-empty-title"), QStringLiteral("조건에 맞는 기록이 없습니다"));
  EXPECT_TRUE(find(p.get(), "S20-03-none")->isVisible());
  bool user_query = false;
  for (const auto& r : srv_.http.requests("GET", QStringLiteral("/api/v1/audit")))
    user_query |= r.query.queryItemValue(QStringLiteral("user")) == QStringLiteral("park.op");
  EXPECT_TRUE(user_query);

  // 기간도 좁혀 둔다 — [필터 풀기]는 안내 글("기간 · 사용자 · 분류를 넓혀 보세요")대로 기간도 기본 7일로 되돌린다
  ASSERT_TRUE(p->setPeriod(QStringLiteral("2026-10-01 ~ 2026-10-02")));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), "S20-01-count") == QStringLiteral("0건"); }, 10000));
  srv_.log = fx::canvasLog();
  p->toggleFail();
  // 감사 로그 탭의 「실패 · 반려만」 은 서버에 묻는다(V4) — 그 요청이 닿은 뒤에 요청 기록을 비운다
  ASSERT_TRUE(waitUntil([&] { return lastListParam("result") == QStringLiteral("failed,denied"); }, 10000));
  srv_.http.clearRequests();
  QTest::mouseClick(find<QPushButton>(p.get(), "S20-01-clear"), Qt::LeftButton);
  EXPECT_FALSE(p->failOnly());
  EXPECT_EQ(user->currentIndex(), 0);
  EXPECT_EQ(find<QLineEdit>(p.get(), "S20-01-period")->text(), QStringLiteral("2026-10-17 ~ 2026-10-23"));
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), "S20-01-count") == QStringLiteral("11건"); }, 10000));
  EXPECT_EQ(stack->currentWidget()->objectName(), QStringLiteral("S20-01-table"));
  int cleared = 0;
  for (const auto& r : srv_.http.requests("GET", QStringLiteral("/api/v1/audit"))) {
    if (r.query.hasQueryItem(QStringLiteral("action"))) continue;
    ++cleared;
    EXPECT_EQ(r.query.queryItemValue(QStringLiteral("from")).toLongLong(), fx::kst(2026, 10, 17, 0, 0));
    EXPECT_FALSE(r.query.hasQueryItem(QStringLiteral("user")));
  }
  EXPECT_EQ(cleared, 1);
}

TEST_F(AuditPageTest, CategoryFilterQueriesServer) {
  auto p = page();
  auto* cat = find<QComboBox>(p.get(), "S20-01-category");
  cat->setCurrentIndex(cat->findText(QStringLiteral("인증")));
  emit cat->activated(cat->currentIndex());
  ASSERT_TRUE(waitUntil([&] { return text(p.get(), "S20-01-count") == QStringLiteral("1건"); }, 10000));
  EXPECT_EQ(listRequests(QStringLiteral("auth")), 1);
  EXPECT_EQ(cell(p.get(), 0, 3), QStringLiteral("로그인"));
}

TEST_F(AuditPageTest, PeriodEditReloadsAndRejectsBadText) {
  auto p = page();
  auto* period = find<QLineEdit>(p.get(), "S20-01-period");
  EXPECT_FALSE(p->setPeriod(QStringLiteral("2026-10-23 ~ 2026-10-01")));
  EXPECT_EQ(period->property("state").toString(), QStringLiteral("error"));
  EXPECT_TRUE(period->toolTip().startsWith(QStringLiteral("✕")));
  srv_.http.clearRequests();
  ASSERT_TRUE(p->setPeriod(QStringLiteral("2026-10-01 ~ 2026-10-23")));
  EXPECT_TRUE(period->property("state").toString().isEmpty());
  ASSERT_TRUE(waitUntil([&] { return !srv_.http.requests("GET", QStringLiteral("/api/v1/audit")).isEmpty(); }, 10000));
  EXPECT_EQ(srv_.http.requests("GET", QStringLiteral("/api/v1/audit")).front().query.queryItemValue(QStringLiteral("from")).toLongLong(),
            fx::kst(2026, 10, 1, 0, 0));
}

// [CSV 내려받기] — 같은 조건으로 받아 SHA-256 을 맞춰 보고 .sig(해시 · 체크포인트)를 함께 쓴다
TEST_F(AuditPageTest, CsvDownloadWritesFileAndSig) {
  QTemporaryDir dir;
  save_path_ = dir.filePath(QStringLiteral("audit.csv"));
  auto p = page();
  QTest::mouseClick(find<QPushButton>(p.get(), "S20-02-csv"), Qt::LeftButton);
  auto* st = find<QLabel>(p.get(), "S20-02-csv-state");
  ASSERT_TRUE(waitUntil([&] { return st->text().startsWith(QStringLiteral("✓")); }, 10000)) << st->text().toStdString();
  EXPECT_EQ(st->text(), QStringLiteral("✓ 내려받음 · 2행 · SHA-256 일치 · .sig"));
  QFile csv(save_path_);
  ASSERT_TRUE(csv.open(QIODevice::ReadOnly));
  EXPECT_EQ(csv.readAll(), srv_.csv);
  QFile sig(save_path_ + QStringLiteral(".sig"));
  ASSERT_TRUE(sig.open(QIODevice::ReadOnly));
  const auto j = parseJson(sig.readAll());
  ASSERT_TRUE(j.has_value());
  EXPECT_EQ((*j)["sha256"], QCryptographicHash::hash(srv_.csv, QCryptographicHash::Sha256).toHex().toStdString());
  EXPECT_EQ((*j)["checkpoint"]["seq"], 48000);
  const auto req = srv_.http.requests("GET", QStringLiteral("/api/v1/audit/export"));
  ASSERT_EQ(req.size(), 1);
  EXPECT_EQ(req.front().header("authorization"), QByteArrayLiteral("Bearer tok-aud"));
  EXPECT_EQ(req.front().query.queryItemValue(QStringLiteral("from")).toLongLong(), fx::kst(2026, 10, 17, 0, 0));
}

TEST_F(AuditPageTest, CsvHashMismatchIsNotSaved) {
  QTemporaryDir dir;
  save_path_ = dir.filePath(QStringLiteral("audit.csv"));
  srv_.csv_sha = QByteArrayLiteral("00");
  auto p = page();
  p->downloadCsv();
  auto* st = find<QLabel>(p.get(), "S20-02-csv-state");
  ASSERT_TRUE(waitUntil([&] { return st->text().startsWith(QStringLiteral("✕")); }, 10000));
  EXPECT_EQ(st->property("tone").toString(), QStringLiteral("bad"));
  EXPECT_FALSE(QFile::exists(save_path_));
}

TEST_F(AuditPageTest, CsvCancelledPickDoesNothing) {
  auto p = page();
  save_path_.clear();
  p->downloadCsv();
  EXPECT_TRUE(srv_.http.requests("GET", QStringLiteral("/api/v1/audit/export")).isEmpty());
  EXPECT_FALSE(find<QLabel>(p.get(), "S20-02-csv-state")->isVisible());
}

// ---------------------------------------------------------------- 화면 상태

TEST_F(AuditPageTest, ForbiddenIsNoPermissionCard) {
  srv_.list_status = 403;
  auto p = page(false);
  ASSERT_TRUE(waitUntil([&] { return state(p.get())->state() == SState::NoPermission; }, 10000));
  EXPECT_EQ(state(p.get())->property("screenState").toString(), QStringLiteral("no_permission"));
}

TEST_F(AuditPageTest, MissingEndpointIsServerPending) {
  srv_.list_status = 404;
  auto p = page(false);
  ASSERT_TRUE(waitUntil([&] { return state(p.get())->state() == SState::ServerPending; }, 10000));
}

TEST_F(AuditPageTest, ErrorThenRetry) {
  srv_.list_status = 500;
  auto p = page(false);
  ASSERT_TRUE(waitUntil([&] { return state(p.get())->state() == SState::Error; }, 10000));
  srv_.list_status = 200;
  emit state(p.get())->retryRequested();
  ASSERT_TRUE(waitUntil([&] { return state(p.get())->state() == SState::Ready && tableRows(p.get()) == 11; }, 10000));
}

TEST_F(AuditPageTest, LoadingFirst) {
  auto p = page(false);
  EXPECT_EQ(state(p.get())->state(), SState::Loading);
  ASSERT_TRUE(waitUntil([&] { return state(p.get())->state() == SState::Ready; }, 10000));
}

// ---------------------------------------------------------------- 세션(감사자 · 직무 분리 · 서버 전환)

// 감사자(audit.view 하나) 로그인 — 머리 "jung.audit · 감사자"(캔버스) · 탭 · 검증 · 내려받기 켜짐
TEST_F(AuditPageTest, AuditorSessionShowsNameAndEnablesTabs) {
  net::SessionManager session;
  fx::AuditServer srv;
  ASSERT_TRUE(srv.startSession(&session));
  ASSERT_TRUE(waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, 10000));
  auto p = page(true, &session);
  EXPECT_TRUE(p->permitted());
  EXPECT_EQ(text(p.get(), "S20-who"), QStringLiteral("jung.audit · 감사자"));
  EXPECT_TRUE(find(p.get(), "S20-who")->isVisible());
  for (const char* t : {"S20-tab-log", "S20-tab-view", "S20-tab-exp", "S20-tab-del"}) EXPECT_TRUE(find(p.get(), t)->isEnabled()) << t;
  EXPECT_TRUE(find(p.get(), "S20-02-verify")->isEnabled());
  EXPECT_TRUE(find(p.get(), "S20-02-csv")->isEnabled());
  EXPECT_FALSE(find(p.get(), "S20-failover")->isVisible());
  EXPECT_EQ(tableRows(p.get()), 11);
  // 다른 권한이 더 있어도 코드 글(audit.view)은 보이지 않는다
  EXPECT_FALSE(text(p.get(), "S20-who").contains(QStringLiteral("audit.view")));
}

// 직무 분리 — 시스템관리자(audit.view 없음)는 권한 없음 카드만 · 이름 없음 · 탭 · 검증 · 내려받기 잠김 · 조회도 하지 않는다
TEST_F(AuditPageTest, SysadminSessionIsSeparated) {
  net::SessionManager session;
  fx::AuditServer srv;
  srv.login_user = "admin";
  srv.login_permissions = json::array({"user.manage", "camera.manage", "system.config"});
  ASSERT_TRUE(srv.startSession(&session));
  ASSERT_TRUE(waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, 10000));
  auto p = page(false, &session);
  EXPECT_FALSE(p->permitted());
  EXPECT_EQ(state(p.get())->state(), SState::NoPermission);
  EXPECT_FALSE(find(p.get(), "S20-who")->isVisible());
  for (const char* t : {"S20-tab-log", "S20-tab-view", "S20-tab-exp", "S20-tab-del"}) EXPECT_FALSE(find(p.get(), t)->isEnabled()) << t;
  EXPECT_FALSE(find(p.get(), "S20-02-verify")->isEnabled());
  EXPECT_EQ(find(p.get(), "S20-02-csv")->toolTip(), QStringLiteral("권한: audit.view 필요"));
  p->verify();
  p->setTab(Tab::Export);
  EXPECT_EQ(p->tab(), Tab::Log);
  QCoreApplication::processEvents();
  EXPECT_TRUE(srv.http.requests("GET", QStringLiteral("/api/v1/audit")).isEmpty());
  EXPECT_TRUE(srv.http.requests("POST", QStringLiteral("/api/v1/audit/verify")).isEmpty());
}

// 화면 상태 "서버 전환 중" — 띠(S20-failover) · 검증 · CSV 잠김 + 툴팁 → 복구되면 띠가 사라지고 다시 조회
TEST_F(AuditPageTest, FailoverBandLocksActionsThenReloads) {
  net::SessionManager session;
  fx::AuditServer srv;
  ASSERT_TRUE(srv.startSession(&session));
  ASSERT_TRUE(waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, 10000));
  auto p = page(true, &session);
  auto* band = find(p.get(), "S20-failover");
  auto* verify = find<QPushButton>(p.get(), "S20-02-verify");
  auto* csv = find<QPushButton>(p.get(), "S20-02-csv");
  EXPECT_FALSE(band->isVisible());
  auto lists = [&] {
    int n = 0;
    for (const auto& r : srv.http.requests("GET", QStringLiteral("/api/v1/audit")))
      n += r.query.hasQueryItem(QStringLiteral("action")) ? 0 : 1;
    return n;
  };
  const int before = lists();

  srv.login_status = 503;  // 다시 로그인이 실패하는 동안 Reconnecting 에 머문다
  session.reportConnectionLost(QStringLiteral("시험"));
  ASSERT_EQ(session.state(), net::SessionManager::State::Reconnecting);
  EXPECT_TRUE(band->isVisible());
  EXPECT_EQ(text(p.get(), "S20-failover-text"), QStringLiteral("⟳ 서버 전환 중 · 조회 · 검증 · 내려받기 보류 — 전환되면 다시 불러옵니다"));
  EXPECT_EQ(band->property("screenState").toString(), QStringLiteral("failover"));
  EXPECT_FALSE(verify->isEnabled());
  EXPECT_FALSE(csv->isEnabled());
  EXPECT_EQ(verify->toolTip(), QStringLiteral("서버 전환 중 — 전환되면 다시 누르세요"));
  p->verify();  // 잠겨 있으면 무시
  EXPECT_NE(p->verifyState().kind, Verify::Kind::Running);
  EXPECT_TRUE(srv.http.requests("POST", QStringLiteral("/api/v1/audit/verify")).isEmpty());
  // 세션 재개 한 번이 503 으로 실패할 때까지(U-046 카드 2a — 장애 조치는 비밀번호 로그인이 아니라 재개) — 그동안 띠 · 잠금이 그대로다
  ASSERT_TRUE(waitUntil([&] { return srv.http.requests("POST", QStringLiteral("/api/v1/auth/resume")).size() >= 2; }, 10000));
  QCoreApplication::processEvents();
  EXPECT_EQ(session.state(), net::SessionManager::State::Reconnecting);
  EXPECT_TRUE(band->isVisible());
  EXPECT_FALSE(csv->isEnabled());

  srv.login_status = 200;
  ASSERT_TRUE(waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, 15000));
  ASSERT_TRUE(waitUntil([&] { return !band->isVisible() && lists() > before; }, 10000));
  EXPECT_TRUE(verify->isEnabled());
  EXPECT_TRUE(csv->isEnabled());
  EXPECT_EQ(csv->toolTip(), QStringLiteral("지금 조건의 기록을 CSV 로 — 해시 · 체크포인트 파일(.sig) 함께"));
  ASSERT_TRUE(waitUntil([&] { return state(p.get())->state() == SState::Ready && tableRows(p.get()) == 11; }, 10000));
}

// ---------------------------------------------------------------- 설치

// 캔버스 · S20-04: "audit.view 가 없으면 메뉴에 나오지 않고, 주소로 열면 권한 없음 카드만 보입니다"
TEST(AuditInstall, RegistersSettingsPageAndIntent) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installAudit(ctx);
  EXPECT_FALSE(window.settingsPageIds().contains(QStringLiteral("audit")));  // audit.view 없음 → 설정 목록에 없다
  ASSERT_TRUE(host.hasIntent(QStringLiteral("audit.open")));
  host.invoke(QStringLiteral("audit.open"));
  auto* page = qobject_cast<AuditPage*>(window.settingsPage(QStringLiteral("audit")));
  ASSERT_NE(page, nullptr);
  EXPECT_EQ(page->objectName(), QStringLiteral("S20"));
  EXPECT_EQ(window.currentSettingsPage(), QStringLiteral("audit"));
  // 로그인 전 = audit.view 없음 → 권한 없음 카드 · 검증 · 내려받기 비활성 + 툴팁
  EXPECT_FALSE(page->permitted());
  auto* st = page->findChild<ui::kit::ScreenState*>(QStringLiteral("S20-state"));
  EXPECT_EQ(st->state(), SState::NoPermission);
  auto* verify = page->findChild<QPushButton*>(QStringLiteral("S20-02-verify"));
  EXPECT_FALSE(verify->isEnabled());
  EXPECT_EQ(verify->toolTip(), QStringLiteral("권한: audit.view 필요"));
  EXPECT_FALSE(page->findChild<QPushButton*>(QStringLiteral("S20-tab-view"))->isEnabled());
}

// S20(U-011-plan-1 2-2 #9): 감사자가 로그아웃하고 일반 계정이 같은 창에 로그인하면 감사 항목 · 메뉴가 남지 않는다
TEST(AuditInstall, LogoutThenOtherUserRemovesAuditEntry) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installAudit(ctx);
  fx::AuditServer srv;
  ASSERT_TRUE(srv.startSession(&session));
  ASSERT_TRUE(waitUntil([&] { return window.settingsPageIds().contains(QStringLiteral("audit")); }, 10000));
  const QString menu_id = screens::ScreenHost::settingsPageActionId(QStringLiteral("audit"));
  EXPECT_TRUE(host.menuActions(QStringLiteral("관리")).contains(menu_id));
  host.invoke(QStringLiteral("audit.open"));
  ASSERT_NE(window.settingsPage(QStringLiteral("audit")), nullptr);

  // 로그아웃 → 항목 · 메뉴 · 열린 페이지가 사라진다
  session.logout();
  EXPECT_FALSE(window.settingsPageIds().contains(QStringLiteral("audit")));
  EXPECT_FALSE(host.menuActions(QStringLiteral("관리")).contains(menu_id));
  EXPECT_EQ(window.settingsPage(QStringLiteral("audit")), nullptr);
  EXPECT_NE(window.currentSettingsPage(), QStringLiteral("audit"));
  QAction* a = registry.action(menu_id);
  EXPECT_TRUE(!a || !a->isEnabled());

  // 일반 계정(audit.view 없음) 로그인 → 다시 생기지 않는다
  srv.login_permissions = json::array({"live.view"});
  session.login({srv.http.url().toString()}, QString::fromStdString(srv.login_user), QStringLiteral("pw"));  // 같은 가짜 서버로 다시 로그인(startSession 은 listen 까지 하므로 처음 한 번만)
  ASSERT_TRUE(waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, 10000));
  QTest::qWait(200);
  EXPECT_FALSE(window.settingsPageIds().contains(QStringLiteral("audit")));
  EXPECT_FALSE(host.menuActions(QStringLiteral("관리")).contains(menu_id));

  // 다시 감사자로 로그인하면 다시 생긴다
  session.logout();
  srv.login_permissions = json::array({"audit.view"});
  session.login({srv.http.url().toString()}, QString::fromStdString(srv.login_user), QStringLiteral("pw"));  // 같은 가짜 서버로 다시 로그인(startSession 은 listen 까지 하므로 처음 한 번만)
  ASSERT_TRUE(waitUntil([&] { return window.settingsPageIds().contains(QStringLiteral("audit")); }, 10000));
  EXPECT_TRUE(host.menuActions(QStringLiteral("관리")).contains(menu_id));
  EXPECT_EQ(window.settingsPageIds().count(QStringLiteral("audit")), 1);
}

// 감사자가 로그인하면 그때 설정 목록(관리 › 감사)에 나온다 — 처음 열 때 페이지를 만든다
TEST(AuditInstall, AuditorLoginAddsSettingsPage) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installAudit(ctx);
  EXPECT_FALSE(window.settingsPageIds().contains(QStringLiteral("audit")));
  fx::AuditServer srv;
  ASSERT_TRUE(srv.startSession(&session));
  ASSERT_TRUE(waitUntil([&] { return window.settingsPageIds().contains(QStringLiteral("audit")); }, 10000));
  EXPECT_EQ(window.settingsPage(QStringLiteral("audit")), nullptr);  // 처음 열 때 만든다
  EXPECT_EQ(window.settingsPageIds().count(QStringLiteral("audit")), 1);
  host.invoke(QStringLiteral("audit.open"));  // 이미 있으면 다시 넣지 않는다
  EXPECT_EQ(window.settingsPageIds().count(QStringLiteral("audit")), 1);
  auto* page = qobject_cast<AuditPage*>(window.settingsPage(QStringLiteral("audit")));
  ASSERT_NE(page, nullptr);
  EXPECT_TRUE(page->permitted());
  EXPECT_EQ(page->findChild<QLabel*>(QStringLiteral("S20-who"))->text(), QStringLiteral("jung.audit · 감사자"));
}
