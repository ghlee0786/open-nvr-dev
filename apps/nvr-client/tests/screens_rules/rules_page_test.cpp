// 이벤트 규칙(S19) 화면 시험 — 가짜 REST 로 목록 · 검색 · 편집 · 저장(PUT/POST 본문) · 검증 오류 · 저장 실패 띠 · 서버 준비 중(초안 · 저장 실패)
// · 권한 없음 · 읽기 전용(비활성 + 툴팁) · 시험 실행(드라이런, 아무것도 보내지 않음) · 삭제(2차 확인 · 사유 · 끄기만) · 일괄 중지 · 의도 rules.open.
// 모든 대기는 조건 대기(waitUntil)다.
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QSpinBox>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/rules/rules_page.h"
#include "screens/rules/symbol_label.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::rules;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitUntil;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

constexpr int kWait = 15000;  // 조건이 맞으면 바로 돌아온다 — 부하를 생각한 넉넉한 상한

class RulesPageTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    rules_ = json::array(
        {{{"id", "r1"},
          {"name", "야간 주차장 침입"},
          {"enabled", true},
          {"priority", 3},
          {"triggers", {{{"type", "camera.intrusion"}}}},
          {"conditions", {{"cameras", {{"all", false}, {"regions", {"r2"}}}}}},
          {"actions", {{{"type", "alarm"}}, {{"type", "preset"}, {"camera", "a"}, {"preset", "2"}}}}},
         {{"id", "r2"},
          {"name", "비상벨"},
          {"enabled", true},
          {"priority", 2},
          {"triggers", {{{"type", "camera.io"}}}},
          {"conditions", {{"cameras", {{"all", false}, {"cameras", {"a"}}}}}},
          {"actions", {{{"type", "alarm"}}, {{"type", "record"}, {"pre_s", 10}, {"post_s", 60}}}}}});
    http_.route("GET", "/api/v1/event-rules", [this](const auto&) {
      if (list_status_ != 200) return Response::error(list_status_, QStringLiteral("x"), QStringLiteral("x"));
      return Response::json(200, rules_);
    });
    http_.route("POST", "/api/v1/event-rules", [this](const FakeHttpServer::Request& req) {
      if (write_status_ != 200) return Response::error(write_status_, QStringLiteral("x"), QStringLiteral("서버 오류"));
      json r = req.json();
      r["id"] = "r9";
      rules_.push_back(r);
      return Response::json(201, r);
    });
    http_.route(
        "PUT", "/api/v1/event-rules/",
        [this](const FakeHttpServer::Request& req) {
          if (write_status_ != 200) return Response::error(write_status_, QStringLiteral("x"), QStringLiteral("서버 오류"));
          json r = req.json();
          r.erase("reason");
          r["id"] = req.path.section(QLatin1Char('/'), -1).toStdString();
          return Response::json(200, r);
        },
        true);
    http_.route(
        "DELETE", "/api/v1/event-rules/", [](const auto&) { return Response::json(200, json::object()); }, true);
    http_.route("GET", "/api/v1/regions", [](const auto&) {
      return Response::json(200, json::array({{{"id", "r1"}, {"parent_id", ""}, {"name", "본관"}},
                                              {{"id", "r2"}, {"parent_id", "r1"}, {"name", "주차장"}}}));
    });
    http_.route("GET", "/api/v1/groups", [](const auto&) {
      return Response::json(200, json::array({{{"id", "g1"}, {"name", "정문 감시"}, {"members", {"a"}}}}));
    });
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "a"}, {"name", "정문 PTZ-01"}, {"region_id", "r1"}},
                                              {{"id", "b"}, {"name", "주차 BulletCam7"}, {"region_id", "r2"}}}));
    });
    http_.route("GET", "/api/v1/events", [this](const auto&) { return Response::json(200, {{"events", events_}}); });
    rest_.setBaseUrl(http_.url());
  }

  std::unique_ptr<RulesPage> page() {
    auto p = std::make_unique<RulesPage>(RulesPage::Deps{&rest_, nullptr, {}});
    p->resize(1440, 900);
    p->show();
    EXPECT_TRUE(waitUntil([&] { return state(p.get())->state() == SState::Ready && p->hasDraft(); }, kWait));
    return p;
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static ui::kit::ScreenState* state(QWidget* root) { return find<ui::kit::ScreenState>(root, QStringLiteral("S19-state")); }
  static ui::kit::ScreenState* listState(QWidget* root) { return find<ui::kit::ScreenState>(root, QStringLiteral("S19-01-state")); }
  static QString saveState(QWidget* root) { return find<QWidget>(root, QStringLiteral("S19-status"))->property("saveState").toString(); }
  static void click(QWidget* root, const QString& name) { QTest::mouseClick(find<QPushButton>(root, name), Qt::LeftButton); }
  // 한글 입력 — QTest::keyClicks 는 ASCII 만 받으므로 글자를 실은 키 이벤트를 직접 보낸다(textEdited 가 난다)
  static void typeText(QWidget* w, const QString& text) {
    for (const QChar c : text) {
      QKeyEvent press(QEvent::KeyPress, 0, Qt::NoModifier, QString(c));
      QApplication::sendEvent(w, &press);
    }
  }
  // 새로 만든 행은 레이아웃이 돌기 전 높이가 0 이다 — 크기가 생길 때까지 기다린 뒤 가운데를 누른다
  static void clickRow(QWidget* root, int n) {
    QWidget* row = find<QWidget>(root, QStringLiteral("S19-01-row-%1").arg(n));
    ASSERT_TRUE(waitUntil([&] { return row->height() > 0; }, kWait));
    QTest::mouseClick(row, Qt::LeftButton);
  }
  // 조건 줄(카메라 · 시간 · 객체 …)을 눌러 값 입력을 펼친다 — 왼쪽 이름 칸을 누른다
  static void openCond(QWidget* root, const QString& key) {
    QWidget* k = find<QWidget>(root, QStringLiteral("S19-03-k-%1").arg(key));
    if (!k) k = find<QWidget>(root, QStringLiteral("S19-03-extra-%1").arg(key));
    ASSERT_TRUE(waitUntil([&] { return k->height() > 0; }, kWait));
    QTest::mouseClick(k, Qt::LeftButton, {}, QPoint(4, 4));
    ASSERT_FALSE(find<QWidget>(root, QStringLiteral("S19-03-edit-%1").arg(key))->isHidden());
  }
  static void addTrigger(QWidget* root, const QString& type) {
    auto* pick = find<QComboBox>(root, QStringLiteral("S19-02-pick"));
    pick->setCurrentIndex(pick->findData(type));
    click(root, QStringLiteral("S19-02-add"));
  }
  // 위험 확인 창을 채워 실행
  static void confirm(QDialog* dlg, const QString& target) {
    auto* d = qobject_cast<ui::kit::DangerConfirm*>(dlg);
    ASSERT_NE(d, nullptr);
    EXPECT_FALSE(d->executeButton()->isEnabled());
    d->reasonEdit()->setText(QStringLiteral("야간 점검"));
    d->nameEdit()->setText(target);
    ASSERT_TRUE(d->executeButton()->isEnabled());
    QTest::mouseClick(d->executeButton(), Qt::LeftButton);
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  json rules_;
  json events_ = json::array();
  int list_status_ = 200;
  int write_status_ = 200;
};

}  // namespace

TEST_F(RulesPageTest, LoadsListAndFillsEditor) {
  auto p = page();
  EXPECT_EQ(p->objectName(), QStringLiteral("S19"));
  EXPECT_EQ(p->draft().id, QStringLiteral("r1"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-01-count"))->text(), QStringLiteral("2"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-01-name-1"))->text(), QStringLiteral("비상벨"));
  EXPECT_EQ(find<SymbolLabel>(p.get(), QStringLiteral("S19-01-on-0"))->text(), QStringLiteral("사용"));
  EXPECT_EQ(find<SymbolLabel>(p.get(), QStringLiteral("S19-01-on-0"))->icon(), QStringLiteral("record-fill"));
  EXPECT_EQ(find<SymbolLabel>(p.get(), QStringLiteral("S19-01-prio-0"))->icon(), QStringLiteral("diamond-fill"));
  EXPECT_EQ(find<SymbolLabel>(p.get(), QStringLiteral("S19-01-prio-1"))->icon(), QStringLiteral("triangle-fill"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-01-desc-0"))->property("fullText").toString(), QStringLiteral("침입 → 알람 · 프리셋"));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S19-01-row-0"))->property("selected").toBool());
  EXPECT_EQ(find<QLineEdit>(p.get(), QStringLiteral("S19-name"))->text(), QStringLiteral("야간 주차장 침입"));
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S19-prio-critical"))->isChecked());
  EXPECT_EQ(find<QWidget>(p.get(), QStringLiteral("S19-02-row-0"))->property("trigger").toString(), QStringLiteral("camera.intrusion"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-03-scope-text"))->text(), QStringLiteral("주차장 (하위 포함 1대)"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-04-detail-1"))->text(), QStringLiteral("정문 PTZ-01 · 프리셋 2"));
  EXPECT_EQ(find<QLineEdit>(p.get(), QStringLiteral("S19-04-preset-1"))->text(), QStringLiteral("2"));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S19-save"))->isEnabled());
  // 두 번째 규칙 고르기
  clickRow(p.get(), 1);
  ASSERT_EQ(p->draft().id, QStringLiteral("r2"));
  EXPECT_EQ(find<QSpinBox>(p.get(), QStringLiteral("S19-04-post-1"))->value(), 60);
}

TEST_F(RulesPageTest, SearchAndCameraFilter) {
  auto p = page();
  find<QLineEdit>(p.get(), QStringLiteral("S19-01-search"))->setText(QStringLiteral("비상"));
  ASSERT_EQ(p->visibleRules().size(), 1);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-01-count"))->text(), QStringLiteral("1 / 2"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-01-name-0"))->text(), QStringLiteral("비상벨"));
  find<QLineEdit>(p.get(), QStringLiteral("S19-01-search"))->setText(QStringLiteral("없는 규칙"));
  EXPECT_EQ(listState(p.get())->state(), SState::Empty);
  find<QLineEdit>(p.get(), QStringLiteral("S19-01-search"))->clear();
  // 카메라 b(주차장)는 r1 범위에만 든다 · 카메라 a 는 r2 범위에만
  p->setCameraFilter(QStringLiteral("a"));
  ASSERT_EQ(p->visibleRules().size(), 1);
  EXPECT_EQ(p->draft().id, QStringLiteral("r2"));  // 걸러진 규칙 대신 보이는 첫 규칙
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S19-01-camera"))->text(), QStringLiteral("카메라: 정문 PTZ-01 ✕"));
  click(p.get(), QStringLiteral("S19-01-camera"));
  EXPECT_EQ(p->visibleRules().size(), 2);
}

TEST_F(RulesPageTest, EditAndSaveSendsPut) {
  auto p = page();
  auto* name = find<QLineEdit>(p.get(), QStringLiteral("S19-name"));
  name->setFocus();
  QTest::keyClicks(name, QStringLiteral(" 2"));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("dirty"));
  click(p.get(), QStringLiteral("S19-prio-normal"));
  click(p.get(), QStringLiteral("S19-on"));
  EXPECT_EQ(find<QPushButton>(p.get(), QStringLiteral("S19-on"))->text(), QStringLiteral("꺼짐"));
  // 저장 안 한 변경이 있으면 다른 규칙으로 가지 않는다
  clickRow(p.get(), 1);
  EXPECT_EQ(p->draft().id, QStringLiteral("r1"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S19-01-add"))->isEnabled());
  click(p.get(), QStringLiteral("S19-save"));
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QStringLiteral("saved"); }, kWait));
  const auto puts = http_.requests("PUT", QStringLiteral("/api/v1/event-rules/r1"));
  ASSERT_EQ(puts.size(), 1);
  const json body = puts.front().json();
  EXPECT_EQ(body["name"], "야간 주차장 침입 2");
  EXPECT_EQ(body["priority"], 1);
  EXPECT_EQ(body["enabled"], false);
  EXPECT_EQ(body["triggers"][0]["topic"], "tns1:RuleEngine/FieldDetector/ObjectsInside");
  EXPECT_EQ(body["conditions"]["cameras"]["regions"], json::array({"r2"}));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S19-toast"))->isVisible());
  EXPECT_EQ(find<SymbolLabel>(p.get(), QStringLiteral("S19-01-on-0"))->text(), QStringLiteral("꺼짐"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-01-name-0"))->text(), QStringLiteral("야간 주차장 침입 2"));
}

TEST_F(RulesPageTest, ValidationErrorsBlockSave) {
  auto p = page();
  click(p.get(), QStringLiteral("S19-02-remove-0"));  // 트리거를 모두 뺌
  auto* name = find<QLineEdit>(p.get(), QStringLiteral("S19-name"));
  name->selectAll();
  typeText(name, QStringLiteral("비상벨"));  // 다른 규칙과 같은 이름
  click(p.get(), QStringLiteral("S19-save"));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("invalid"));
  auto* band = find<QWidget>(p.get(), QStringLiteral("S19-errors"));
  EXPECT_TRUE(band->isVisible());
  EXPECT_EQ(band->property("count").toInt(), 2);
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S19-errors-text"))->text().contains(QStringLiteral("트리거를 하나 이상")));
  EXPECT_TRUE(name->property("error").toBool());
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S19-02"))->property("error").toBool());
  EXPECT_TRUE(http_.requests("PUT", QStringLiteral("/api/v1/event-rules/r1")).isEmpty());
  // 고치는 대로 사라진다
  addTrigger(p.get(), QStringLiteral("camera.motion"));
  EXPECT_EQ(band->property("count").toInt(), 1);
  typeText(name, QStringLiteral(" 야간"));
  EXPECT_FALSE(band->isVisible());
  EXPECT_EQ(saveState(p.get()), QStringLiteral("dirty"));
  // 동작 칸 검증 — 웹훅 주소
  auto* pick = find<QComboBox>(p.get(), QStringLiteral("S19-04-pick"));
  pick->setCurrentIndex(pick->findData(QStringLiteral("webhook")));
  click(p.get(), QStringLiteral("S19-04-add"));
  typeText(find<QLineEdit>(p.get(), QStringLiteral("S19-04-url-2")), QStringLiteral("없는주소"));
  click(p.get(), QStringLiteral("S19-save"));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("invalid"));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S19-04-row-2"))->property("error").toBool());
}

TEST_F(RulesPageTest, NewRuleIsPosted) {
  auto p = page();
  click(p.get(), QStringLiteral("S19-01-add"));
  EXPECT_TRUE(p->draft().id.isEmpty());
  EXPECT_EQ(saveState(p.get()), QStringLiteral("dirty"));
  EXPECT_NE(p->findChild<QWidget*>(QStringLiteral("S19-01-row-new")), nullptr);
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S19-06-delete"))->isEnabled());
  auto* name = find<QLineEdit>(p.get(), QStringLiteral("S19-name"));
  name->selectAll();
  typeText(name, QStringLiteral("카메라 끊김 알림"));
  addTrigger(p.get(), QStringLiteral("camera.offline"));
  auto* scope = find<QComboBox>(p.get(), QStringLiteral("S19-03-scope-pick"));
  scope->setCurrentIndex(scope->findData(QStringLiteral("group:g1")));
  click(p.get(), QStringLiteral("S19-03-scope-add"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-03-scope-text"))->text(), QStringLiteral("정문 감시 · 1대"));
  QTest::mouseClick(find<QCheckBox>(p.get(), QStringLiteral("S19-03-always")), Qt::LeftButton);
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S19-03-day-1"))->isEnabled());
  click(p.get(), QStringLiteral("S19-03-day-7"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-03-schedule-text"))->text(), QStringLiteral("월 · 화 · 수 · 목 · 금 · 토 22:00 ~ 06:00"));
  click(p.get(), QStringLiteral("S19-save"));
  ASSERT_TRUE(waitUntil([&] { return p->draft().id == QStringLiteral("r9"); }, kWait));
  const json body = http_.requests("POST", QStringLiteral("/api/v1/event-rules")).front().json();
  EXPECT_EQ(body["name"], "카메라 끊김 알림");
  EXPECT_EQ(body["triggers"][0], json({{"type", "camera.offline"}, {"source", "server"}}));
  EXPECT_EQ(body["conditions"]["cameras"]["groups"], json::array({"g1"}));
  EXPECT_EQ(body["conditions"]["schedule"]["days"], json::array({1, 2, 3, 4, 5, 6}));
  EXPECT_EQ(body["actions"], json::array({{{"type", "alarm"}}}));
  EXPECT_EQ(p->rules().size(), 3);
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
  EXPECT_EQ(p->findChild<QWidget*>(QStringLiteral("S19-01-row-new")), nullptr);
}

TEST_F(RulesPageTest, SaveFailureKeepsEditAndRetries) {
  write_status_ = 500;
  auto p = page();
  QTest::keyClicks(find<QLineEdit>(p.get(), QStringLiteral("S19-name")), QStringLiteral("!"));
  click(p.get(), QStringLiteral("S19-save"));
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QStringLiteral("failed"); }, kWait));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S19-failed"))->isVisible());
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S19-failed-text"))->text().contains(QStringLiteral("서버 오류")));
  EXPECT_EQ(p->draft().name, QStringLiteral("야간 주차장 침입!"));
  EXPECT_TRUE(p->dirty());
  write_status_ = 200;
  click(p.get(), QStringLiteral("S19-retry"));
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QStringLiteral("saved"); }, kWait));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S19-failed"))->isVisible());
}

TEST_F(RulesPageTest, MissingApiIsServerPendingButDraftWorks) {
  list_status_ = 404;
  RulesPage p({&rest_, nullptr, {}});
  p.resize(1440, 900);
  p.show();
  ASSERT_TRUE(waitUntil([&] { return listState(&p)->state() == SState::ServerPending; }, kWait));
  EXPECT_EQ(state(&p)->state(), SState::Ready);
  EXPECT_TRUE(p.serverPending());
  EXPECT_TRUE(find<QLabel>(&p, QStringLiteral("S19-none"))->isVisibleTo(&p));
  auto* add = find<QPushButton>(&p, QStringLiteral("S19-01-add"));
  ASSERT_TRUE(add->isEnabled());
  QTest::mouseClick(add, Qt::LeftButton);
  addTrigger(&p, QStringLiteral("camera.online"));
  // 404 POST — 저장 실패로 남고 편집은 그대로
  http_.route("POST", "/api/v1/event-rules", [](const auto&) { return Response::error(404, QStringLiteral("not_found"), QStringLiteral("x")); });
  click(&p, QStringLiteral("S19-save"));
  ASSERT_TRUE(waitUntil([&] { return saveState(&p) == QStringLiteral("failed"); }, kWait));
  EXPECT_EQ(find<QLabel>(&p, QStringLiteral("S19-failed-text"))->text(),
            QStringLiteral("서버 준비 중 · POST /api/v1/event-rules · 편집 내용은 그대로 남아 있습니다"));
  EXPECT_EQ(p.draft().triggers, QStringList{QStringLiteral("camera.online")});
  // 버리기 = 새 규칙 초안을 버림
  click(&p, QStringLiteral("S19-discard"));
  EXPECT_FALSE(p.hasDraft());
  EXPECT_EQ(listState(&p)->state(), SState::ServerPending);
}

TEST_F(RulesPageTest, EmptyListOffersNewRule) {
  rules_ = json::array();
  RulesPage p({&rest_, nullptr, {}});
  p.show();
  ASSERT_TRUE(waitUntil([&] { return listState(&p)->state() == SState::Empty; }, kWait));
  EXPECT_EQ(listState(&p)->property("screenState").toString(), QStringLiteral("empty"));
  emit listState(&p)->actionRequested();
  EXPECT_TRUE(p.hasDraft());
  EXPECT_EQ(listState(&p)->state(), SState::Ready);
}

TEST_F(RulesPageTest, ForbiddenIsNoPermission) {
  list_status_ = 403;
  RulesPage p({&rest_, nullptr, {}});
  p.show();
  ASSERT_TRUE(waitUntil([&] { return state(&p)->state() == SState::NoPermission; }, kWait));
}

TEST_F(RulesPageTest, DryRunUsesRecentEventAndSendsNothing) {
  const qint64 now = QDateTime::currentMSecsSinceEpoch() * 1000;
  events_ = json::array({{{"id", "e1"}, {"type", "camera.intrusion"}, {"camera_id", "b"}, {"start_us", now - 60'000'000}},
                         {{"id", "e2"}, {"type", "camera.motion"}, {"camera_id", "b"}, {"start_us", now}}});
  auto p = page();
  click(p.get(), QStringLiteral("S19-05-run"));
  auto* panel = find<QWidget>(p.get(), QStringLiteral("S19-05"));
  ASSERT_TRUE(waitUntil([&] { return panel->property("testState").toString() == QStringLiteral("done"); }, kWait));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S19-05-event"))->property("real").toBool());
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S19-05-event"))->text().startsWith(QStringLiteral("주차 BulletCam7 · 침입 감지")));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-05-source"))->text(), QStringLiteral("최근 이벤트"));
  auto* verdict = find<SymbolLabel>(p.get(), QStringLiteral("S19-05-verdict"));
  EXPECT_TRUE(verdict->property("pass").toBool());
  EXPECT_EQ(verdict->text(), QStringLiteral("통과"));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S19-05-step-1"))->property("ok").toBool());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-05-act-tag-1"))->text(), QStringLiteral("모의"));
  // 편집본으로 시험 — 일정에서 요일을 모두 빼면 일정 조건이 실패(시간 줄을 눌러 펼친 뒤)
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S19-03-edit-schedule"))->isHidden());
  openCond(p.get(), QStringLiteral("schedule"));
  QTest::mouseClick(find<QCheckBox>(p.get(), QStringLiteral("S19-03-always")), Qt::LeftButton);
  for (int d = 1; d <= 7; ++d) click(p.get(), QStringLiteral("S19-03-day-%1").arg(d));
  click(p.get(), QStringLiteral("S19-05-run"));
  ASSERT_TRUE(waitUntil([&] { return panel->property("testState").toString() == QStringLiteral("done") && !verdict->property("pass").toBool(); }, kWait));
  EXPECT_EQ(verdict->text(), QStringLiteral("통과 못 함 · 시간"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S19-05-step-2"))->property("ok").toBool());
  for (const auto& r : http_.requests()) EXPECT_EQ(r.method, QByteArray("GET")) << r.path.toStdString();
  click(p.get(), QStringLiteral("S19-05-close"));
  EXPECT_FALSE(panel->isVisible());
}

TEST_F(RulesPageTest, DeleteNeedsReasonAndName) {
  auto p = page();
  QDialog* dlg = p->askDelete();
  ASSERT_NE(dlg, nullptr);
  EXPECT_TRUE(find<QLabel>(dlg, QStringLiteral("dangerImpact"))->text().contains(QStringLiteral("주차장 (하위 포함 1대)")));
  confirm(dlg, QStringLiteral("야간 주차장 침입"));
  ASSERT_TRUE(waitUntil([&] { return p->rules().size() == 1; }, kWait));
  const auto dels = http_.requests("DELETE", QStringLiteral("/api/v1/event-rules/r1"));
  ASSERT_EQ(dels.size(), 1);
  EXPECT_EQ(dels.front().json()["reason"], "야간 점검");
  EXPECT_EQ(p->draft().id, QStringLiteral("r2"));
  EXPECT_TRUE(find<SymbolLabel>(p.get(), QStringLiteral("S19-toast-text"))->text().contains(QStringLiteral("삭제됨")));
}

TEST_F(RulesPageTest, DeleteDialogOffersTurnOffInstead) {
  auto p = page();
  QDialog* dlg = p->askDelete();
  ASSERT_NE(dlg, nullptr);
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S19-06-offInstead")), Qt::LeftButton);
  EXPECT_FALSE(p->draft().enabled);
  EXPECT_EQ(saveState(p.get()), QStringLiteral("dirty"));
  EXPECT_TRUE(http_.requests("DELETE", QStringLiteral("/api/v1/event-rules/r1")).isEmpty());
  EXPECT_EQ(p->rules().size(), 2);
}

// cancelDelete — 창의 [취소] 는 아무것도 바꾸지 않는다(규칙 · 사용 · 저장 상태 그대로, DELETE 없음)
TEST_F(RulesPageTest, DeleteDialogCancelChangesNothing) {
  auto p = page();
  QPointer<QDialog> dlg = p->askDelete();
  ASSERT_NE(dlg, nullptr);
  ASSERT_TRUE(waitUntil([&] { return dlg->isVisible(); }, kWait));
  dlg->reject();
  ASSERT_TRUE(waitUntil([&] { return dlg.isNull() || !dlg->isVisible(); }, kWait));
  EXPECT_TRUE(p->draft().enabled);
  EXPECT_EQ(p->draft().id, QStringLiteral("r1"));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
  EXPECT_EQ(p->rules().size(), 2);
  EXPECT_TRUE(http_.requests("DELETE", QStringLiteral("/api/v1/event-rules/r1")).isEmpty());
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S19-toast"))->isVisible());
}

TEST_F(RulesPageTest, BulkStopConfirmsAndPutsEach) {
  auto p = page();
  auto* bulk = find<QPushButton>(p.get(), QStringLiteral("S19-01-bulk"));
  EXPECT_FALSE(bulk->isEnabled());
  EXPECT_EQ(p->askBulkStop(), nullptr);
  find<QCheckBox>(p.get(), QStringLiteral("S19-01-check-0"))->setChecked(true);
  find<QCheckBox>(p.get(), QStringLiteral("S19-01-check-1"))->setChecked(true);
  EXPECT_TRUE(bulk->isEnabled());
  EXPECT_EQ(bulk->text(), QStringLiteral("선택 중지 2"));
  QDialog* dlg = p->askBulkStop();
  ASSERT_NE(dlg, nullptr);
  const QString impact = find<QLabel>(dlg, QStringLiteral("dangerImpact"))->text();
  EXPECT_TRUE(impact.contains(QStringLiteral("야간 주차장 침입 · 비상벨")));
  EXPECT_TRUE(impact.contains(QStringLiteral("카메라 2대")));
  confirm(dlg, QStringLiteral("규칙 2개"));
  ASSERT_TRUE(waitUntil([&] { return find<SymbolLabel>(p.get(), QStringLiteral("S19-01-on-1"))->text() == QStringLiteral("꺼짐"); }, kWait));
  for (const char* id : {"r1", "r2"}) {
    const auto puts = http_.requests("PUT", QStringLiteral("/api/v1/event-rules/") + QLatin1StringView(id));
    ASSERT_EQ(puts.size(), 1) << id;
    EXPECT_EQ(puts.front().json()["enabled"], false);
    EXPECT_EQ(puts.front().json()["reason"], "야간 점검");
  }
  EXPECT_FALSE(p->draft().enabled);
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
  EXPECT_FALSE(bulk->isEnabled());
}

TEST_F(RulesPageTest, BulkStopReportsFailures) {
  auto p = page();
  http_.route("PUT", "/api/v1/event-rules/r2", [](const auto&) { return Response::error(409, QStringLiteral("conflict"), QStringLiteral("x")); });
  find<QCheckBox>(p.get(), QStringLiteral("S19-01-check-0"))->setChecked(true);
  find<QCheckBox>(p.get(), QStringLiteral("S19-01-check-1"))->setChecked(true);
  confirm(p->askBulkStop(), QStringLiteral("규칙 2개"));
  auto* band = find<QWidget>(p.get(), QStringLiteral("S19-failed"));
  ASSERT_TRUE(waitUntil([&] { return band->isVisible(); }, kWait));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S19-failed-text"))->text().startsWith(QStringLiteral("2개 중 1개 중지 · 실패: 비상벨")));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S19-retry"))->isVisible());
  EXPECT_EQ(find<SymbolLabel>(p.get(), QStringLiteral("S19-01-on-0"))->text(), QStringLiteral("꺼짐"));
  EXPECT_EQ(find<SymbolLabel>(p.get(), QStringLiteral("S19-01-on-1"))->text(), QStringLiteral("사용"));
}

// 설치 · 의도 · 권한 없음(로그인 전 세션 = event.rule.manage 없음 → 읽기 전용, 숨기지 않고 비활성 + 툴팁)
TEST_F(RulesPageTest, InstallIntentAndReadOnly) {
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, &rest_, nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installRules(ctx);
  EXPECT_TRUE(window.settingsPageIds().contains(QStringLiteral("rules")));
  EXPECT_EQ(window.settingsPage(QStringLiteral("rules")), nullptr);  // 처음 열 때 만든다
  ASSERT_TRUE(host.hasIntent(QStringLiteral("rules.open")));
  window.resize(1600, 1000);
  window.show();
  host.invoke(QStringLiteral("rules.open"), {{QStringLiteral("rule_id"), QStringLiteral("r2")}});
  auto* p = qobject_cast<RulesPage*>(window.settingsPage(QStringLiteral("rules")));
  ASSERT_NE(p, nullptr);
  ASSERT_TRUE(waitUntil([&] { return p->draft().id == QStringLiteral("r2"); }, kWait));
  EXPECT_TRUE(p->readOnly());
  const QString tip = ui::kit::permissionTooltip(QStringLiteral("event.rule.manage"));
  for (const char* name : {"S19-save", "S19-01-add", "S19-06-delete", "S19-01-bulk", "S19-02-add", "S19-04-remove-0"}) {
    auto* b = find<QPushButton>(p, QString::fromLatin1(name));
    EXPECT_TRUE(waitUntil([&] { return b->isVisibleTo(p); }, kWait)) << name;  // 새 행은 다음 이벤트 처리 때 보인다
    EXPECT_FALSE(b->isEnabled()) << name;
    EXPECT_EQ(b->toolTip(), tip) << name;
  }
  EXPECT_FALSE(find<QLineEdit>(p, QStringLiteral("S19-name"))->isEnabled());
  EXPECT_EQ(find<QLineEdit>(p, QStringLiteral("S19-name"))->toolTip(), tip);
  EXPECT_EQ(saveState(p), QStringLiteral("readonly"));
  EXPECT_TRUE(find<QPushButton>(p, QStringLiteral("S19-05-run"))->isEnabled());  // 시험 실행은 아무것도 보내지 않으므로 된다
  EXPECT_EQ(p->askDelete(), nullptr);
  // 실제 출력 포함 시험은 권한이 있어야 — 비활성 + 툴팁, modeReal 은 무시
  EXPECT_FALSE(find<QPushButton>(p, QStringLiteral("S19-05-real"))->isEnabled());
  EXPECT_EQ(find<QPushButton>(p, QStringLiteral("S19-05-real"))->toolTip(), tip);
  p->modeReal();
  EXPECT_FALSE(p->realAsking());
  EXPECT_FALSE(p->testReal());
  // 카메라로 열기 — 그 카메라가 범위에 드는 규칙만
  host.invoke(QStringLiteral("rules.open"), {{QStringLiteral("camera"), QStringLiteral("b")}});
  EXPECT_EQ(p->visibleRules().size(), 1);
  EXPECT_EQ(p->draft().id, QStringLiteral("r1"));
}

// ---------------------------------------------------------------- 와이어프레임 DCLogic 핸들러별 상태 전환

// modeReal → 확인 줄(realAsk) · modeMock(취소) → 닫힘 · realGo → 실제 출력 POST(실행함) · 다시 실행해도 매번 확인 · closeTest
TEST_F(RulesPageTest, RealOutputTestAsksEveryTimeThenPosts) {
  const qint64 now = QDateTime::currentMSecsSinceEpoch() * 1000;
  events_ = json::array({{{"id", "e1"}, {"type", "camera.intrusion"}, {"camera_id", "b"}, {"start_us", now - 60'000'000}}});
  http_.route("POST", "/api/v1/event-rules/test", [](const auto&) {
    return Response::json(200, {{"actions", json::array({{{"ok", true}}, {{"ok", false}}})}});
  });
  auto p = page();
  auto* panel = find<QWidget>(p.get(), QStringLiteral("S19-05"));
  auto* band = find<QWidget>(p.get(), QStringLiteral("S19-05-realAsk"));
  EXPECT_EQ(panel->property("testState").toString(), QStringLiteral("idle"));
  // 모의 실행 먼저
  click(p.get(), QStringLiteral("S19-05-run"));
  ASSERT_TRUE(waitUntil([&] { return panel->property("testState").toString() == QStringLiteral("done"); }, kWait));
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S19-05-mock"))->isChecked());
  // 실제 출력 포함 → 확인 줄, 아직 아무것도 보내지 않음
  click(p.get(), QStringLiteral("S19-05-real"));
  EXPECT_TRUE(p->testReal());
  EXPECT_TRUE(p->realAsking());
  EXPECT_TRUE(band->isVisible());
  EXPECT_EQ(panel->property("testState").toString(), QStringLiteral("asking"));
  EXPECT_EQ(find<SymbolLabel>(p.get(), QStringLiteral("S19-05-realAsk-text"))->text(), QStringLiteral("경광등 · 웹훅 · 메일이 실제로 나갑니다"));
  // 취소 = modeMock
  click(p.get(), QStringLiteral("S19-05-realCancel"));
  EXPECT_FALSE(p->testReal());
  EXPECT_FALSE(band->isVisible());
  EXPECT_EQ(panel->property("testState").toString(), QStringLiteral("done"));
  EXPECT_TRUE(http_.requests("POST", QStringLiteral("/api/v1/event-rules/test")).isEmpty());
  // 다시 실제 → 실제로 실행
  click(p.get(), QStringLiteral("S19-05-real"));
  click(p.get(), QStringLiteral("S19-05-realGo"));
  ASSERT_TRUE(waitUntil([&] { return http_.requests("POST", QStringLiteral("/api/v1/event-rules/test")).size() == 1 &&
                                     panel->property("testState").toString() == QStringLiteral("done"); }, kWait));
  const json body = http_.requests("POST", QStringLiteral("/api/v1/event-rules/test")).front().json();
  EXPECT_EQ(body["real"], true);
  EXPECT_EQ(body["rule"]["name"], "야간 주차장 침입");
  EXPECT_EQ(body["event"]["camera_id"], "b");
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-05-act-tag-0"))->text(), QStringLiteral("실행함"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-05-act-tag-1"))->text(), QStringLiteral("실패"));
  EXPECT_FALSE(band->isVisible());
  // 도구줄 [시험 실행] 을 다시 눌러도 실제 방식이면 또 확인한다(보내지 않음)
  click(p.get(), QStringLiteral("S19-05-run"));
  EXPECT_TRUE(p->realAsking());
  EXPECT_EQ(http_.requests("POST", QStringLiteral("/api/v1/event-rules/test")).size(), 1);
  // closeTest — 패널 · 확인 줄 닫힘
  click(p.get(), QStringLiteral("S19-05-close"));
  EXPECT_FALSE(panel->isVisible());
  EXPECT_FALSE(p->realAsking());
  EXPECT_EQ(panel->property("testState").toString(), QStringLiteral("idle"));
}

// 실제 출력 시험 API 가 서버에 없으면(404) 보내지 않았다고 보인다
TEST_F(RulesPageTest, RealOutputWithoutServerApiSaysNotSent) {
  auto p = page();
  p->modeReal();
  p->realGo();
  auto* panel = find<QWidget>(p.get(), QStringLiteral("S19-05"));
  ASSERT_TRUE(waitUntil([&] { return panel->property("testState").toString() == QStringLiteral("done"); }, kWait));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-05-act-tag-0"))->text(), QStringLiteral("보내지 않음"));
  auto* note = find<QLabel>(p.get(), QStringLiteral("S19-05-note"));
  EXPECT_FALSE(note->isHidden());
  EXPECT_TRUE(note->text().startsWith(QStringLiteral("서버 준비 중 · POST /api/v1/event-rules/test")));
}

// r.pick — 다른 규칙을 고르면 시험 결과 · 확인 줄을 닫는다. closeToast — 알림 닫기
TEST_F(RulesPageTest, PickClosesTestAndToastCloses) {
  auto p = page();
  p->modeReal();
  ASSERT_TRUE(p->realAsking());
  clickRow(p.get(), 1);
  ASSERT_EQ(p->draft().id, QStringLiteral("r2"));
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S19-05"))->isVisible());
  EXPECT_FALSE(p->realAsking());
  QDialog* dlg = p->askDelete();
  ASSERT_NE(dlg, nullptr);
  QTest::mouseClick(find<QPushButton>(dlg, QStringLiteral("S19-06-offInstead")), Qt::LeftButton);
  auto* toast = find<QWidget>(p.get(), QStringLiteral("S19-toast"));
  EXPECT_TRUE(toast->isVisible());
  EXPECT_EQ(find<SymbolLabel>(p.get(), QStringLiteral("S19-toast-text"))->text(), QStringLiteral("'비상벨' 꺼짐 · 저장하면 적용"));
  EXPECT_EQ(find<SymbolLabel>(p.get(), QStringLiteral("S19-toast-text"))->icon(), QStringLiteral("check-circle-fill"));
  click(p.get(), QStringLiteral("S19-toast-close"));
  EXPECT_FALSE(toast->isVisible());
}

// toggleOn · prios.pick · save — 저장 상태 기호(●/✓ 아이콘) + 글자, 알람 동작 제목의 심각도
TEST_F(RulesPageTest, ToggleOnPriorityAndSaveStatus) {
  auto p = page();
  auto* status = find<SymbolLabel>(p.get(), QStringLiteral("S19-status"));
  EXPECT_EQ(status->text(), QStringLiteral("저장됨"));
  EXPECT_TRUE(status->icon().isEmpty());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-04-title-0"))->text(), QStringLiteral("알람 콘솔 · 심각"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-04-detail-0"))->text(), QStringLiteral("S16"));
  click(p.get(), QStringLiteral("S19-prio-high"));
  EXPECT_EQ(p->draft().priority, kPriorityHigh);
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S19-prio-high"))->isChecked());
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S19-prio-critical"))->isChecked());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-04-title-0"))->text(), QStringLiteral("알람 콘솔 · 높음"));
  EXPECT_EQ(status->text(), QStringLiteral("저장 안 됨"));
  EXPECT_EQ(status->icon(), QStringLiteral("record-fill"));
  click(p.get(), QStringLiteral("S19-on"));
  EXPECT_FALSE(p->draft().enabled);
  click(p.get(), QStringLiteral("S19-on"));
  EXPECT_TRUE(p->draft().enabled);
  click(p.get(), QStringLiteral("S19-save"));
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QStringLiteral("saved"); }, kWait));
  EXPECT_TRUE(status->text().startsWith(QStringLiteral("저장됨 ")));
  EXPECT_EQ(status->icon(), QStringLiteral("check-circle-fill"));
  EXPECT_EQ(http_.requests("PUT", QStringLiteral("/api/v1/event-rules/r1")).front().json()["priority"], 2);
  // revert(되돌리기) — 고친 뒤 되돌리면 저장본으로
  click(p.get(), QStringLiteral("S19-prio-normal"));
  click(p.get(), QStringLiteral("S19-revert"));
  EXPECT_EQ(p->draft().priority, kPriorityHigh);
  EXPECT_EQ(saveState(p.get()), QStringLiteral("saved"));
}

// tg.remove · ac.remove — 빼면 바로 목록에서 사라지고 저장 안 됨. 동작 줄을 누르면 값 입력이 펼쳐진다
TEST_F(RulesPageTest, RemoveTriggerAndActionAndExpandAction) {
  auto p = page();
  ASSERT_EQ(p->draft().actions.size(), 2);
  auto* params = find<QWidget>(p.get(), QStringLiteral("S19-04-params-1"));
  EXPECT_TRUE(params->isHidden());
  QWidget* row = find<QWidget>(p.get(), QStringLiteral("S19-04-row-1"));
  ASSERT_TRUE(waitUntil([&] { return row->height() > 0; }, kWait));
  QTest::mouseClick(row, Qt::LeftButton, {}, QPoint(row->width() / 3, 8));
  params = find<QWidget>(p.get(), QStringLiteral("S19-04-params-1"));
  EXPECT_FALSE(params->isHidden());
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S19-04-row-1"))->property("expanded").toBool());
  click(p.get(), QStringLiteral("S19-04-remove-0"));
  ASSERT_EQ(p->draft().actions.size(), 1);
  EXPECT_EQ(p->draft().actions[0].type, QStringLiteral("preset"));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S19-04-row-0"))->property("expanded").toBool());  // 펼침도 함께 당겨진다
  EXPECT_EQ(p->findChild<QWidget*>(QStringLiteral("S19-04-row-1")), nullptr);
  click(p.get(), QStringLiteral("S19-02-remove-0"));
  EXPECT_TRUE(p->draft().triggers.isEmpty());
  EXPECT_EQ(p->findChild<QWidget*>(QStringLiteral("S19-02-row-0")), nullptr);
  EXPECT_EQ(saveState(p.get()), QStringLiteral("dirty"));
}

// 조건 칸 — [+ 조건] 으로 무장 · 객체를 더하고 ✕ 로 뺀다(PUT 본문에 실린다)
TEST_F(RulesPageTest, ExtraConditionsAddEditRemove) {
  auto p = page();
  EXPECT_EQ(p->findChild<QWidget*>(QStringLiteral("S19-03-extra-armed")), nullptr);
  auto* pick = find<QComboBox>(p.get(), QStringLiteral("S19-03-extra-pick"));
  EXPECT_EQ(pick->count(), 4);
  pick->setCurrentIndex(pick->findData(QStringLiteral("armed")));
  click(p.get(), QStringLiteral("S19-03-extra-add"));
  EXPECT_EQ(p->draft().armed, QStringLiteral("야간 경계"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-03-armed-text"))->text(), QStringLiteral("야간 경계 모드일 때"));
  pick->setCurrentIndex(pick->findData(QStringLiteral("suppress")));
  click(p.get(), QStringLiteral("S19-03-extra-add"));
  find<QSpinBox>(p.get(), QStringLiteral("S19-03-suppress"))->setValue(30);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-03-suppress-text"))->text(), QStringLiteral("같은 카메라 30초 묶음"));
  EXPECT_EQ(pick->count(), 2);
  // 무장 조건이 있으면 시험 판정은 ▲ 통과(무장 조건 제외)
  click(p.get(), QStringLiteral("S19-05-run"));
  auto* panel = find<QWidget>(p.get(), QStringLiteral("S19-05"));
  ASSERT_TRUE(waitUntil([&] { return panel->property("testState").toString() == QStringLiteral("done"); }, kWait));
  auto* verdict = find<SymbolLabel>(p.get(), QStringLiteral("S19-05-verdict"));
  EXPECT_EQ(verdict->text(), QStringLiteral("통과(무장 조건 제외)"));
  EXPECT_EQ(verdict->icon(), QStringLiteral("triangle-fill"));
  click(p.get(), QStringLiteral("S19-03-armed-remove"));
  EXPECT_TRUE(p->draft().armed.isEmpty());
  EXPECT_EQ(p->findChild<QWidget*>(QStringLiteral("S19-03-extra-armed")), nullptr);
  click(p.get(), QStringLiteral("S19-save"));
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QStringLiteral("saved"); }, kWait));
  const json cond = http_.requests("PUT", QStringLiteral("/api/v1/event-rules/r1")).front().json()["conditions"];
  EXPECT_EQ(cond["suppress_s"], 30);
  EXPECT_FALSE(cond.contains("armed"));
}

// S19-06 통계 — 최근 7일 알람으로 발동 · 알람 · 오경보(30% 넘으면 ▲) · [전후 비교] → events.search
TEST_F(RulesPageTest, StatsAndCompareOpensEventSearch) {
  const qint64 now = QDateTime::currentMSecsSinceEpoch() * 1000;
  http_.route("GET", "/api/v1/alarms", [now](const auto&) {
    return Response::json(200, json::array({{{"rule_id", "r1"}, {"count", 4}, {"state", "false_alarm"}, {"opened_us", now - 1000}},
                                            {{"rule_id", "r1"}, {"count", 1}, {"state", "resolved"}, {"opened_us", now - 1000}},
                                            {{"rule_id", "r2"}, {"count", 1}, {"state", "resolved"}, {"opened_us", now - 1000}}}));
  });
  auto p = page();
  ASSERT_TRUE(p->statsLoaded());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-06-fired"))->text(), QStringLiteral("5"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S19-06-alarms"))->text(), QStringLiteral("2"));
  auto* rate = find<SymbolLabel>(p.get(), QStringLiteral("S19-06-false"));
  EXPECT_EQ(rate->text(), QStringLiteral("오경보 1 (50%)"));
  EXPECT_EQ(rate->icon(), QStringLiteral("triangle-fill"));
  auto* compare = find<QPushButton>(p.get(), QStringLiteral("S19-06-compare"));
  EXPECT_TRUE(compare->isVisible());
  const auto gets = http_.requests("GET", QStringLiteral("/api/v1/alarms"));
  ASSERT_EQ(gets.size(), 1);
  EXPECT_FALSE(gets.front().query.queryItemValue(QStringLiteral("from")).isEmpty());
  QString intent;
  QVariantMap args;
  QObject::connect(p.get(), &RulesPage::intentRequested, [&](const QString& id, const QVariantMap& a) { intent = id, args = a; });
  QTest::mouseClick(compare, Qt::LeftButton);
  EXPECT_EQ(intent, QStringLiteral("events.search"));
  EXPECT_EQ(args.value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("b")});
  EXPECT_EQ(args.value(QStringLiteral("type")).toString(), QStringLiteral("camera.intrusion"));
  // 오경보율 낮은 규칙은 ▲ 없음 · 전후 비교 숨김
  clickRow(p.get(), 1);
  EXPECT_TRUE(rate->icon().isEmpty());
  EXPECT_FALSE(compare->isVisible());
  // 삭제 창 영향 범위에 발동 수
  QDialog* dlg = p->askDelete();
  ASSERT_NE(dlg, nullptr);
  EXPECT_TRUE(find<QLabel>(dlg, QStringLiteral("dangerImpact"))->text().contains(QStringLiteral("최근 7일 발동 1회 · 알람 1건")));
  dlg->reject();
}

// 통계 API 가 없으면 그 줄만 '통계 서버 준비 중'
TEST_F(RulesPageTest, StatsServerPendingShowsNote) {
  auto p = page();
  EXPECT_FALSE(p->statsLoaded());
  auto* note = find<QLabel>(p.get(), QStringLiteral("S19-06-note"));
  EXPECT_TRUE(note->isVisible());
  EXPECT_EQ(note->text(), QStringLiteral("통계 서버 준비 중 · GET /api/v1/alarms"));
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S19-06-compare"))->isVisible());
}