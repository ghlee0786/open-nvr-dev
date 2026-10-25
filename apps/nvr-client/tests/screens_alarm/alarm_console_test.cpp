// 알람 콘솔(S16) 화면 시험 — 가짜 REST 로 대기열 정렬 · 묶음 · 상위 보고 표시 · 확인(담당) · 메모 필수 처리 · 오경보 확인
// · 상위 보고 · 모두 확인(영향 범위 · 2차 확인) · 가져오기 · 저장 실패(다시 시도 · 버리기) · 서버 전환 중 모아 두기 · 연결 끊김
// · 권한 없음 · 오류 · 서버 준비 중 · 이벤트 대체 모드 · 빈 상태 · 소리 · 깜빡임 설정 · SSE · alarm.resolve 포커스 · 처리 내역 필터
// · 재생 의도 · 설치(의도 · 동작 · 알람 범위)를 본다. 시간에 기대는 곳은 모두 조건 대기(waitUntil)다.
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/sse_client.h"
#include "screens/alarm/alarm_console.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::alarm;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitUntil;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

constexpr int kWaitMs = 15000;
constexpr qint64 kSec = 1'000'000;
constexpr qint64 kNow = 1'800'000'000LL * kSec;

class AlarmConsoleTest : public ::testing::Test {
 protected:
  void SetUp() override {
    data_dir_ = test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    alarms_ = json::array({
        {{"id", "a1"}, {"event_id", "e1"}, {"camera_id", "c1"}, {"type", "intrusion"}, {"severity", 3}, {"state", "open"}, {"opened_us", kNow - 72 * kSec}},
        {{"id", "a2"}, {"event_id", "e2"}, {"camera_id", "c2"}, {"type", "recording.gap"}, {"severity", 3}, {"state", "open"}, {"opened_us", kNow - 95 * kSec}},
        {{"id", "a3"}, {"camera_id", "c3"}, {"type", "tamper"}, {"severity", 2}, {"state", "escalated"}, {"opened_us", kNow - 208 * kSec}},
        {{"id", "a4"}, {"camera_id", "c1"}, {"type", "io"}, {"severity", 2}, {"state", "claimed"}, {"owner", "kim"}, {"count", 3}, {"opened_us", kNow - 410 * kSec}},
        {{"id", "a5"}, {"camera_id", "c2"}, {"type", "line_crossing"}, {"severity", 1}, {"state", "open"}, {"opened_us", kNow - 558 * kSec}},
    });
    closed_ = json::array({
        {{"id", "h1"}, {"camera_id", "c1"}, {"type", "intrusion"}, {"severity", 3}, {"state", "resolved"}, {"owner", "me"}, {"memo", "순찰 확인"}, {"opened_us", kNow - 3000 * kSec}, {"closed_us", kNow - 2900 * kSec}},
        {{"id", "h2"}, {"camera_id", "c2"}, {"type", "recording.gap"}, {"severity", 3}, {"state", "false_alarm"}, {"owner", "me"}, {"memo", "점검 중"}, {"opened_us", kNow - 2000 * kSec}, {"closed_us", kNow - 1900 * kSec}},
    });
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "c1"}, {"name", "주차 BulletCam7"}}, {{"id", "c2"}, {"name", "후문 BulletCam9"}}, {{"id", "c3"}, {"name", "지하 DomeCam8"}}}));
    });
    http_.route("GET", "/api/v1/alarms", [this](const FakeHttpServer::Request& req) {
      if (alarms_status_ != 200) return Response::error(alarms_status_, QStringLiteral("x"), QStringLiteral("알람 목록 실패"));
      if (req.query.hasQueryItem(QStringLiteral("state"))) return Response::json(200, {{"items", closed_}});
      return Response::json(200, {{"items", alarms_}});
    });
    http_.route(
        "POST", "/api/v1/alarms/",
        [this](const FakeHttpServer::Request& req) {
          if (post_status_ != 200) return Response::error(post_status_, QStringLiteral("internal"), QStringLiteral("저장 실패"));
          const QStringList parts = req.path.split(QLatin1Char('/'));  // "", api, v1, alarms, <id>, <verb>
          json row = {{"id", parts.value(4).toStdString()}, {"state", "claimed"}, {"owner", "me"}};
          return Response::json(200, row);
        },
        true);
    http_.route("GET", "/api/v1/events", [this](const FakeHttpServer::Request& req) {
      if (events_status_ != 200) return Response::error(events_status_, QStringLiteral("not_found"), QStringLiteral("없음"));
      const bool acked = req.query.queryItemValue(QStringLiteral("acked")) == QLatin1String("true");
      json out = json::array();
      for (const json& e : events_)
        if ((e.value("acked_us", 0LL) > 0) == acked) out.push_back(e);
      return Response::json(200, {{"events", out}, {"next_cursor", ""}});
    });
    http_.route(
        "POST", "/api/v1/events/",
        [this](const FakeHttpServer::Request& req) {
          const QString id = req.path.split(QLatin1Char('/')).value(4);
          for (json& e : events_)
            if (e["id"] == id.toStdString()) e["acked_us"] = kNow;
          return Response::json(200, {{"ok", true}});
        },
        true);
    rest_.setBaseUrl(http_.url());
  }

  std::unique_ptr<AlarmConsole> console(int sound_ms = 60000, QString settings = {}) {
    AlarmConsole::Deps d;
    d.rest = &rest_;
    d.user = QStringLiteral("me");
    d.now = [] { return kNow; };
    d.reload_ms = 600000;  // 시험은 다시 받기를 직접 부른다
    d.sound_ms = sound_ms;
    d.blink_ms = 20;
    d.settings_path = settings;
    auto c = std::make_unique<AlarmConsole>(std::move(d));
    c->resize(1440, 900);
    c->show();
    return c;
  }
  std::unique_ptr<AlarmConsole> ready(int sound_ms = 60000, QString settings = {}) {
    auto c = console(sound_ms, std::move(settings));
    EXPECT_TRUE(waitUntil([&] { return c->mode() != AlarmConsole::Mode::Unknown && !c->queue().isEmpty(); }, kWaitMs));
    return c;
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static SState state(QWidget* root, const QString& name) { return find<ui::kit::ScreenState>(root, name)->state(); }
  static QString saveState(QWidget* root) { return find<QLabel>(root, QStringLiteral("S16-04-status"))->property("saveState").toString(); }
  QList<FakeHttpServer::Request> posts(const QString& path) const { return http_.requests("POST", path); }

  QString data_dir_;
  FakeHttpServer http_;
  net::RestClient rest_;
  json alarms_, closed_;
  json events_ = json::array();
  int alarms_status_ = 200;
  int post_status_ = 200;
  int events_status_ = 200;
};

}  // namespace

TEST_F(AlarmConsoleTest, QueueSortedGroupedAndCounted) {
  auto c = ready();
  EXPECT_EQ(c->objectName(), QStringLiteral("S16"));
  EXPECT_EQ(c->mode(), AlarmConsole::Mode::Alarms);
  QStringList ids;
  for (const Alarm& a : c->queue()) ids << a.id;
  // 심각도 → 오래된 순
  EXPECT_EQ(ids, (QStringList{QStringLiteral("a2"), QStringLiteral("a1"), QStringLiteral("a4"), QStringLiteral("a3"), QStringLiteral("a5")}));
  EXPECT_EQ(find(c.get(), QStringLiteral("S16-01-row-0"))->property("alarmId").toString(), QStringLiteral("a2"));
  EXPECT_EQ(find(c.get(), QStringLiteral("S16-01-row-2"))->property("count").toInt(), 3);
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-01-row-3"))->property("escalated").toBool());   // 서버가 상위 보고
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-01-row-4"))->property("escalated").toBool());   // 미담당 9분
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-01-row-1"))->property("escalated").toBool());  // 미담당 72초
  EXPECT_EQ(c->property("pendingCount").toInt(), 5);
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-00-pending"))->text(), QStringLiteral("대기 5"));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-00-mine"))->text(), QStringLiteral("내 담당 0"));
  EXPECT_TRUE(waitUntil([&] { return c->todayCount() == 2; }, kWaitMs));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-00-today"))->text(), QStringLiteral("오늘 처리 2"));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-00-live"))->text(), QStringLiteral("● 실시간 수신"));
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-00-mode"))->isVisible());
  // 처음 고른 것은 맨 위 · 이름은 카메라 목록에서
  EXPECT_EQ(c->selected(), QStringLiteral("a2"));
  EXPECT_TRUE(waitUntil([&] { return find<QLabel>(c.get(), QStringLiteral("S16-02-title"))->text().contains(QStringLiteral("후문 BulletCam9")); }, kWaitMs));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-02-sev"))->text(), QStringLiteral("◆ 심각"));
  // 확인 전에는 처리할 수 없다
  EXPECT_FALSE(find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->isEnabled());
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-04-lock"))->isVisible());
  EXPECT_TRUE(find<QPushButton>(c.get(), QStringLiteral("S16-04-ack"))->isEnabled());
  EXPECT_FALSE(find<QPushButton>(c.get(), QStringLiteral("S16-04-take"))->isEnabled());
}

TEST_F(AlarmConsoleTest, AcknowledgeThenResolveNeedsMemo) {
  auto c = ready();
  c->select(QStringLiteral("a1"));
  find<QPushButton>(c.get(), QStringLiteral("S16-04-ack"))->click();
  ASSERT_TRUE(waitUntil([&] { return posts(QStringLiteral("/api/v1/alarms/a1/claim")).size() == 1; }, kWaitMs));
  ASSERT_TRUE(waitUntil([&] { return saveState(c.get()) == QLatin1String("acked"); }, kWaitMs));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-00-mine"))->text(), QStringLiteral("내 담당 1"));
  auto* done = find<QPushButton>(c.get(), QStringLiteral("S16-04-done"));
  ASSERT_TRUE(done->isEnabled());
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-lock"))->isVisible());

  // 메모 없이 닫기 — 막히고 오류
  done->click();
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-04-memo-error"))->isVisible());
  EXPECT_TRUE(posts(QStringLiteral("/api/v1/alarms/a1/resolve")).isEmpty());
  EXPECT_FALSE(c->closeSelected(AlarmConsole::Close::Done));

  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->setPlainText(QStringLiteral("순찰조 2 출동, 외부인 귀가 조치"));
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-memo-error"))->isVisible());
  done->click();
  ASSERT_TRUE(waitUntil([&] { return c->queue().size() == 4; }, kWaitMs));
  const auto req = posts(QStringLiteral("/api/v1/alarms/a1/resolve"));
  ASSERT_EQ(req.size(), 1);
  EXPECT_EQ(req[0].json().value("memo", ""), "순찰조 2 출동, 외부인 귀가 조치");
  EXPECT_FALSE(req[0].json().contains("result"));
  EXPECT_EQ(saveState(c.get()), QStringLiteral("saved"));
  EXPECT_TRUE(waitUntil([&] { return c->todayCount() == 3; }, kWaitMs));
  EXPECT_NE(c->selected(), QStringLiteral("a1"));
  EXPECT_TRUE(find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->toPlainText().isEmpty());
}

TEST_F(AlarmConsoleTest, FalseAlarmNeedsConfirmAndEscalateKeepsAlarm) {
  auto c = ready();
  c->select(QStringLiteral("a2"));
  c->acknowledge();
  ASSERT_TRUE(waitUntil([&] { return find<QPushButton>(c.get(), QStringLiteral("S16-04-false"))->isEnabled(); }, kWaitMs));
  auto* confirm = find(c.get(), QStringLiteral("S16-04-false-confirm"));
  find<QPushButton>(c.get(), QStringLiteral("S16-04-false"))->click();
  EXPECT_FALSE(confirm->isVisible());  // 메모가 없으면 확인을 열지 않는다
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-04-memo-error"))->isVisible());
  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->setPlainText(QStringLiteral("점검 중 끊김"));
  find<QPushButton>(c.get(), QStringLiteral("S16-04-false"))->click();
  ASSERT_TRUE(confirm->isVisible());
  find<QPushButton>(c.get(), QStringLiteral("S16-04-false-no"))->click();
  EXPECT_FALSE(confirm->isVisible());
  EXPECT_TRUE(posts(QStringLiteral("/api/v1/alarms/a2/resolve")).isEmpty());
  find<QPushButton>(c.get(), QStringLiteral("S16-04-false"))->click();
  find<QPushButton>(c.get(), QStringLiteral("S16-04-false-yes"))->click();
  ASSERT_TRUE(waitUntil([&] { return posts(QStringLiteral("/api/v1/alarms/a2/resolve")).size() == 1; }, kWaitMs));
  EXPECT_EQ(posts(QStringLiteral("/api/v1/alarms/a2/resolve"))[0].json().value("result", ""), "false_alarm");
  ASSERT_TRUE(waitUntil([&] { return c->queue().size() == 4; }, kWaitMs));

  // 상위 보고 — 메모와 함께 보내고 대기열에 ⇧ 로 남는다
  c->select(QStringLiteral("a1"));
  c->acknowledge();
  ASSERT_TRUE(waitUntil([&] { return find<QPushButton>(c.get(), QStringLiteral("S16-04-escalate"))->isEnabled(); }, kWaitMs));
  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->setPlainText(QStringLiteral("112 신고 필요 — 상황실 보고"));
  find<QPushButton>(c.get(), QStringLiteral("S16-04-escalate"))->click();
  ASSERT_TRUE(waitUntil([&] { return posts(QStringLiteral("/api/v1/alarms/a1/escalate")).size() == 1; }, kWaitMs));
  ASSERT_TRUE(waitUntil([&] { return saveState(c.get()) == QLatin1String("saved"); }, kWaitMs));
  EXPECT_EQ(posts(QStringLiteral("/api/v1/alarms/a1/escalate"))[0].json().value("memo", ""), "112 신고 필요 — 상황실 보고");
  EXPECT_EQ(c->queue().size(), 4);
}

TEST_F(AlarmConsoleTest, AckAllShowsImpactAndNeedsSecondConfirm) {
  auto c = ready();
  auto* dlg = qobject_cast<ui::kit::DangerConfirm*>(c->askAckAll());
  ASSERT_NE(dlg, nullptr);
  const QString impact = find<QLabel>(dlg, QStringLiteral("dangerImpact"))->text();
  EXPECT_TRUE(impact.contains(QStringLiteral("4건"))) << impact.toStdString();        // a1 a2 a3 a5
  EXPECT_TRUE(impact.contains(QStringLiteral("심각 2건"))) << impact.toStdString();
  EXPECT_TRUE(impact.contains(QStringLiteral("다른 사람 담당 1건"))) << impact.toStdString();  // a4(kim)
  EXPECT_FALSE(dlg->executeButton()->isEnabled());
  dlg->reasonEdit()->setText(QStringLiteral("야간 일괄 확인"));
  EXPECT_FALSE(dlg->executeButton()->isEnabled());  // 대상 이름을 넣어야 켜진다
  dlg->nameEdit()->setText(QStringLiteral("모두 확인"));
  ASSERT_TRUE(dlg->executeButton()->isEnabled());
  dlg->executeButton()->click();
  ASSERT_TRUE(waitUntil([&] {
    int n = 0;
    for (const char* id : {"a1", "a2", "a3", "a5"}) n += posts(QStringLiteral("/api/v1/alarms/%1/claim").arg(QLatin1String(id))).size();
    return n == 4;
  }, kWaitMs));
  EXPECT_TRUE(posts(QStringLiteral("/api/v1/alarms/a4/claim")).isEmpty());
  EXPECT_EQ(posts(QStringLiteral("/api/v1/alarms/a1/claim"))[0].json().value("reason", ""), "야간 일괄 확인");
  ASSERT_TRUE(waitUntil([&] { return !find<QPushButton>(c.get(), QStringLiteral("S16-00-ack-all"))->isEnabled(); }, kWaitMs));
  EXPECT_EQ(c->askAckAll(), nullptr);
  EXPECT_FALSE(c->soundActive());
  EXPECT_FALSE(c->blinking());
}

TEST_F(AlarmConsoleTest, TakeOverOthersAlarm) {
  auto c = ready();
  c->select(QStringLiteral("a4"));
  EXPECT_FALSE(find<QPushButton>(c.get(), QStringLiteral("S16-04-ack"))->isEnabled());
  auto* take = find<QPushButton>(c.get(), QStringLiteral("S16-04-take"));
  ASSERT_TRUE(take->isEnabled());
  EXPECT_TRUE(find<QLabel>(c.get(), QStringLiteral("S16-04-lock"))->text().contains(QStringLiteral("kim")));
  take->click();
  ASSERT_TRUE(waitUntil([&] { return posts(QStringLiteral("/api/v1/alarms/a4/claim")).size() == 1; }, kWaitMs));
  ASSERT_TRUE(waitUntil([&] { return find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->isEnabled(); }, kWaitMs));
  EXPECT_FALSE(take->isEnabled());
}

TEST_F(AlarmConsoleTest, SaveFailureKeepsMemoRetryAndDiscard) {
  auto c = ready();
  c->select(QStringLiteral("a1"));
  c->acknowledge();
  ASSERT_TRUE(waitUntil([&] { return find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->isEnabled(); }, kWaitMs));
  post_status_ = 500;
  auto* memo = find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"));
  memo->setPlainText(QStringLiteral("현장 확인 · 이상 없음"));
  ASSERT_TRUE(c->closeSelected(AlarmConsole::Close::Done));
  ASSERT_TRUE(waitUntil([&] { return saveState(c.get()) == QLatin1String("failed"); }, kWaitMs));
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-04-fail"))->isVisible());
  EXPECT_TRUE(find<QLabel>(c.get(), QStringLiteral("S16-04-fail-text"))->text().contains(QStringLiteral("저장 안 됨")));
  EXPECT_EQ(memo->toPlainText(), QStringLiteral("현장 확인 · 이상 없음"));  // 메모를 잃지 않는다
  EXPECT_EQ(c->queue().size(), 5);

  // 다시 시도 → 성공
  post_status_ = 200;
  find<QPushButton>(c.get(), QStringLiteral("S16-04-retry"))->click();
  ASSERT_TRUE(waitUntil([&] { return c->queue().size() == 4; }, kWaitMs));
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-fail"))->isVisible());
  EXPECT_EQ(posts(QStringLiteral("/api/v1/alarms/a1/resolve")).size(), 2);

  // 버리기 — 메모를 지우고 띠를 닫는다(알람은 그대로)
  c->select(QStringLiteral("a2"));
  c->acknowledge();
  ASSERT_TRUE(waitUntil([&] { return find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->isEnabled(); }, kWaitMs));
  post_status_ = 500;
  memo->setPlainText(QStringLiteral("버릴 메모"));
  ASSERT_TRUE(c->closeSelected(AlarmConsole::Close::Done));
  ASSERT_TRUE(waitUntil([&] { return saveState(c.get()) == QLatin1String("failed"); }, kWaitMs));
  find<QPushButton>(c.get(), QStringLiteral("S16-04-discard"))->click();
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-fail"))->isVisible());
  EXPECT_TRUE(memo->toPlainText().isEmpty());
  EXPECT_EQ(c->queue().size(), 4);
}

TEST_F(AlarmConsoleTest, SwitchingHoldsSendsUntilRestored) {
  auto c = ready();
  c->setSwitching(true);
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-00-switching"))->isVisible());
  EXPECT_TRUE(find<QLabel>(c.get(), QStringLiteral("S16-00-live"))->text().startsWith(QStringLiteral("○ 수신 중단")));
  c->select(QStringLiteral("a1"));
  c->acknowledge();
  EXPECT_EQ(c->pendingSends(), 1);
  EXPECT_EQ(saveState(c.get()), QStringLiteral("pending"));
  // 확인은 화면에 먼저 반영 — 메모를 적어 처리도 모아 둔다
  ASSERT_TRUE(find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->isEnabled());
  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->setPlainText(QStringLiteral("전환 중 메모"));
  ASSERT_TRUE(c->closeSelected(AlarmConsole::Close::Done));
  EXPECT_EQ(c->pendingSends(), 2);
  EXPECT_FALSE(find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->isEnabled());  // 이미 보낼 처리가 있다
  QTest::qWait(100);
  EXPECT_TRUE(posts(QStringLiteral("/api/v1/alarms/a1/claim")).isEmpty());

  c->onSessionRestored();
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-00-switching"))->isVisible());
  ASSERT_TRUE(waitUntil([&] { return posts(QStringLiteral("/api/v1/alarms/a1/resolve")).size() == 1; }, kWaitMs));
  EXPECT_EQ(posts(QStringLiteral("/api/v1/alarms/a1/claim")).size(), 1);
  EXPECT_EQ(posts(QStringLiteral("/api/v1/alarms/a1/resolve"))[0].json().value("memo", ""), "전환 중 메모");
  EXPECT_EQ(c->pendingSends(), 0);
}

TEST_F(AlarmConsoleTest, ConnectionLossKeepsSendForLater) {
  auto c = ready();
  c->select(QStringLiteral("a2"));
  http_.close();
  c->acknowledge();
  ASSERT_TRUE(waitUntil([&] { return c->pendingSends() == 1; }, kWaitMs));
  EXPECT_EQ(saveState(c.get()), QStringLiteral("pending"));
  ASSERT_TRUE(http_.restart());
  c->onSessionRestored();
  ASSERT_TRUE(waitUntil([&] { return posts(QStringLiteral("/api/v1/alarms/a2/claim")).size() == 1; }, kWaitMs));
  EXPECT_TRUE(waitUntil([&] { return c->pendingSends() == 0 && saveState(c.get()) == QLatin1String("acked"); }, kWaitMs));
}

TEST_F(AlarmConsoleTest, NoPermissionErrorAndRetry) {
  alarms_status_ = 403;
  auto c = console();
  ASSERT_TRUE(waitUntil([&] { return state(c.get(), QStringLiteral("S16-state")) == SState::NoPermission; }, kWaitMs));
  alarms_status_ = 500;
  c->reload();
  ASSERT_TRUE(waitUntil([&] { return state(c.get(), QStringLiteral("S16-state")) == SState::Error; }, kWaitMs));
  alarms_status_ = 200;
  c->reload();
  ASSERT_TRUE(waitUntil([&] { return state(c.get(), QStringLiteral("S16-state")) == SState::Ready && c->queue().size() == 5; }, kWaitMs));
}

TEST_F(AlarmConsoleTest, ServerPendingWhenNeitherAlarmsNorEvents) {
  alarms_status_ = 404;
  events_status_ = 404;
  auto c = console();
  ASSERT_TRUE(waitUntil([&] { return state(c.get(), QStringLiteral("S16-state")) == SState::ServerPending; }, kWaitMs));
}

TEST_F(AlarmConsoleTest, EventFallbackGroupsAndAcksWithMemo) {
  alarms_status_ = 404;
  events_ = json::array({
      {{"id", "e1"}, {"camera_id", "c1"}, {"type", "camera.offline"}, {"severity", 3}, {"start_us", kNow - 100 * kSec}},
      {{"id", "e2"}, {"camera_id", "c1"}, {"type", "camera.offline"}, {"severity", 2}, {"start_us", kNow - 90 * kSec}},
      {{"id", "e3"}, {"camera_id", "c2"}, {"type", "camera.online"}, {"severity", 1}, {"start_us", kNow - 80 * kSec}},
      {{"id", "e4"}, {"camera_id", "c2"}, {"type", "camera.online"}, {"severity", 1}, {"start_us", kNow - 5000 * kSec}, {"acked_us", kNow - 4000 * kSec}},
  });
  auto c = ready();
  ASSERT_EQ(c->mode(), AlarmConsole::Mode::Events);
  ASSERT_EQ(c->queue().size(), 2);
  EXPECT_EQ(c->queue()[0].id, QStringLiteral("e1"));
  EXPECT_EQ(c->queue()[0].count, 2);
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-00-mode"))->isVisible());
  EXPECT_TRUE(waitUntil([&] { return c->todayCount() == 1; }, kWaitMs));
  // 담당자 · 상위 보고는 서버 준비 중 — 숨기지 않고 비활성 + 툴팁
  auto* take = find<QPushButton>(c.get(), QStringLiteral("S16-04-take"));
  EXPECT_FALSE(take->isEnabled());
  EXPECT_TRUE(take->toolTip().contains(QStringLiteral("서버 준비 중")));

  c->acknowledge();  // 이 관제석에서만
  ASSERT_TRUE(find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->isEnabled());
  auto* esc = find<QPushButton>(c.get(), QStringLiteral("S16-04-escalate"));
  EXPECT_FALSE(esc->isEnabled());
  EXPECT_TRUE(esc->toolTip().contains(QStringLiteral("서버 준비 중")));
  EXPECT_TRUE(posts(QStringLiteral("/api/v1/alarms/e1/claim")).isEmpty());
  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->setPlainText(QStringLiteral("시설팀 점검 요청"));
  ASSERT_TRUE(c->closeSelected(AlarmConsole::Close::Done));
  ASSERT_TRUE(waitUntil([&] { return c->queue().size() == 1; }, kWaitMs));
  ASSERT_EQ(posts(QStringLiteral("/api/v1/events/e1/ack")).size(), 1);
  ASSERT_EQ(posts(QStringLiteral("/api/v1/events/e2/ack")).size(), 1);  // 묶음의 이벤트 모두
  EXPECT_EQ(posts(QStringLiteral("/api/v1/events/e2/ack"))[0].json().value("memo", ""), "시설팀 점검 요청");

  // 다시 받아도 확인 표시를 잃지 않고 · 오경보는 메모 앞에 표시
  c->acknowledge();
  c->reload();
  ASSERT_TRUE(waitUntil([&] { return http_.requests("GET", QStringLiteral("/api/v1/events")).size() >= 4; }, kWaitMs));
  ASSERT_TRUE(waitUntil([&] { return !c->queue().isEmpty() && c->queue()[0].acked; }, kWaitMs));
  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->setPlainText(QStringLiteral("정상 재연결"));
  c->askFalseAlarm();
  find<QPushButton>(c.get(), QStringLiteral("S16-04-false-yes"))->click();
  ASSERT_TRUE(waitUntil([&] { return c->queue().isEmpty(); }, kWaitMs));
  EXPECT_EQ(posts(QStringLiteral("/api/v1/events/e3/ack"))[0].json().value("memo", ""), "[오경보] 정상 재연결");
  // 빈 상태 — 원인 + 다음 행동(처리 내역 검색)
  auto* qs = find<ui::kit::ScreenState>(c.get(), QStringLiteral("S16-01-state"));
  ASSERT_EQ(qs->state(), SState::Empty);
  EXPECT_EQ(find<QLabel>(qs, QStringLiteral("stateTitle"))->text(), QStringLiteral("모든 알람을 처리했습니다"));
  find<QPushButton>(qs, QStringLiteral("stateAction"))->click();
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-01-history"))->isVisible());
}

TEST_F(AlarmConsoleTest, SoundAndBlinkSettings) {
  const QString ini = data_dir_ + QStringLiteral("/client.ini");
  {
    auto c = ready(20, ini);
    EXPECT_TRUE(c->soundEnabled());
    EXPECT_TRUE(c->soundActive());  // 확인 안 한 ◆ 심각
    ASSERT_TRUE(waitUntil([&] { return c->soundCount() >= 2; }, kWaitMs));  // 반복
    EXPECT_TRUE(c->blinking());
    ASSERT_TRUE(waitUntil([&] { return find(c.get(), QStringLiteral("S16-01-row-0"))->property("flash").toBool(); }, kWaitMs));
    find<QCheckBox>(c.get(), QStringLiteral("S16-05-sound"))->setChecked(false);
    find<QCheckBox>(c.get(), QStringLiteral("S16-05-blink"))->setChecked(false);
    EXPECT_FALSE(c->soundActive());
    EXPECT_FALSE(c->blinking());
    EXPECT_FALSE(find(c.get(), QStringLiteral("S16-01-row-0"))->property("flash").toBool());
  }
  // 설정은 이 PC 에 남는다
  auto c = ready(60000, ini);
  EXPECT_FALSE(c->soundEnabled());
  EXPECT_FALSE(c->blinkEnabled());
  EXPECT_FALSE(find<QCheckBox>(c.get(), QStringLiteral("S16-05-sound"))->isChecked());
  c->setSoundEnabled(true);
  // 심각 두 건을 확인하면 소리가 멎는다
  for (const char* id : {"a1", "a2"}) {
    c->select(QString::fromLatin1(id));
    c->acknowledge();
  }
  ASSERT_TRUE(waitUntil([&] { return !c->soundActive(); }, kWaitMs));
}

TEST_F(AlarmConsoleTest, SseAlarmUpsertAndCritical) {
  auto c = ready();
  QSignalSpy critical(c.get(), &AlarmConsole::criticalArrived);
  net::SseEvent ev;
  ev.event = QStringLiteral("alarm");
  ev.data = {{"id", "a9"}, {"camera_id", "c3"}, {"type", "intrusion"}, {"severity", 3}, {"state", "open"}, {"opened_us", kNow - 200 * kSec}};
  c->handleSse(ev);
  EXPECT_EQ(c->queue().size(), 6);
  EXPECT_EQ(c->queue()[0].id, QStringLiteral("a9"));  // 가장 오래된 심각
  EXPECT_EQ(critical.count(), 1);
  // 다른 관제석이 닫았다 — 대기열에서 빠지고 오늘 처리가 는다
  const int today = c->todayCount();
  ev.data = {{"id", "a9"}, {"camera_id", "c3"}, {"severity", 3}, {"state", "resolved"}, {"closed_us", kNow}};
  c->handleSse(ev);
  EXPECT_EQ(c->queue().size(), 5);
  EXPECT_EQ(c->todayCount(), today + 1);
  // 보통 알람은 창을 띄우지 않는다
  ev.data = {{"id", "a10"}, {"camera_id", "c3"}, {"severity", 1}, {"state", "open"}, {"opened_us", kNow}};
  c->handleSse(ev);
  EXPECT_EQ(critical.count(), 1);
}

TEST_F(AlarmConsoleTest, FocusAlarmFromIntentArgs) {
  auto c = console();
  c->focusAlarm(QString(), QStringLiteral("e1"), QString());  // 받기 전에 와도 받은 뒤 고른다
  ASSERT_TRUE(waitUntil([&] { return c->selected() == QLatin1String("a1"); }, kWaitMs));
  c->focusAlarm(QString(), QString(), QStringLiteral("c3"));
  EXPECT_EQ(c->selected(), QStringLiteral("a3"));
  c->focusAlarm(QStringLiteral("a5"), QString(), QString());
  EXPECT_EQ(c->selected(), QStringLiteral("a5"));
}

TEST_F(AlarmConsoleTest, HistoryFilterAndReplayIntent) {
  auto c = ready();
  QSignalSpy intents(c.get(), &AlarmConsole::intentRequested);
  find<QPushButton>(c.get(), QStringLiteral("S16-02-replay"))->click();
  ASSERT_EQ(intents.count(), 1);
  EXPECT_EQ(intents[0][0].toString(), QStringLiteral("playback.open"));
  const QVariantMap args = intents[0][1].toMap();
  EXPECT_EQ(args.value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("c2")});
  EXPECT_EQ(args.value(QStringLiteral("at_us")).toLongLong(), kNow - 95 * kSec - 5 * kSec);

  find<QPushButton>(c.get(), QStringLiteral("S16-01-tab-history"))->click();
  auto* list = find<QListWidget>(c.get(), QStringLiteral("S16-01-history-list"));
  ASSERT_TRUE(waitUntil([&] { return c->history().size() == 2; }, kWaitMs));
  EXPECT_EQ(list->count(), 2);
  EXPECT_TRUE(list->item(0)->text().contains(QStringLiteral("오경보")));  // 최근 것이 위
  find<QComboBox>(c.get(), QStringLiteral("S16-01-history-result"))->setCurrentIndex(1);  // 조치 완료
  find<QPushButton>(c.get(), QStringLiteral("S16-01-history-search"))->click();
  ASSERT_TRUE(waitUntil([&] { return c->history().size() == 1; }, kWaitMs));
  EXPECT_TRUE(list->item(0)->text().contains(QStringLiteral("순찰 확인")));
  find<QComboBox>(c.get(), QStringLiteral("S16-01-history-result"))->setCurrentIndex(0);
  find<QLineEdit>(c.get(), QStringLiteral("S16-01-history-text"))->setText(QStringLiteral("후문"));
  c->searchHistory();
  ASSERT_TRUE(waitUntil([&] { return c->history().size() == 1 && c->history()[0].id == QLatin1String("h2"); }, kWaitMs));
  find<QLineEdit>(c.get(), QStringLiteral("S16-01-history-text"))->setText(QStringLiteral("없는 카메라"));
  c->searchHistory();
  ASSERT_TRUE(waitUntil([&] { return state(c.get(), QStringLiteral("S16-01-history-state")) == SState::Empty; }, kWaitMs));
  const auto gets = http_.requests("GET", QStringLiteral("/api/v1/alarms"));
  ASSERT_FALSE(gets.isEmpty());
  EXPECT_TRUE(gets.back().query.hasQueryItem(QStringLiteral("from")));
}

TEST_F(AlarmConsoleTest, InstallRegistersIntentsActionsAndAlarmScope) {
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx;
  ctx.rest = &rest_;
  ctx.actions = &registry;
  ctx.window = &window;
  ctx.host = &host;
  screens::installAlarm(ctx);
  EXPECT_TRUE(host.hasIntent(QStringLiteral("alarm.console")));
  EXPECT_TRUE(host.hasIntent(QStringLiteral("alarm.resolve")));
  ASSERT_NE(registry.action(QStringLiteral("alarm.done")), nullptr);
  EXPECT_EQ(registry.key(QStringLiteral("alarm.done")), QKeySequence(Qt::Key_F9));
  EXPECT_EQ(registry.key(QStringLiteral("alarm.false_alarm")), QKeySequence(Qt::Key_F10));
  EXPECT_EQ(registry.key(QStringLiteral("alarm.next")), QKeySequence(Qt::Key_F12));
  EXPECT_TRUE(registry.conflicts().isEmpty());
  window.show();

  host.invoke(QStringLiteral("alarm.resolve"), {{QStringLiteral("alarm"), QStringLiteral("a4")}});
  QWidget* tool = window.toolWindow(QStringLiteral("alarm"));
  ASSERT_NE(tool, nullptr);
  auto* c = tool->findChild<AlarmConsole*>(QStringLiteral("S16"));
  ASSERT_NE(c, nullptr);
  ASSERT_TRUE(waitUntil([&] { return c->selected() == QLatin1String("a4"); }, kWaitMs));
  EXPECT_GE(tool->width(), 1440);
  // 알람 범위 — 콘솔 창이 활성일 때만
  tool->activateWindow();
  ASSERT_TRUE(waitUntil([&] { return registry.activeScopes().contains(actions::Scope::Alarm); }, kWaitMs));
  EXPECT_TRUE(registry.action(QStringLiteral("alarm.ack"))->isEnabled());
  // 동작 → 콘솔: 다음 알람(F12)
  registry.action(QStringLiteral("alarm.next"))->trigger();
  EXPECT_EQ(c->selected(), QStringLiteral("a3"));
  window.activateWindow();
  ASSERT_TRUE(waitUntil([&] { return !registry.activeScopes().contains(actions::Scope::Alarm); }, kWaitMs));
  EXPECT_FALSE(registry.action(QStringLiteral("alarm.ack"))->isEnabled());
  tool->hide();
}
