// 알람 콘솔(S16) 화면 시험 — 가짜 REST 로 대기열 정렬 · 묶음 · 상위 보고 표시 · 담당 · 메모 필수 처리 · 오경보 확인
// · 상위 보고(담당 유지) · 모두 확인(영향 범위 · 2차 확인) · 가져오기 · 저장 실패(다시 시도 · 버리기) · 서버 전환 중 모아 두기
// · 연결 끊김 · 권한 없음 · 오류 · 서버 준비 중 · 이벤트 대체 모드 · 빈 상태 · 소리 · 깜빡임 설정 · SSE · alarm.resolve 포커스
// · 재생 의도 · 설치(의도 · 동작 · 알람 범위 · AppBar), 그리고 캔버스 Alarm.dc.html 의 DCLogic 핸들러 19개의 상태 전환
// (q.pick sp.pick qk.pick nb.pick claim resolve askFalse doFalse cancelFalse escalate next closeToast toggleSound monSet
// monNone hoAsk hoCancel hoDo setTheme)을 본다. 시간에 기대는 곳은 모두 조건 대기(waitUntil)이고 시계는 now_ 로 움직인다.
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QTest>
#include <QToolButton>
#include <gtest/gtest.h>

#include <QMenu>

#include "actions/action_registry.h"
#include "layout/layout_model.h"
#include "monitors/screen_ref.h"
#include "ui/app_bar.h"
#include "screens/alarm/alarm_replay.h"
#include "net/rest_client.h"
#include "net/sse_client.h"
#include "screens/alarm/alarm_console.h"
#include "screens/alarm/alarm_widgets.h"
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
        {{"id", "a1"}, {"event_id", "e1"}, {"camera_id", "c1"}, {"type", "intrusion"}, {"severity", 3}, {"state", "open"}, {"opened_us", kNow - 72 * kSec},
         {"summary", "영역 펜스 안쪽 · 사람 1"}, {"nearby_camera_ids", json::array({"c3", "c2"})},
         {"sop", json::array({"영상으로 사람 확인", {{"label", "순찰조 호출"}, {"done", true}}, "현장 도착 확인"})}},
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
      return Response::json(200, json::array({{{"id", "c1"}, {"name", "주차 BulletCam7"}, {"location", "주차장 › 지상 A구역"}},
                                              {{"id", "c2"}, {"name", "후문 BulletCam9"}},
                                              {{"id", "c3"}, {"name", "지하 DomeCam8"}}}));
    });
    http_.route("GET", "/api/v1/users", [](const auto&) {
      return Response::json(200, json::array({{{"username", "me"}}, {{"username", "park"}, {"display_name", "박야간 · 관제 2조"}}}));
    });
    http_.route("GET", "/api/v1/alarms", [this](const FakeHttpServer::Request& req) {
      if (alarms_status_ != 200) return Response::error(alarms_status_, QStringLiteral("x"), QStringLiteral("알람 목록 실패"));
      // 서버(6526)처럼 state 로 거른다 — 큐는 열린 상태들, 오늘 처리 수는 닫힌 상태들
      if (req.query.queryItemValue(QStringLiteral("state")).contains(QStringLiteral("resolved"))) return Response::json(200, {{"items", closed_}});
      return Response::json(200, {{"items", alarms_}});
    });
    http_.route(
        "POST", "/api/v1/alarms/",
        [this](const FakeHttpServer::Request& req) {
          if (post_status_ != 200) return Response::error(post_status_, QStringLiteral("internal"), QStringLiteral("저장 실패"));
          const QStringList parts = req.path.split(QLatin1Char('/'));  // "", api, v1, alarms, <id>, <verb>
          json row = {{"id", parts.value(4).toStdString()}, {"state", parts.value(5) == "escalate" ? "escalated" : "claimed"}, {"owner", "me"}};
          return Response::json(200, row);
        },
        true);
    http_.route("POST", "/api/v1/handovers", [this](const FakeHttpServer::Request&) {
      if (handover_status_ != 200) return Response::error(handover_status_, QStringLiteral("not_found"), QStringLiteral("없음"));
      return Response::json(200, {{"id", "ho1"}});
    });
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
    d.now = [this] { return now_; };
    d.reload_ms = 600000;  // 시험은 다시 받기를 직접 부른다
    d.sound_ms = sound_ms;
    d.blink_ms = 20;
    d.settings_path = settings;
    d.screens = screens_;
    d.has_permission = permission_;
    d.session = session_;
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
  // 고른 알람을 담당하고 처리할 수 있을 때까지
  void claim(AlarmConsole* c, const QString& id) {
    c->select(id);
    c->acknowledge();
    ASSERT_TRUE(waitUntil([&] { return find<QPushButton>(c, QStringLiteral("S16-04-done"))->isEnabled(); }, kWaitMs)) << id.toStdString();
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static QString symText(QWidget* root, const QString& name) { return find<SymLabel>(root, name)->text(); }
  static SState state(QWidget* root, const QString& name) { return find<ui::kit::ScreenState>(root, name)->state(); }
  static QString saveState(QWidget* root) { return find<QLabel>(root, QStringLiteral("S16-04-status"))->property("saveState").toString(); }
  QList<FakeHttpServer::Request> posts(const QString& path) const { return http_.requests("POST", path); }
  // 큐 읽기(GET /api/v1/alarms?state=open,…) 횟수 — 오늘 처리 수 읽기(state=resolved,…)는 세지 않는다
  int queueReads() const {
    int n = 0;
    for (const auto& r : http_.requests("GET", QStringLiteral("/api/v1/alarms")))
      if (!r.query.queryItemValue(QStringLiteral("state")).contains(QStringLiteral("resolved"))) ++n;
    return n;
  }

  // 지금 연결된 모니터 셋(시리얼 SN1 · SN2 · SN3) — S3-05 알람 모니터 지정을 찾는 데 쓴다
  static std::vector<monitors::ScreenRef> threeScreens() {
    std::vector<monitors::ScreenRef> out;
    for (int i = 0; i < 3; ++i) {
      monitors::ScreenRef r;
      r.serial = "SN" + std::to_string(i + 1);
      r.name = "DELL " + std::to_string(i + 1);
      r.index = i;
      r.geometry = QRect(1920 * i, 0, 1920, 1080);
      out.push_back(r);
    }
    return out;
  }
  // client.ini 에 S3-05 알람 모니터(monitors/alarm_monitor)와 관제석 이름을 적는다
  static void assignAlarmMonitor(const QString& ini, const char* serial, int index) {
    monitors::ScreenRef r;
    r.serial = serial;
    r.name = std::string("DELL ") + serial;
    r.index = index;
    r.geometry = QRect(1920 * index, 0, 1920, 1080);
    QSettings s(ini, QSettings::IniFormat);
    s.setValue(QStringLiteral("monitors/alarm_monitor"), QString::fromStdString(monitors::toJson(r).dump()));
    s.setValue(QStringLiteral("station/name"), QStringLiteral("관제석 2"));
  }

  QString data_dir_;
  qint64 now_ = kNow;
  std::function<std::vector<monitors::ScreenRef>()> screens_;
  std::function<bool(const QString&)> permission_;
  net::SessionManager* session_ = nullptr;  // 로그아웃을 보는 시험만
  FakeHttpServer http_;
  net::RestClient rest_;
  json alarms_, closed_;
  json events_ = json::array();
  int alarms_status_ = 200;
  int post_status_ = 200;
  int events_status_ = 200;
  int handover_status_ = 200;
};

}  // namespace

TEST_F(AlarmConsoleTest, QueueSortedGroupedAndCounted) {
  auto c = ready();
  EXPECT_EQ(c->objectName(), QStringLiteral("S16"));
  EXPECT_EQ(c->mode(), AlarmConsole::Mode::Alarms);
  QStringList ids;
  for (const Alarm& a : c->queue()) ids << a.id;
  // 설계 문서 S16-01 — 심각도 → 오래된 순(담당자는 순서에 넣지 않는다: kim 담당 a4 가 더 오래되어 a3 위)
  EXPECT_EQ(ids, (QStringList{QStringLiteral("a2"), QStringLiteral("a1"), QStringLiteral("a4"), QStringLiteral("a3"), QStringLiteral("a5")}));
  EXPECT_EQ(find(c.get(), QStringLiteral("S16-01-row-0"))->property("alarmId").toString(), QStringLiteral("a2"));
  EXPECT_EQ(find(c.get(), QStringLiteral("S16-01-row-2"))->property("count").toInt(), 3);
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-01-row-3"))->property("escalated").toBool());  // 서버가 상위 보고(state escalated)
  EXPECT_NE(c->findChild<QLabel*>(QStringLiteral("S16-01-esc-3")), nullptr);                   // "⇧ 상위 보고"  // 미담당 9분이어도 서버가 상위 보고하지 않았으면 ⇧ 없음(캔버스 AL-0224)
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-01-row-4"))->property("escalated").toBool());
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-01-row-1"))->property("escalated").toBool());
  EXPECT_EQ(c->property("pendingCount").toInt(), 5);
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-00-pending"))->text(), QStringLiteral("대기 5"));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-00-mine"))->text(), QStringLiteral("내 담당 0"));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-01-count"))->text(), QStringLiteral("5"));
  EXPECT_TRUE(waitUntil([&] { return c->todayCount() == 2; }, kWaitMs));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-00-today"))->text(), QStringLiteral("오늘 처리 2"));
  // 상태 기호는 SVG 아이콘 + 글자
  EXPECT_EQ(symText(c.get(), QStringLiteral("S16-00-live")), QStringLiteral("실시간 수신"));
  EXPECT_EQ(find<SymLabel>(c.get(), QStringLiteral("S16-00-live"))->icon(), QStringLiteral("record-fill"));
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-00-mode"))->isVisible());
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-00-rotation"))->isVisible());  // 미처리 심각 알람 — 순환 멈춤
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-00-rotation"))->text(), QStringLiteral("순환 멈춤"));
  // ● 보통 은 글리프가 아니라 직접 그린 채운 원("dot")
  {
    QWidget* row4 = find(c.get(), QStringLiteral("S16-01-row-4"));
    EXPECT_EQ(row4->property("alarmId").toString(), QStringLiteral("a5"));
    auto* sym = row4->findChild<SymLabel*>();
    ASSERT_NE(sym, nullptr);
    EXPECT_EQ(sym->icon(), QStringLiteral("dot"));
    EXPECT_EQ(sym->text(), QStringLiteral("보통"));
  }
  // 처음 고른 것은 맨 위 · 이름은 카메라 목록에서
  EXPECT_EQ(c->selected(), QStringLiteral("a2"));
  EXPECT_TRUE(waitUntil([&] { return find<QLabel>(c.get(), QStringLiteral("S16-02-title"))->text().contains(QStringLiteral("후문 BulletCam9")); }, kWaitMs));
  EXPECT_EQ(symText(c.get(), QStringLiteral("S16-02-sev")), QStringLiteral("심각"));
  EXPECT_EQ(find<SymLabel>(c.get(), QStringLiteral("S16-02-sev"))->icon(), QStringLiteral("diamond-fill"));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-02-id"))->text(), QStringLiteral("a2"));
  // 담당 전 — [담당하기] 만, 처리 카드는 "담당한 뒤 처리할 수 있습니다."
  EXPECT_TRUE(find<QPushButton>(c.get(), QStringLiteral("S16-04-ack"))->isVisible());
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-take"))->isVisible());
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-02-mine"))->isVisible());
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-04-lock"))->isVisible());
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-body"))->isVisible());
  EXPECT_FALSE(find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->isEnabled());
  // 알람 영상 — 반복 시작 시각은 이벤트 5초 전
  EXPECT_TRUE(find<QLabel>(c.get(), QStringLiteral("S16-02-replay-time"))->text().endsWith(QStringLiteral(".000 ▶")));
}

// q.pick — 줄을 누르면 고르고 메모 오류 · 오경보 확인 · 라이브 칸을 되돌린다(셋 다 켠 뒤 눌러 본다)
// spare 25(서버 ui2 6571): 「오늘 처리」 는 닫힌 시각으로 센다 — opened 범위(from · to)로 읽으면 어제 열려 오늘 닫힌 알람이 빠진다
TEST_F(AlarmConsoleTest, TodayCountReadsByClosedRange) {
  auto c = ready();
  ASSERT_TRUE(waitUntil([&] { return c->todayCount() == 2; }, kWaitMs));
  const qint64 start = QDateTime::fromMSecsSinceEpoch(kNow / 1000).date().startOfDay().toMSecsSinceEpoch() * 1000;
  bool seen = false;
  for (const auto& r : http_.requests("GET", QStringLiteral("/api/v1/alarms"))) {
    if (!r.query.queryItemValue(QStringLiteral("state")).contains(QStringLiteral("resolved"))) continue;
    seen = true;
    EXPECT_EQ(r.query.queryItemValue(QStringLiteral("closed_from")), QString::number(start));
    EXPECT_EQ(r.query.queryItemValue(QStringLiteral("closed_to")), QString::number(kNow + 1));
    EXPECT_FALSE(r.query.hasQueryItem(QStringLiteral("from")));
    EXPECT_FALSE(r.query.hasQueryItem(QStringLiteral("to")));
  }
  EXPECT_TRUE(seen);
}

// spare 26(리뷰 MINOR, 총괄 예외): 로그아웃하면 앞 사용자의 대기열을 곧바로 비운다 — 다음 다시 받기(15초)까지 보이지 않게
TEST_F(AlarmConsoleTest, LogoutClearsPreviousUsersQueue) {
  http_.route("POST", "/api/v1/auth/login", [](const auto&) {
    return Response::json(200, {{"token", "tok"}, {"user", {{"id", "u1"}, {"username", "me"}}}, {"cluster", {{"nodes", json::array()}}}});
  });
  http_.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
  net::SessionManager session;
  session.login({http_.url().toString()}, QStringLiteral("me"), QStringLiteral("pw"));
  ASSERT_TRUE(waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, kWaitMs));
  session_ = &session;
  auto c = ready();
  ASSERT_FALSE(c->queue().isEmpty());
  session.logout();
  EXPECT_TRUE(c->queue().isEmpty());
}

TEST_F(AlarmConsoleTest, HandlerPickRow) {
  auto c = ready();
  claim(c.get(), QStringLiteral("a1"));
  // 담당해도 순서는 그대로(심각도 → 오래된 순): a2 · a1
  EXPECT_EQ(find(c.get(), QStringLiteral("S16-01-row-1"))->property("alarmId").toString(), QStringLiteral("a1"));
  auto* row = find(c.get(), QStringLiteral("S16-01-row-0"));
  ASSERT_EQ(row->property("alarmId").toString(), QStringLiteral("a2"));
  auto* memo = find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"));

  // 1) 오경보 확인 · 인접 카메라를 켠 채로 줄을 누른다
  memo->setPlainText(QStringLiteral("점검"));
  c->askFalseAlarm();
  ASSERT_TRUE(c->falseAsking());
  c->pickNearby(1);
  ASSERT_EQ(c->nearbyIndex(), 1);
  QTest::mouseClick(row, Qt::LeftButton, {}, QPoint(20, 10));
  EXPECT_EQ(c->selected(), QStringLiteral("a2"));
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-01-row-0"))->property("selected").toBool());
  EXPECT_FALSE(c->falseAsking());
  EXPECT_EQ(c->nearbyIndex(), 0);

  // 2) 메모 오류를 켠 채로 줄을 누른다
  c->select(QStringLiteral("a1"));
  memo->clear();
  find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->click();  // 메모 없음 → 오류
  ASSERT_TRUE(c->memoErrorShown());
  QTest::mouseClick(find(c.get(), QStringLiteral("S16-01-row-0")), Qt::LeftButton, {}, QPoint(20, 10));
  EXPECT_EQ(c->selected(), QStringLiteral("a2"));
  EXPECT_FALSE(c->memoErrorShown());
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-memo-error"))->isVisible());
}

// claim → resolve(메모 없으면 memoErr) → close: 대기열에서 빠지고 남은 첫 알람 · 토스트 · 오늘 처리 +1
TEST_F(AlarmConsoleTest, HandlerClaimThenResolveNeedsMemo) {
  auto c = ready();
  c->select(QStringLiteral("a1"));
  find<QPushButton>(c.get(), QStringLiteral("S16-04-ack"))->click();
  ASSERT_TRUE(waitUntil([&] { return posts(QStringLiteral("/api/v1/alarms/a1/claim")).size() == 1; }, kWaitMs));
  ASSERT_TRUE(waitUntil([&] { return saveState(c.get()) == QLatin1String("acked"); }, kWaitMs));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-00-mine"))->text(), QStringLiteral("내 담당 1"));
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-02-mine"))->isVisible());
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-ack"))->isVisible());
  auto* done = find<QPushButton>(c.get(), QStringLiteral("S16-04-done"));
  ASSERT_TRUE(done->isEnabled());
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-lock"))->isVisible());
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-04-body"))->isVisible());
  EXPECT_TRUE(done->toolTip().contains(QStringLiteral("F9")));

  // 메모 없이 닫기 — 막히고 오류(기호 + 글자, 입력 테두리 오류)
  done->click();
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-04-memo-error"))->isVisible());
  EXPECT_EQ(find<SymLabel>(c.get(), QStringLiteral("S16-04-memo-error"))->icon(), QStringLiteral("x-circle-fill"));
  auto* memo = find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"));
  EXPECT_EQ(memo->property("state").toString(), QStringLiteral("error"));
  EXPECT_TRUE(posts(QStringLiteral("/api/v1/alarms/a1/resolve")).isEmpty());
  EXPECT_FALSE(c->closeSelected(AlarmConsole::Close::Done));

  memo->setPlainText(QStringLiteral("순찰조 2 출동, 외부인 귀가 조치"));
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-memo-error"))->isVisible());
  done->click();
  ASSERT_TRUE(waitUntil([&] { return c->queue().size() == 4; }, kWaitMs));
  const auto req = posts(QStringLiteral("/api/v1/alarms/a1/resolve"));
  ASSERT_EQ(req.size(), 1);
  EXPECT_EQ(req[0].json().value("memo", ""), "순찰조 2 출동, 외부인 귀가 조치");
  EXPECT_FALSE(req[0].json().contains("result"));
  ASSERT_TRUE(req[0].json().contains("sop"));  // 대응 절차 체크 내역이 함께 남는다
  EXPECT_EQ(req[0].json()["sop"].size(), 3u);
  EXPECT_TRUE(req[0].json()["sop"][1].value("done", false));
  EXPECT_EQ(saveState(c.get()), QStringLiteral("saved"));
  EXPECT_TRUE(waitUntil([&] { return c->todayCount() == 3; }, kWaitMs));
  EXPECT_EQ(c->selected(), QStringLiteral("a2"));  // 남은 첫 알람
  EXPECT_EQ(c->toastText(), QStringLiteral("a1 조치 완료 · 기록됨"));
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-toast"))->isVisible());
  // closeToast
  find<QToolButton>(c.get(), QStringLiteral("S16-toast-close"))->click();
  EXPECT_TRUE(c->toastText().isEmpty());
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-toast"))->isVisible());
}

// askFalse → cancelFalse / doFalse · escalate(담당 유지 · ⇧ · 토스트)
TEST_F(AlarmConsoleTest, HandlerFalseAlarmConfirmAndEscalateKeepsOwner) {
  auto c = ready();
  claim(c.get(), QStringLiteral("a2"));
  auto* confirm = find(c.get(), QStringLiteral("S16-04-false-confirm"));
  find<QPushButton>(c.get(), QStringLiteral("S16-04-false"))->click();
  EXPECT_FALSE(confirm->isVisible());  // 메모가 없으면 확인을 열지 않는다
  EXPECT_TRUE(c->memoErrorShown());
  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->setPlainText(QStringLiteral("점검 중 끊김"));
  find<QPushButton>(c.get(), QStringLiteral("S16-04-false"))->click();
  ASSERT_TRUE(confirm->isVisible());
  EXPECT_TRUE(c->falseAsking());
  find<QPushButton>(c.get(), QStringLiteral("S16-04-false-no"))->click();
  EXPECT_FALSE(confirm->isVisible());
  EXPECT_FALSE(c->falseAsking());
  EXPECT_TRUE(posts(QStringLiteral("/api/v1/alarms/a2/resolve")).isEmpty());
  find<QPushButton>(c.get(), QStringLiteral("S16-04-false"))->click();
  find<QPushButton>(c.get(), QStringLiteral("S16-04-false-yes"))->click();
  ASSERT_TRUE(waitUntil([&] { return posts(QStringLiteral("/api/v1/alarms/a2/resolve")).size() == 1; }, kWaitMs));
  EXPECT_EQ(posts(QStringLiteral("/api/v1/alarms/a2/resolve"))[0].json().value("result", ""), "false_alarm");
  ASSERT_TRUE(waitUntil([&] { return c->queue().size() == 4; }, kWaitMs));
  EXPECT_EQ(c->toastText(), QStringLiteral("a2 오경보로 닫음 · 기록됨"));

  // 상위 보고 — 메모와 함께 보내고 대기열에 ⇧ 로 남으며 내 담당은 그대로
  claim(c.get(), QStringLiteral("a1"));
  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->setPlainText(QStringLiteral("112 신고 필요 — 상황실 보고"));
  find<QPushButton>(c.get(), QStringLiteral("S16-04-escalate"))->click();
  ASSERT_TRUE(waitUntil([&] { return posts(QStringLiteral("/api/v1/alarms/a1/escalate")).size() == 1; }, kWaitMs));
  ASSERT_TRUE(waitUntil([&] { return saveState(c.get()) == QLatin1String("saved"); }, kWaitMs));
  EXPECT_EQ(posts(QStringLiteral("/api/v1/alarms/a1/escalate"))[0].json().value("memo", ""), "112 신고 필요 — 상황실 보고");
  EXPECT_EQ(c->queue().size(), 4);
  EXPECT_EQ(c->toastText(), QStringLiteral("a1 상위 보고함 · 담당 유지"));
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-02-mine"))->isVisible());
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-01-row-0"))->property("escalated").toBool());  // a1 이 맨 위(심각)
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-00-mine"))->text(), QStringLiteral("내 담당 1"));
}

// sp.pick · qk.pick · nb.pick · next
TEST_F(AlarmConsoleTest, HandlerSopQuickMemoNearbyAndNext) {
  auto c = ready();
  c->select(QStringLiteral("a1"));
  // 인접 카메라 — 알람 카메라가 맨 앞, 누르면 라이브 칸만(이름은 카메라 목록이 온 뒤)
  ASSERT_NE(c->findChild<QPushButton*>(QStringLiteral("S16-02-near-2")), nullptr);
  EXPECT_TRUE(waitUntil([&] { return find<QPushButton>(c.get(), QStringLiteral("S16-02-near-0"))->text() == QStringLiteral("주차 BulletCam7"); }, kWaitMs));
  EXPECT_TRUE(find<QPushButton>(c.get(), QStringLiteral("S16-02-near-0"))->property("on").toBool());
  find<QPushButton>(c.get(), QStringLiteral("S16-02-near-1"))->click();
  EXPECT_EQ(c->nearbyIndex(), 1);
  EXPECT_EQ(c->liveCamera(), QStringLiteral("c3"));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-02-live"))->text(), QStringLiteral("라이브 · 지하 DomeCam8"));
  EXPECT_TRUE(find<QPushButton>(c.get(), QStringLiteral("S16-02-near-1"))->property("on").toBool());
  EXPECT_FALSE(find<QPushButton>(c.get(), QStringLiteral("S16-02-near-0"))->property("on").toBool());
  EXPECT_EQ(c->selected(), QStringLiteral("a1"));  // 고른 알람은 그대로

  // 대응 절차(캔버스 sp.pick) — 서버 done 값으로 시작, 담당 전에도 누르면 체크가 반전된다(role=checkbox)
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-03-count"))->text(), QStringLiteral("1/3"));
  auto* item0 = find<SopRow>(c.get(), QStringLiteral("S16-03-item-0"));
  ASSERT_TRUE(item0->isEnabled());
  EXPECT_TRUE(item0->isCheckable());
  EXPECT_FALSE(item0->isChecked());
  EXPECT_TRUE(find<SopRow>(c.get(), QStringLiteral("S16-03-item-1"))->isChecked());
  EXPECT_EQ(item0->text(), QStringLiteral("영상으로 사람 확인"));
  QTest::mouseClick(item0, Qt::LeftButton);
  EXPECT_TRUE(c->sopChecks().value(0));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-03-count"))->text(), QStringLiteral("2/3"));
  EXPECT_TRUE(find<SopRow>(c.get(), QStringLiteral("S16-03-item-0"))->isChecked());  // 다시 그린 줄도 체크
  claim(c.get(), QStringLiteral("a1"));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-03-count"))->text(), QStringLiteral("2/3"));  // 담당해도 체크는 그대로
  find<SopRow>(c.get(), QStringLiteral("S16-03-item-0"))->click();
  EXPECT_FALSE(c->sopChecks().value(0));
  find<SopRow>(c.get(), QStringLiteral("S16-03-item-1"))->click();
  EXPECT_FALSE(c->sopChecks().value(1));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-03-count"))->text(), QStringLiteral("0/3"));
  find<SopRow>(c.get(), QStringLiteral("S16-03-item-1"))->click();
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-03-count"))->text(), QStringLiteral("1/3"));

  // 빠른 메모 — 비었으면 그대로, 있으면 ", " 로 잇고 메모 오류를 지운다
  find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->click();
  ASSERT_TRUE(c->memoErrorShown());
  auto* q0 = find<QPushButton>(c.get(), QStringLiteral("S16-04-quick-0"));
  EXPECT_EQ(q0->text(), QStringLiteral("+ 현장 확인 · 이상 없음"));
  q0->click();
  EXPECT_FALSE(c->memoErrorShown());
  find<QPushButton>(c.get(), QStringLiteral("S16-04-quick-1"))->click();
  EXPECT_EQ(find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->toPlainText(), QStringLiteral("현장 확인 · 이상 없음, 순찰조 출동"));

  // 쓰다 만 메모와 체크는 알람마다 남는다
  c->select(QStringLiteral("a3"));
  c->select(QStringLiteral("a1"));
  EXPECT_EQ(find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->toPlainText(), QStringLiteral("현장 확인 · 이상 없음, 순찰조 출동"));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-03-count"))->text(), QStringLiteral("1/3"));

  // next — 다음 대기 알람(대기열 a2 · a1 · a4 · a3 · a5), 오경보 확인 · 메모 오류 · 라이브 칸을 되돌린다 · 끝이면 처음으로
  c->askFalseAlarm();  // 메모가 있으니 확인이 열린다
  ASSERT_TRUE(c->falseAsking());
  c->pickNearby(2);
  ASSERT_EQ(c->nearbyIndex(), 2);
  find<QPushButton>(c.get(), QStringLiteral("S16-04-next"))->click();
  EXPECT_EQ(c->selected(), QStringLiteral("a4"));
  EXPECT_FALSE(c->falseAsking());
  EXPECT_EQ(c->nearbyIndex(), 0);
  c->select(QStringLiteral("a1"));
  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->clear();
  find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->click();
  ASSERT_TRUE(c->memoErrorShown());
  c->selectNext();
  EXPECT_EQ(c->selected(), QStringLiteral("a4"));
  EXPECT_FALSE(c->memoErrorShown());
  c->select(QStringLiteral("a5"));
  c->selectNext();
  EXPECT_EQ(c->selected(), QStringLiteral("a2"));
}

// toggleSound · monSet · monNone
TEST_F(AlarmConsoleTest, HandlerSoundAndAlarmMonitor) {
  const QString ini = data_dir_ + QStringLiteral("/client.ini");
  assignAlarmMonitor(ini, "SN3", 2);  // S3-05 에서 셋째 모니터를 알람 모니터로
  screens_ = threeScreens;
  {
    auto c = ready(60000, ini);
    auto* sound = find<QToolButton>(c.get(), QStringLiteral("S16-00-sound"));
    EXPECT_EQ(sound->accessibleName(), QStringLiteral("알람 소리 켜짐"));
    sound->click();
    EXPECT_FALSE(c->soundEnabled());
    EXPECT_EQ(sound->accessibleName(), QStringLiteral("알람 소리 꺼짐"));
    EXPECT_EQ(sound->toolTip(), QStringLiteral("알람 소리 꺼짐"));
    EXPECT_FALSE(c->soundActive());

    sound->click();  // 다시 켬 — 아이콘 · 접근 이름이 돌아온다
    EXPECT_TRUE(c->soundEnabled());
    EXPECT_EQ(sound->accessibleName(), QStringLiteral("알람 소리 켜짐"));
    EXPECT_EQ(sound->property("iconName").toString(), QStringLiteral("soundOn"));
    sound->click();
    EXPECT_EQ(sound->property("iconName").toString(), QStringLiteral("soundOff"));

    auto* mon = find<QPushButton>(c.get(), QStringLiteral("S16-05-mon"));
    auto* none = find<QPushButton>(c.get(), QStringLiteral("S16-05-none"));
    auto* label = find<QLabel>(c.get(), QStringLiteral("S16-05-label"));
    EXPECT_TRUE(mon->isChecked());
    EXPECT_EQ(mon->text(), QStringLiteral("모니터 3"));
    EXPECT_EQ(label->text(), QStringLiteral("모니터 3 · 관제석 2 에 임시 레이어"));
    none->click();
    EXPECT_FALSE(c->alarmMonitorOn());
    EXPECT_TRUE(none->isChecked());
    EXPECT_FALSE(mon->isChecked());
    EXPECT_EQ(label->text(), QStringLiteral("주 창 위 팝업"));
    EXPECT_FALSE(find<MonitorDiagram>(c.get(), QStringLiteral("S16-05-diagram"))->alarmMonitor());
    EXPECT_EQ(c->alarmScreen(), nullptr);
    EXPECT_EQ(c->property("alarmMonitor").toString(), QStringLiteral("none"));
    mon->click();
    EXPECT_TRUE(c->alarmMonitorOn());
    EXPECT_TRUE(mon->isChecked());
    EXPECT_EQ(label->text(), QStringLiteral("모니터 3 · 관제석 2 에 임시 레이어"));
    EXPECT_TRUE(find<MonitorDiagram>(c.get(), QStringLiteral("S16-05-diagram"))->alarmMonitor());
    EXPECT_EQ(c->property("alarmMonitor").toString(), QStringLiteral("mon"));
    none->click();
  }
  // 이 PC 에 남는다
  auto c = ready(60000, ini);
  EXPECT_FALSE(c->soundEnabled());
  EXPECT_FALSE(c->alarmMonitorOn());
}

// 알람 모니터는 S3-05 지정(client.ini monitors/alarm_monitor 의 ScreenRef)을 지금 화면 목록에서 찾는다 — 지정 없음 · 빠짐 · 순서 바뀜
// 알람 화면을 실제로 옮길 화면(alarmScreen)도 같은 판정 — 같은 모델이지만 시리얼이 다르면 옮기지 않는다
TEST_F(AlarmConsoleTest, AlarmScreenRejectsSameModelWithOtherSerial) {
  const QString ini = data_dir_ + QStringLiteral("/client-twin.ini");
  screens_ = [] {
    monitors::ScreenRef r;
    r.serial = "REAL";
    r.name = "TWIN";
    r.index = 0;
    r.geometry = QRect(0, 0, 1920, 1080);
    return std::vector<monitors::ScreenRef>{r};
  };
  const auto assign = [&](const char* serial) {
    QSettings(ini, QSettings::IniFormat)
        .setValue(QStringLiteral("monitors/alarm_monitor"),
                  QStringLiteral(R"({"serial":"%1","name":"TWIN","geometry":[0,0,1920,1080]})").arg(QLatin1StringView(serial)));
  };
  assign("REAL");
  EXPECT_EQ(ready(60000, ini)->alarmScreen(), QGuiApplication::screens().first());
  assign("GONE");
  EXPECT_EQ(ready(60000, ini)->alarmScreen(), nullptr);
}

TEST_F(AlarmConsoleTest, AlarmMonitorFromS3Assignment) {
  const QString ini = data_dir_ + QStringLiteral("/client-mon.ini");
  screens_ = threeScreens;
  {
    auto c = ready(60000, ini);  // 지정 없음
    auto* mon = find<QPushButton>(c.get(), QStringLiteral("S16-05-mon"));
    EXPECT_FALSE(c->alarmMonitorAssigned());
    EXPECT_EQ(c->alarmMonitorNumber(), 0);
    EXPECT_EQ(mon->text(), QStringLiteral("지정 안 됨"));
    EXPECT_FALSE(mon->isEnabled());
    EXPECT_TRUE(mon->toolTip().contains(QStringLiteral("S3-05")));
    EXPECT_TRUE(find<QPushButton>(c.get(), QStringLiteral("S16-05-none"))->isChecked());
    EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-05-label"))->text(), QStringLiteral("알람 모니터 지정 안 됨 · 주 창 위 팝업"));
  }
  {
    assignAlarmMonitor(ini, "SN9", 8);  // 지금은 빠진 모니터
    auto c = ready(60000, ini);
    EXPECT_TRUE(c->alarmMonitorAssigned());
    EXPECT_FALSE(c->alarmMonitorConnected());
    EXPECT_EQ(find<QPushButton>(c.get(), QStringLiteral("S16-05-mon"))->text(), QStringLiteral("모니터 9"));  // 기억한 번호
    EXPECT_EQ(c->alarmScreen(), nullptr);  // 연결 안 됨 → 주 창 위 팝업
    EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-05-label"))->text(), QStringLiteral("알람 모니터 연결 안 됨 · 지금은 주 창 위 팝업"));
  }
  {
    // 같은 모델이지만 시리얼이 다른 모니터 — 연결 안 됨(엉뚱한 화면에 띄우지 않는다)
    QSettings(ini, QSettings::IniFormat)
        .setValue(QStringLiteral("monitors/alarm_monitor"),
                  QStringLiteral(R"({"serial":"GONE","name":"DELL 3","geometry":[3840,0,1920,1080]})"));
    auto c = ready(60000, ini);
    EXPECT_TRUE(c->alarmMonitorAssigned());
    EXPECT_FALSE(c->alarmMonitorConnected());
    EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-05-label"))->text(), QStringLiteral("알람 모니터 연결 안 됨 · 지금은 주 창 위 팝업"));
  }
  // 연결 순서가 바뀌어도 시리얼로 같은 모니터를 찾는다(SN3 이 이제 첫째)
  assignAlarmMonitor(ini, "SN3", 2);
  screens_ = [] {
    auto s = threeScreens();
    std::swap(s[0], s[2]);
    return s;
  };
  auto c = ready(60000, ini);
  EXPECT_TRUE(c->alarmMonitorConnected());
  EXPECT_EQ(c->alarmMonitorNumber(), 1);
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-05-label"))->text(), QStringLiteral("모니터 1 · 관제석 2 에 임시 레이어"));
}

// hoAsk → hoCancel / hoDo(POST /handovers · 조작 잠금 의도 · 토스트) · 실패하면 확인 단계에 남는다
TEST_F(AlarmConsoleTest, HandlerHandover) {
  auto c = ready();
  claim(c.get(), QStringLiteral("a1"));
  QSignalSpy intents(c.get(), &AlarmConsole::intentRequested);
  auto* to = find<QComboBox>(c.get(), QStringLiteral("S16-06-to"));
  ASSERT_TRUE(waitUntil([&] { return to->count() == 2; }, kWaitMs));  // me 는 빠진다
  EXPECT_EQ(to->currentText(), QStringLiteral("박야간 · 관제 2조"));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-06-mine"))->text(), QStringLiteral("내 담당 1"));
  find<QPushButton>(c.get(), QStringLiteral("S16-06-ask"))->click();
  EXPECT_EQ(c->handover(), AlarmConsole::Handover::Confirm);
  EXPECT_EQ(symText(c.get(), QStringLiteral("S16-06-confirm-title")), QStringLiteral("박야간에게 인계할까요?"));
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-06-confirm-text"))->text(),
            QStringLiteral("내 담당 1건이 넘어가고 이 관제석은 조작 잠금됩니다."));
  find<QPushButton>(c.get(), QStringLiteral("S16-06-cancel"))->click();
  EXPECT_EQ(c->handover(), AlarmConsole::Handover::Idle);
  EXPECT_TRUE(posts(QStringLiteral("/api/v1/handovers")).isEmpty());

  // 서버 준비 중 — 확인 단계에 남고 원인을 보인다
  handover_status_ = 404;
  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-06-memo"))->setPlainText(QStringLiteral("후문 끊김 — 06시 점검"));
  c->askHandover();
  find<QPushButton>(c.get(), QStringLiteral("S16-06-do"))->click();
  ASSERT_TRUE(waitUntil([&] { return c->handover() == AlarmConsole::Handover::Confirm && find(c.get(), QStringLiteral("S16-06-error"))->isVisible(); }, kWaitMs));
  EXPECT_TRUE(find<QLabel>(c.get(), QStringLiteral("S16-06-error"))->text().contains(QStringLiteral("서버 준비 중")));

  handover_status_ = 200;
  find<QPushButton>(c.get(), QStringLiteral("S16-06-do"))->click();
  ASSERT_TRUE(waitUntil([&] { return c->handover() == AlarmConsole::Handover::Done; }, kWaitMs));
  const auto req = posts(QStringLiteral("/api/v1/handovers"));
  ASSERT_EQ(req.size(), 2);
  EXPECT_EQ(req.back().json().value("to_user", ""), "park");
  EXPECT_EQ(req.back().json().value("memo", ""), "후문 끊김 — 06시 점검");
  EXPECT_EQ(req.back().json()["alarm_ids"], json::array({"a1"}));
  EXPECT_TRUE(symText(c.get(), QStringLiteral("S16-06-done-text")).endsWith(QStringLiteral("박야간에게 인계됨")));
  EXPECT_EQ(c->toastText(), QStringLiteral("박야간에게 인계함 · 조작 잠금"));
  auto* log = find<QPushButton>(c.get(), QStringLiteral("S16-06-log"));
  EXPECT_FALSE(log->isEnabled());
  EXPECT_TRUE(log->toolTip().contains(QStringLiteral("서버 준비 중")));
  bool locked = false;
  for (const auto& args : intents)
    if (args[0].toString() == QLatin1String("session.controlLock")) locked = args[1].toMap().value(QStringLiteral("on")).toBool();
  EXPECT_TRUE(locked);
}

// 모두 확인 — 정보 수준(● 보통)만(설계 결정 "정보 이벤트만 한 번에 확인"). ◆ 심각 · ▲ 높음은 하나씩 — 소리는 계속 난다
TEST_F(AlarmConsoleTest, AckAllOnlyInfoAlarmsWithImpactAndSecondConfirm) {
  auto c = ready();
  auto* dlg = qobject_cast<ui::kit::DangerConfirm*>(c->askAckAll());
  ASSERT_NE(dlg, nullptr);
  const QString impact = find<QLabel>(dlg, QStringLiteral("dangerImpact"))->text();
  EXPECT_TRUE(impact.contains(QStringLiteral("● 보통(정보) 알람 1건"))) << impact.toStdString();                   // a5
  EXPECT_TRUE(impact.contains(QStringLiteral("◆ 심각 · ▲ 높음 3건은 한 번에 확인하지 않습니다"))) << impact.toStdString();  // a1 a2 a3
  EXPECT_TRUE(impact.contains(QStringLiteral("다른 사람 담당 1건"))) << impact.toStdString();                       // a4(kim)
  EXPECT_FALSE(dlg->executeButton()->isEnabled());
  dlg->reasonEdit()->setText(QStringLiteral("야간 일괄 확인"));
  EXPECT_FALSE(dlg->executeButton()->isEnabled());  // 대상 이름을 넣어야 켜진다
  dlg->nameEdit()->setText(QStringLiteral("모두 확인"));
  ASSERT_TRUE(dlg->executeButton()->isEnabled());
  dlg->executeButton()->click();
  ASSERT_TRUE(waitUntil([&] { return posts(QStringLiteral("/api/v1/alarms/a5/claim")).size() == 1; }, kWaitMs));
  EXPECT_EQ(posts(QStringLiteral("/api/v1/alarms/a5/claim"))[0].json().value("reason", ""), "야간 일괄 확인");
  ASSERT_TRUE(waitUntil([&] { return c->queue().last().acked; }, kWaitMs));
  for (const char* id : {"a1", "a2", "a3", "a4"}) EXPECT_TRUE(posts(QStringLiteral("/api/v1/alarms/%1/claim").arg(QLatin1String(id))).isEmpty()) << id;
  EXPECT_TRUE(c->soundActive());  // 심각 알람은 아직 아무도 담당하지 않았다
  // 더 확인할 보통 알람이 없으면 창 대신 알림
  EXPECT_EQ(c->askAckAll(), nullptr);
  EXPECT_TRUE(c->toastText().contains(QStringLiteral("● 보통 알람만"))) << c->toastText().toStdString();
}

TEST_F(AlarmConsoleTest, TakeOverOthersAlarm) {
  auto c = ready();
  c->select(QStringLiteral("a4"));
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-ack"))->isVisible());
  auto* take = find<QPushButton>(c.get(), QStringLiteral("S16-04-take"));
  ASSERT_TRUE(take->isVisible());
  ASSERT_TRUE(take->isEnabled());
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-02-owner"))->text(), QStringLiteral("kim 처리 중"));
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-04-lock"))->isVisible());
  take->click();
  ASSERT_TRUE(waitUntil([&] { return posts(QStringLiteral("/api/v1/alarms/a4/claim")).size() == 1; }, kWaitMs));
  ASSERT_TRUE(waitUntil([&] { return find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->isEnabled(); }, kWaitMs));
  EXPECT_FALSE(take->isVisible());
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-02-mine"))->isVisible());
}

TEST_F(AlarmConsoleTest, SaveFailureKeepsMemoRetryAndDiscard) {
  auto c = ready();
  claim(c.get(), QStringLiteral("a1"));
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
  claim(c.get(), QStringLiteral("a2"));
  post_status_ = 500;
  memo->setPlainText(QStringLiteral("버릴 메모"));
  ASSERT_TRUE(c->closeSelected(AlarmConsole::Close::Done));
  ASSERT_TRUE(waitUntil([&] { return saveState(c.get()) == QLatin1String("failed"); }, kWaitMs));
  find<QPushButton>(c.get(), QStringLiteral("S16-04-discard"))->click();
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-fail"))->isVisible());
  EXPECT_TRUE(memo->toPlainText().isEmpty());
  EXPECT_EQ(c->queue().size(), 4);
}

// S16 클라이언트 맞춤(서버 6526): 큐는 열린 알람만 받는다(닫힌 이력 전체를 받지 않게)
TEST_F(AlarmConsoleTest, QueueAsksOpenStatesOnly) {
  auto c = ready();
  const auto gets = http_.requests("GET", QStringLiteral("/api/v1/alarms"));
  ASSERT_FALSE(gets.isEmpty());
  EXPECT_EQ(gets.first().query.queryItemValue(QStringLiteral("state")), QStringLiteral("open,claimed,escalated"));
}

// S16 클라이언트 맞춤: 큐를 읽은 뒤의 처리 404(그새 없어짐 · 권한 잃음) · 409(다른 사람 담당 · 닫힘 · 그새 바뀜)는
// 다시 보내도 같다 — 서버 준비 중 · 다시 시도 띠가 아니라 사유를 알리고 큐를 다시 읽는다
TEST_F(AlarmConsoleTest, ActionNotFoundOrConflictReloadsWithoutRetry) {
  auto c = ready();
  auto* memo = find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"));
  auto closeWith = [&](const Response& resp) {
    http_.route("POST", "/api/v1/alarms/a1/resolve", [resp](const auto&) { return resp; });
    claim(c.get(), QStringLiteral("a1"));
    memo->setPlainText(QStringLiteral("현장 확인"));
    const int reads = queueReads();
    c->closeToast();
    EXPECT_TRUE(c->closeSelected(AlarmConsole::Close::Done));
    EXPECT_TRUE(waitUntil([&] { return !c->toastText().isEmpty() && queueReads() > reads; }, kWaitMs));
    EXPECT_EQ(saveState(c.get()), QStringLiteral("failed"));
    EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-fail"))->isVisible());  // 다시 시도 없음
    EXPECT_FALSE(c->toastText().contains(QStringLiteral("서버 준비 중"))) << c->toastText().toStdString();
    EXPECT_EQ(c->mode(), AlarmConsole::Mode::Alarms);
    return c->toastText();
  };
  auto conflict = [](json details) {
    json e = {{"code", "conflict"}, {"message", "충돌"}};
    if (!details.is_null()) e["details"] = details;
    return Response::json(409, {{"error", e}});
  };

  EXPECT_TRUE(closeWith(Response::error(404, QStringLiteral("not_found"), QStringLiteral("알람이 없다")))
                  .startsWith(QStringLiteral("알람이 없거나 볼 권한이 없습니다")));
  EXPECT_TRUE(closeWith(conflict({{"owner", "park"}})).contains(QStringLiteral("park 님이 담당 중")));
  EXPECT_TRUE(closeWith(conflict({{"state", "resolved"}})).contains(QStringLiteral("이미 닫힌 알람")));
  EXPECT_TRUE(closeWith(conflict(nullptr)).contains(QStringLiteral("그새 바뀌었습니다")));
  EXPECT_EQ(posts(QStringLiteral("/api/v1/alarms/a1/resolve")).size(), 4);  // 저절로 다시 보내지 않는다
  // 담당자 이름(서버 값)이 든 알림은 서식 없이
  EXPECT_EQ(find<SymLabel>(c.get(), QStringLiteral("S16-toast-text"))->textLabel()->textFormat(), Qt::PlainText);
}

// S16 클라이언트 맞춤: 메모는 서버 상한(1000자)까지만 · 서버 400 memo_required 는 메모 오류로(다시 시도 띠 아님)
TEST_F(AlarmConsoleTest, MemoCappedAndServerMemoRequiredMarksMemo) {
  auto c = ready();
  claim(c.get(), QStringLiteral("a1"));
  auto* memo = find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"));
  memo->setPlainText(QString(1200, QChar(0xAC00)));
  EXPECT_EQ(memo->toPlainText().size(), 1000);

  http_.route("POST", "/api/v1/alarms/a1/resolve",
              [](const auto&) { return Response::error(400, QStringLiteral("memo_required"), QStringLiteral("조치 메모가 필요하다")); });
  memo->setPlainText(QStringLiteral("메모"));
  ASSERT_TRUE(c->closeSelected(AlarmConsole::Close::Done));
  ASSERT_TRUE(waitUntil([&] { return find(c.get(), QStringLiteral("S16-04-memo-error"))->isVisible(); }, kWaitMs));
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-04-fail"))->isVisible());
  EXPECT_EQ(saveState(c.get()), QStringLiteral("failed"));
  EXPECT_EQ(c->queue().size(), 5);
}

TEST_F(AlarmConsoleTest, SwitchingHoldsSendsUntilRestored) {
  auto c = ready();
  c->setSwitching(true);
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-00-switching"))->isVisible());
  EXPECT_TRUE(symText(c.get(), QStringLiteral("S16-00-live")).startsWith(QStringLiteral("수신 중단")));
  EXPECT_EQ(find<SymLabel>(c.get(), QStringLiteral("S16-00-live"))->icon(), QStringLiteral("circle"));
  EXPECT_FALSE(find<QPushButton>(c.get(), QStringLiteral("S16-06-ask"))->isEnabled());  // 인계도 전환 뒤
  c->select(QStringLiteral("a1"));
  c->acknowledge();
  EXPECT_EQ(c->pendingSends(), 1);
  EXPECT_EQ(saveState(c.get()), QStringLiteral("pending"));
  // 담당은 화면에 먼저 반영 — 메모를 적어 처리도 모아 둔다
  ASSERT_TRUE(find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->isEnabled());
  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->setPlainText(QStringLiteral("전환 중 메모"));
  ASSERT_TRUE(c->closeSelected(AlarmConsole::Close::Done));
  EXPECT_EQ(c->pendingSends(), 2);
  EXPECT_FALSE(find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->isEnabled());  // 이미 보낼 처리가 있다
  EXPECT_TRUE(find<QLabel>(c.get(), QStringLiteral("S16-04-lock"))->text().contains(QStringLiteral("서버 전환")));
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

// 오류 — 받아 둔 대기열이 있으면 직전 값을 흐리게(비활성) 남기고 띠로 알린다. 다시 받으면 되살아난다.
TEST_F(AlarmConsoleTest, ErrorAfterLoadKeepsPreviousQueueDimmed) {
  auto c = ready();
  auto* frame = find<ui::kit::ScreenState>(c.get(), QStringLiteral("S16-state"));
  alarms_status_ = 500;
  c->reload();
  ASSERT_TRUE(waitUntil([&] { return frame->state() == SState::Error; }, kWaitMs));
  EXPECT_TRUE(frame->content()->isVisible());
  EXPECT_FALSE(frame->content()->isEnabled());
  EXPECT_EQ(c->queue().size(), 5);
  EXPECT_EQ(find(c.get(), QStringLiteral("S16-01-row-0"))->property("alarmId").toString(), QStringLiteral("a2"));
  EXPECT_TRUE(c->receiving());  // 서버가 답했다(500) — 수신 끊김은 아니다
  alarms_status_ = 200;
  c->reload();
  ASSERT_TRUE(waitUntil([&] { return frame->state() == SState::Ready; }, kWaitMs));
  EXPECT_TRUE(frame->content()->isEnabled());
}

// 수신 중단 — 세션 전환이 아니어도 대기열을 받지 못하면(연결 실패) "○ 수신 중단 n초" 가 올라가고 대기열은 마지막 값으로 멈춘다
TEST_F(AlarmConsoleTest, ReceivingStopsAndCountsWhenQueueUnreachable) {
  auto c = ready();
  ASSERT_TRUE(c->receiving());
  http_.close();
  c->reload();
  ASSERT_TRUE(waitUntil([&] { return !c->receiving(); }, kWaitMs));
  EXPECT_FALSE(c->switching());
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-00-switching"))->isVisible());
  EXPECT_EQ(symText(c.get(), QStringLiteral("S16-00-live")), QStringLiteral("수신 중단 0초"));
  EXPECT_EQ(find<SymLabel>(c.get(), QStringLiteral("S16-00-live"))->icon(), QStringLiteral("circle"));
  now_ += 7 * kSec;  // 1초 시계가 다시 그린다
  ASSERT_TRUE(waitUntil([&] { return symText(c.get(), QStringLiteral("S16-00-live")) == QStringLiteral("수신 중단 7초"); }, kWaitMs));
  // 대기열은 마지막 값 그대로(흐리게)
  EXPECT_EQ(c->queue().size(), 5);
  EXPECT_FALSE(find<ui::kit::ScreenState>(c.get(), QStringLiteral("S16-state"))->content()->isEnabled());
  // 다시 닿으면 실시간 수신
  ASSERT_TRUE(http_.restart());
  rest_.setBaseUrl(http_.url());
  c->reload();
  ASSERT_TRUE(waitUntil([&] { return c->receiving(); }, kWaitMs));
  EXPECT_EQ(symText(c.get(), QStringLiteral("S16-00-live")), QStringLiteral("실시간 수신"));
}

TEST_F(AlarmConsoleTest, LoadingNoPermissionErrorAndRetry) {
  alarms_status_ = 403;
  auto c = console();
  EXPECT_EQ(state(c.get(), QStringLiteral("S16-state")), SState::Loading);  // 처음은 불러오는 중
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

TEST_F(AlarmConsoleTest, EventFallbackGroupsAcksWithMemoAndEmptyState) {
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
  EXPECT_TRUE(find<QLabel>(c.get(), QStringLiteral("S16-00-mode"))->toolTip().contains(QStringLiteral("서버 준비 중")));
  EXPECT_TRUE(waitUntil([&] { return c->todayCount() == 1; }, kWaitMs));
  // 규칙이 없어 대응 절차가 없다
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-03-none"))->isVisible());

  c->acknowledge();  // 이 관제석에서만
  ASSERT_TRUE(find<QPushButton>(c.get(), QStringLiteral("S16-04-done"))->isEnabled());
  // 상위 보고는 서버 준비 중 — 숨기지 않고 비활성 + 툴팁
  auto* esc = find<QPushButton>(c.get(), QStringLiteral("S16-04-escalate"));
  EXPECT_TRUE(esc->isVisible());
  EXPECT_FALSE(esc->isEnabled());
  EXPECT_TRUE(esc->toolTip().contains(QStringLiteral("서버 준비 중")));
  EXPECT_TRUE(posts(QStringLiteral("/api/v1/alarms/e1/claim")).isEmpty());
  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->setPlainText(QStringLiteral("시설팀 점검 요청"));
  ASSERT_TRUE(c->closeSelected(AlarmConsole::Close::Done));
  ASSERT_TRUE(waitUntil([&] { return c->queue().size() == 1; }, kWaitMs));
  ASSERT_EQ(posts(QStringLiteral("/api/v1/events/e1/ack")).size(), 1);
  ASSERT_EQ(posts(QStringLiteral("/api/v1/events/e2/ack")).size(), 1);  // 묶음의 이벤트 모두
  EXPECT_EQ(posts(QStringLiteral("/api/v1/events/e2/ack"))[0].json().value("memo", ""), "시설팀 점검 요청");

  // 다시 받아도 담당 표시를 잃지 않고 · 오경보는 메모 앞에 표시
  c->acknowledge();
  c->reload();
  ASSERT_TRUE(waitUntil([&] { return http_.requests("GET", QStringLiteral("/api/v1/events")).size() >= 4; }, kWaitMs));
  ASSERT_TRUE(waitUntil([&] { return !c->queue().isEmpty() && c->queue()[0].acked; }, kWaitMs));
  find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"))->setPlainText(QStringLiteral("정상 재연결"));
  c->askFalseAlarm();
  find<QPushButton>(c.get(), QStringLiteral("S16-04-false-yes"))->click();
  ASSERT_TRUE(waitUntil([&] { return c->queue().isEmpty(); }, kWaitMs));
  EXPECT_EQ(posts(QStringLiteral("/api/v1/events/e3/ack"))[0].json().value("memo", ""), "[오경보] 정상 재연결");
  // 빈 상태 — 왼쪽 "처리 대기 알람 없음 · 오늘 처리 n", 가운데 "모든 알람을 처리했습니다" + [라이브로] [처리 내역 검색]
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-01-empty"))->isVisible());
  EXPECT_TRUE(find<QLabel>(c.get(), QStringLiteral("S16-01-empty-today"))->text().startsWith(QStringLiteral("오늘 처리 ")));
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-02-empty"))->isVisible());
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-00-rotation"))->isVisible());
  QSignalSpy intents(c.get(), &AlarmConsole::intentRequested);
  find<QPushButton>(c.get(), QStringLiteral("S16-02-empty-search"))->click();
  ASSERT_EQ(intents.count(), 1);
  EXPECT_EQ(intents[0][0].toString(), QStringLiteral("events.search"));
  EXPECT_TRUE(intents[0][1].toMap().contains(QStringLiteral("from_us")));
  find<QPushButton>(c.get(), QStringLiteral("S16-02-empty-live"))->click();
  EXPECT_EQ(intents[1][0].toString(), QStringLiteral("live.focusCamera"));
}

TEST_F(AlarmConsoleTest, SoundRepeatsAndBlinkStopsWhenClaimed) {
  auto c = ready(20);
  EXPECT_TRUE(c->soundEnabled());
  EXPECT_TRUE(c->soundActive());  // 확인 안 한 ◆ 심각
  ASSERT_TRUE(waitUntil([&] { return c->soundCount() >= 2; }, kWaitMs));  // 반복
  EXPECT_TRUE(c->blinking());
  ASSERT_TRUE(waitUntil([&] { return find(c.get(), QStringLiteral("S16-01-row-0"))->property("flash").toBool(); }, kWaitMs));
  c->setBlinkEnabled(false);
  EXPECT_FALSE(c->blinking());
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-01-row-0"))->property("flash").toBool());
  // 심각 두 건을 담당하면 소리가 멎는다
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

// spare 27(U-029 결정 가): 열린 알람 · 담당 · 메모는 이중화 전환을 넘지 않는다 — 전환 뒤 안내(닫기 가능).
// SSE cluster 의 failover · switchover · fenced 와, SSE 없이 서버만 바뀐 것(죽은 Active 장애 조치는 새 노드가 failover 를
// 다시 보내지 않는다 — SessionManager::failedOver)에서 띄운다. syncing 같은 다른 cluster 이벤트에는 띄우지 않는다.
TEST_F(AlarmConsoleTest, FailoverNoticeOnClusterEventOrServerChange) {
  const QString note = QStringLiteral("서버가 전환되어 처리 중이던 알람은 다시 확인하세요");
  auto c = ready();
  net::SseEvent ev;
  ev.event = QStringLiteral("cluster");
  ev.data = {{"event", "syncing"}, {"state", "syncing"}};
  c->handleSse(ev);
  EXPECT_FALSE(c->toastText().contains(note));
  for (const char* kind : {"failover", "switchover", "fenced"}) {
    now_ += 60 * kSec;  // 전환마다 따로(한 전환 안의 겹친 신호는 아래)
    ev.data = {{"event", kind}, {"active_node", "B"}};
    c->handleSse(ev);
    EXPECT_TRUE(c->toastText().contains(note)) << kind;
    EXPECT_TRUE(find(c.get(), QStringLiteral("S16-toast"))->isVisible()) << kind;
    find<QToolButton>(c.get(), QStringLiteral("S16-toast-close"))->click();  // 닫을 수 있다
    EXPECT_FALSE(find(c.get(), QStringLiteral("S16-toast"))->isVisible()) << kind;
  }
  // SSE 없이 서버만 바뀜 — 클라이언트가 다른 노드로 옮겨 붙었다
  net::SessionManager session;
  AlarmConsole::Deps d;
  d.rest = &rest_;
  d.user = QStringLiteral("me");
  d.now = [this] { return now_; };
  d.reload_ms = 600000;
  d.session = &session;
  AlarmConsole moved(std::move(d));
  EXPECT_FALSE(moved.toastText().contains(note));
  emit session.failedOver(QStringLiteral("B"), QUrl(QStringLiteral("https://127.0.0.1:1")), QStringLiteral("노드 B 로 전환됨"));
  EXPECT_TRUE(moved.toastText().contains(note)) << moved.toastText().toStdString();
  // 같은 전환에 SSE failover 도 겹쳐 온다(H2-B1 재리뷰 MINOR) — 닫은 안내를 다시 띄우지 않는다
  moved.closeToast();
  ev.data = {{"event", "failover"}, {"active_node", "B"}};
  moved.handleSse(ev);
  EXPECT_FALSE(moved.toastText().contains(note)) << moved.toastText().toStdString();
  now_ += 60 * kSec;  // 다음 전환
  moved.handleSse(ev);
  EXPECT_TRUE(moved.toastText().contains(note));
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

TEST_F(AlarmConsoleTest, ReplayPaneOpensPlayback) {
  auto c = ready();
  QSignalSpy intents(c.get(), &AlarmConsole::intentRequested);
  find<QPushButton>(c.get(), QStringLiteral("S16-02-replay"))->click();
  ASSERT_EQ(intents.count(), 1);
  EXPECT_EQ(intents[0][0].toString(), QStringLiteral("playback.open"));
  const QVariantMap args = intents[0][1].toMap();
  EXPECT_EQ(args.value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("c2")});
  EXPECT_EQ(args.value(QStringLiteral("at_us")).toLongLong(), kNow - 95 * kSec - 5 * kSec);
  EXPECT_EQ(args.value(QStringLiteral("from_us")).toLongLong(), kNow - 100 * kSec);
  EXPECT_EQ(args.value(QStringLiteral("to_us")).toLongLong(), kNow - 95 * kSec + 30 * kSec);
  EXPECT_EQ(args.value(QStringLiteral("alarm_id")).toString(), QStringLiteral("a2"));
  EXPECT_EQ(args.value(QStringLiteral("event_id")).toString(), QStringLiteral("e2"));
  EXPECT_FALSE(args.contains(QStringLiteral("limit")));  // PLAYBACK 있음(세션 없음 = 모두 있음) — 구간 제한 없음
  find<QPushButton>(c.get(), QStringLiteral("S16-05-arrange"))->click();
  EXPECT_EQ(intents[1][0].toString(), QStringLiteral("monitors.arrange"));
}

// PLAYBACK 없는 EVENT 사용자 — 재생 화면은 그 알람 구간만(limit=alarm · 24시간 안 · 최대 60초)
TEST_F(AlarmConsoleTest, ReplayPaneLimitsEventOnlyUserToAlarmWindow) {
  QStringList asked;
  permission_ = [&asked](const QString& p) {
    asked << p;
    return p != QLatin1String("PLAYBACK");
  };
  auto c = ready();
  QSignalSpy intents(c.get(), &AlarmConsole::intentRequested);
  find<QPushButton>(c.get(), QStringLiteral("S16-02-replay"))->click();
  ASSERT_EQ(intents.count(), 1);
  EXPECT_TRUE(asked.contains(QStringLiteral("PLAYBACK")));
  const QVariantMap args = intents[0][1].toMap();
  EXPECT_EQ(args.value(QStringLiteral("limit")).toString(), QStringLiteral("alarm"));
  EXPECT_EQ(args.value(QStringLiteral("within_hours")).toInt(), 24);
  const qint64 from = args.value(QStringLiteral("from_us")).toLongLong();
  const qint64 to = args.value(QStringLiteral("to_us")).toLongLong();
  EXPECT_EQ(from, kNow - 100 * kSec);
  EXPECT_LE(to - from, 60 * kSec);
  EXPECT_EQ(args.value(QStringLiteral("alarm_id")).toString(), QStringLiteral("a2"));
}

// 이벤트 재생 칸(−5초 반복) — 칸을 띄우면 그 알람 구간으로 엔드포인트를 묻고, 서버 상태를 칸 가운데 글로 보인다
TEST_F(AlarmConsoleTest, ReplayPaneAsksWindowAndShowsState) {
  struct Ask {
    QString camera, event;
    qint64 from, to;
  };
  std::vector<Ask> asked;
  int status = 404;
  AlarmConsole::Deps d;
  d.rest = &rest_;
  d.user = QStringLiteral("me");
  d.now = [] { return kNow; };
  d.reload_ms = 600000;
  d.sound_ms = 60000;
  d.replay_endpoint = [&](const QString& camera, const QString& event, qint64 from, qint64 to,
                          std::function<void(std::optional<net::MediaEndpoint>, net::ApiError)> done) {
    asked.push_back({camera, event, from, to});
    done(std::nullopt, net::ApiError{status, QStringLiteral("x"), QStringLiteral("재생 거절")});
  };
  auto c = std::make_unique<AlarmConsole>(std::move(d));
  c->resize(1440, 900);
  c->show();
  ASSERT_TRUE(waitUntil([&] { return !c->queue().isEmpty() && !asked.empty(); }, kWaitMs));
  EXPECT_EQ(asked.back().camera, QStringLiteral("c2"));
  EXPECT_EQ(asked.back().event, QStringLiteral("e2"));
  EXPECT_EQ(asked.back().from, kNow - 100 * kSec);
  EXPECT_EQ(asked.back().to, kNow - 65 * kSec);
  auto* note = find<QLabel>(c.get(), QStringLiteral("S16-02-replay-note"));
  EXPECT_TRUE(note->isVisible());
  EXPECT_TRUE(note->text().startsWith(QStringLiteral("서버 준비 중")));
  EXPECT_FALSE(find(c.get(), QStringLiteral("S16-02-replay-video"))->isVisible());
  EXPECT_EQ(c->replay()->state(), AlarmReplay::State::ServerPending);
  // 다른 알람을 고르면 그 알람으로 다시 묻는다 · 403 = 권한 없음
  status = 403;
  c->select(QStringLiteral("a1"));
  ASSERT_TRUE(waitUntil([&] { return asked.back().event == QLatin1String("e1"); }, kWaitMs));
  EXPECT_EQ(c->replay()->state(), AlarmReplay::State::NoPermission);
  EXPECT_TRUE(note->text().startsWith(QStringLiteral("권한 없음")));
}

// ● REC — 라이브 칸 카메라가 녹화 중일 때만(PRD GET /cameras 의 recording_state · SSE recording_state {camera, state})
TEST_F(AlarmConsoleTest, RecBadgeFollowsRecordingState) {
  http_.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::json(200, json::array({{{"id", "c1"}, {"name", "주차 BulletCam7"}, {"recording_state", "not_recording"}},
                                            {{"id", "c2"}, {"name", "후문 BulletCam9"}, {"recording_state", "recording"}},
                                            {{"id", "c3"}, {"name", "지하 DomeCam8"}, {"recording_state", "gap"}}}));
  });
  auto c = ready();
  ASSERT_EQ(c->selected(), QStringLiteral("a2"));  // c2
  auto* rec = find<SymLabel>(c.get(), QStringLiteral("S16-02-rec"));
  ASSERT_TRUE(waitUntil([&] { return rec->isVisible(); }, kWaitMs));
  EXPECT_EQ(rec->text(), QStringLiteral("REC"));
  EXPECT_EQ(rec->icon(), QStringLiteral("dot"));
  EXPECT_TRUE(c->liveRecording());
  // 녹화가 멈췄다(SSE)
  net::SseEvent ev;
  ev.event = QStringLiteral("recording_state");
  ev.data = {{"camera", "c2"}, {"state", "not_recording"}, {"reason", "disk"}};
  c->handleSse(ev);
  EXPECT_FALSE(rec->isVisible());
  ev.data = {{"camera", "c2"}, {"state", "recording"}, {"since_us", kNow}};
  c->handleSse(ev);
  EXPECT_TRUE(rec->isVisible());
  // 계약 밖 모양(camera_id)은 읽지 않는다
  ev.data = {{"camera_id", "c2"}, {"state", "gap"}};
  c->handleSse(ev);
  EXPECT_TRUE(rec->isVisible());
  // 녹화 안 하는 카메라(c1 not_recording) 알람으로 바꾸면 없음 · 공백(gap)도 녹화 중이 아니다
  c->select(QStringLiteral("a1"));
  EXPECT_FALSE(rec->isVisible());
  c->pickNearby(1);  // c3 gap
  EXPECT_EQ(c->liveCamera(), QStringLiteral("c3"));
  EXPECT_FALSE(c->liveRecording());
}

// escalate — PRD R15 "처리(해결 · 오경보 · 상향)는 메모 필수": 메모가 없으면 보내지 않고 메모 오류, 있으면 메모와 함께 · 담당 유지
TEST_F(AlarmConsoleTest, HandlerEscalateNeedsMemo) {
  auto c = ready();
  claim(c.get(), QStringLiteral("a1"));
  auto* memo = find<QPlainTextEdit>(c.get(), QStringLiteral("S16-04-memo"));
  ASSERT_TRUE(memo->toPlainText().isEmpty());
  auto* esc = find<QPushButton>(c.get(), QStringLiteral("S16-04-escalate"));
  EXPECT_TRUE(esc->toolTip().contains(QStringLiteral("메모 필수")));
  esc->click();
  EXPECT_TRUE(c->memoErrorShown());
  EXPECT_FALSE(c->closeSelected(AlarmConsole::Close::Escalate));
  memo->setPlainText(QStringLiteral("   "));  // 공백만은 메모가 아니다
  esc->click();
  EXPECT_TRUE(c->memoErrorShown());
  QTest::qWait(0);
  EXPECT_TRUE(posts(QStringLiteral("/api/v1/alarms/a1/escalate")).isEmpty());
  memo->setPlainText(QStringLiteral("상황실 판단 필요"));
  EXPECT_FALSE(c->memoErrorShown());
  esc->click();
  ASSERT_TRUE(waitUntil([&] { return posts(QStringLiteral("/api/v1/alarms/a1/escalate")).size() == 1; }, kWaitMs));
  EXPECT_EQ(posts(QStringLiteral("/api/v1/alarms/a1/escalate"))[0].json().value("memo", ""), "상황실 판단 필요");
  ASSERT_TRUE(waitUntil([&] { return saveState(c.get()) == QLatin1String("saved"); }, kWaitMs)) << saveState(c.get()).toStdString();
  EXPECT_EQ(c->toastText(), QStringLiteral("a1 상위 보고함 · 담당 유지"));
  EXPECT_EQ(c->queue().size(), 5);
}

// 순환 칩(S2-06) — 꺼짐 · 미처리 심각이면 멈춤 · 심각이 모두 닫히면 30초 동안 입력이 없어야 재개(입력하면 다시 30초) · 순환 중
TEST_F(AlarmConsoleTest, RotationChipFollowsLayoutModel) {
  layout::LayoutModel model;
  model.setRotation(false, true);
  AlarmConsole::Deps d;
  d.rest = &rest_;
  d.user = QStringLiteral("me");
  d.now = [this] { return now_; };
  d.reload_ms = 600000;
  d.model = &model;
  auto c = std::make_unique<AlarmConsole>(std::move(d));
  c->resize(1440, 900);
  c->show();
  ASSERT_TRUE(waitUntil([&] { return !c->queue().isEmpty(); }, kWaitMs));
  auto* chip = find<QLabel>(c.get(), QStringLiteral("S16-00-rotation"));
  EXPECT_EQ(chip->text(), QStringLiteral("순환 꺼짐"));
  EXPECT_EQ(c->property("rotation").toString(), QStringLiteral("off"));
  model.setRotation(true, true);  // 미처리 심각 알람(a1 · a2) — 멈춤
  EXPECT_EQ(chip->text(), QStringLiteral("순환 멈춤"));
  EXPECT_EQ(c->property("rotation").toString(), QStringLiteral("held"));

  // 다른 관제석이 심각 둘을 닫았다 — 바로 돌지 않고 30초 재개 대기
  net::SseEvent ev;
  ev.event = QStringLiteral("alarm");
  for (const char* id : {"a1", "a2"}) {
    ev.data = {{"id", id}, {"camera_id", "c1"}, {"severity", 3}, {"state", "resolved"}, {"closed_us", now_}};
    c->handleSse(ev);
  }
  EXPECT_EQ(chip->text(), QStringLiteral("순환 재개 30초"));
  EXPECT_EQ(c->property("rotation").toString(), QStringLiteral("resuming"));
  now_ += 10 * kSec;
  ASSERT_TRUE(waitUntil([&] { return chip->text() == QStringLiteral("순환 재개 20초"); }, kWaitMs)) << chip->text().toStdString();
  // 입력이 있으면 다시 30초부터
  QTest::keyClick(c.get(), Qt::Key_Shift);
  ASSERT_TRUE(waitUntil([&] { return chip->text() == QStringLiteral("순환 재개 30초"); }, kWaitMs)) << chip->text().toStdString();
  now_ += 30 * kSec;
  ASSERT_TRUE(waitUntil([&] { return chip->text() == QStringLiteral("순환 중"); }, kWaitMs)) << chip->text().toStdString();
  EXPECT_EQ(c->property("rotation").toString(), QStringLiteral("running"));
  EXPECT_TRUE(chip->isVisible());
  model.setRotation(false, true);
  EXPECT_EQ(chip->text(), QStringLiteral("순환 꺼짐"));
}

// 알람 모니터가 연결되어 있으면 "모니터 n · 관제석 에 임시 레이어"(캔버스 S16-05)
TEST_F(AlarmConsoleTest, AlarmMonitorConnectedShowsStation) {
  const QString ini = data_dir_ + QStringLiteral("/client-mon3.ini");
  assignAlarmMonitor(ini, "SN3", 2);
  AlarmConsole::Deps d;
  d.rest = &rest_;
  d.user = QStringLiteral("me");
  d.now = [] { return kNow; };
  d.reload_ms = 600000;
  d.settings_path = ini;
  d.station = QStringLiteral("관제석 2");
  d.screens = threeScreens;
  auto c = std::make_unique<AlarmConsole>(std::move(d));
  c->resize(1440, 900);
  c->show();
  ASSERT_TRUE(waitUntil([&] { return !c->queue().isEmpty(); }, kWaitMs));
  EXPECT_TRUE(c->alarmMonitorConnected());
  EXPECT_EQ(find<QLabel>(c.get(), QStringLiteral("S16-05-label"))->text(), QStringLiteral("모니터 3 · 관제석 2 에 임시 레이어"));
  EXPECT_TRUE(find<MonitorDiagram>(c.get(), QStringLiteral("S16-05-diagram"))->alarmMonitor());
  EXPECT_EQ(c->stationName(), QStringLiteral("관제석 2"));
}

// 담당이 남은 채 로그아웃 — 인계 칸에 "인계한 뒤 로그아웃" · 취소 · 인계 끝나면 logoutApproved
TEST_F(AlarmConsoleTest, LogoutWaitsForHandover) {
  auto c = ready();
  QSignalSpy approved(c.get(), &AlarmConsole::logoutApproved);
  // 담당이 없으면 바로
  c->requestLogout();
  EXPECT_EQ(approved.count(), 1);
  EXPECT_FALSE(c->logoutPending());

  claim(c.get(), QStringLiteral("a1"));
  c->requestLogout();
  EXPECT_EQ(approved.count(), 1);
  EXPECT_TRUE(c->logoutPending());
  auto* band = find(c.get(), QStringLiteral("S16-06-logout"));
  EXPECT_TRUE(band->isVisible());
  EXPECT_EQ(symText(c.get(), QStringLiteral("S16-06-logout-text")), QStringLiteral("담당 알람 1건이 남아 있습니다 — 인계한 뒤 로그아웃합니다"));
  find<QPushButton>(c.get(), QStringLiteral("S16-06-logout-cancel"))->click();
  EXPECT_FALSE(c->logoutPending());
  EXPECT_FALSE(band->isVisible());

  c->requestLogout();
  ASSERT_TRUE(waitUntil([&] { return find<QComboBox>(c.get(), QStringLiteral("S16-06-to"))->count() == 2; }, kWaitMs));
  c->askHandover();
  find<QPushButton>(c.get(), QStringLiteral("S16-06-do"))->click();
  ASSERT_TRUE(waitUntil([&] { return approved.count() == 2; }, kWaitMs));
  EXPECT_EQ(c->handover(), AlarmConsole::Handover::Done);
  EXPECT_FALSE(c->logoutPending());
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
  EXPECT_TRUE(host.hasIntent(QStringLiteral("alarm.handover")));
  EXPECT_TRUE(host.hasIntent(QStringLiteral("alarm.logout")));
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
  EXPECT_EQ(c->selected(), QStringLiteral("a3"));  // 심각도 → 오래된 순: a2 · a1 · a4 · a3 · a5
  window.activateWindow();
  ASSERT_TRUE(waitUntil([&] { return !registry.activeScopes().contains(actions::Scope::Alarm); }, kWaitMs));
  EXPECT_FALSE(registry.action(QStringLiteral("alarm.ack"))->isEnabled());

  // 맨 위 AppBar(캔버스) — 주 창 메뉴 항목을 함께 쓰고, 작업 공간을 누르면 주 창이 그 작업 공간으로
  ui::AppBar* bar = c->appBar();
  ASSERT_NE(bar, nullptr);
  EXPECT_EQ(bar->mainMenu()->actions(), window.appBar()->mainMenu()->actions());
  window.setWorkspace(Workspace::Events);
  auto* events_ws = bar->findChild<QAbstractButton*>(QStringLiteral("ws_events"));
  auto* live_ws = bar->findChild<QAbstractButton*>(QStringLiteral("ws_live"));
  ASSERT_NE(events_ws, nullptr);
  ASSERT_NE(live_ws, nullptr);
  EXPECT_TRUE(events_ws->isChecked());  // 주 창 작업 공간을 따라간다
  live_ws->click();
  EXPECT_EQ(window.workspace(), Workspace::Live);
  // 교대 인계 · 로그아웃은 전역 동작으로도(명령 팔레트)
  ASSERT_NE(registry.action(QStringLiteral("alarm.handover")), nullptr);
  ASSERT_NE(registry.action(QStringLiteral("alarm.logout")), nullptr);
  EXPECT_TRUE(registry.conflicts().isEmpty());
  tool->hide();
  registry.action(QStringLiteral("alarm.handover"))->trigger();
  EXPECT_TRUE(tool->isVisible());  // 콘솔을 다시 연다
  QSignalSpy approved(c, &AlarmConsole::logoutApproved);
  registry.action(QStringLiteral("alarm.logout"))->trigger();
  EXPECT_EQ(approved.count(), 1);  // 내 담당이 없으니 바로 통과
  tool->hide();
}

// setTheme — 알람 창의 AppBar 테마(다크 | 라이트)로 바꾸면 콘솔이 다시 칠한다
TEST_F(AlarmConsoleTest, HandlerSetThemeFromAppBar) {
  auto c = ready();
  ASSERT_NE(c->appBar(), nullptr);
  EXPECT_EQ(c->appBar()->objectName(), QStringLiteral("S16-appbar"));
  EXPECT_EQ(c->property("theme").toString(), QStringLiteral("dark"));
  auto* light = c->appBar()->findChild<QToolButton*>(QStringLiteral("themeLight"));
  auto* dark = c->appBar()->findChild<QToolButton*>(QStringLiteral("themeDark"));
  ASSERT_NE(light, nullptr);
  ASSERT_NE(dark, nullptr);
  const QString dark_bg = ui::ThemeManager::instance().color(u"bg").name();
  EXPECT_TRUE(c->styleSheet().contains(QStringLiteral("#S16 { background: %1").arg(dark_bg), Qt::CaseInsensitive));
  light->click();
  EXPECT_EQ(ui::ThemeManager::instance().theme(), ui::Theme::Light);
  EXPECT_EQ(c->property("theme").toString(), QStringLiteral("light"));
  EXPECT_TRUE(light->isChecked());
  // 콘솔 바탕(bg)이 라이트 값으로 다시 칠해진다
  const QString light_bg = ui::ThemeManager::instance().color(u"bg").name();
  ASSERT_NE(light_bg, dark_bg);
  EXPECT_TRUE(c->styleSheet().contains(QStringLiteral("#S16 { background: %1").arg(light_bg), Qt::CaseInsensitive))
      << c->styleSheet().left(80).toStdString();
  dark->click();
  EXPECT_EQ(ui::ThemeManager::instance().theme(), ui::Theme::Dark);
  EXPECT_EQ(c->property("theme").toString(), QStringLiteral("dark"));
}

// 사용자 메뉴(알람 창 AppBar) — 로그아웃은 담당이 남았으면 인계 먼저, 교대 인계는 인계 칸으로
TEST_F(AlarmConsoleTest, UserMenuLogoutWaitsForHandover) {
  auto c = ready();
  ASSERT_NE(c->appBar(), nullptr);
  QMenu* menu = c->appBar()->userMenu();
  QAction* logout = menu->findChild<QAction*>(QStringLiteral("S16-user-logout"));
  QAction* handover = menu->findChild<QAction*>(QStringLiteral("S16-user-handover"));
  ASSERT_NE(logout, nullptr);
  ASSERT_NE(handover, nullptr);
  EXPECT_TRUE(menu->actions().contains(logout));
  auto* user = c->appBar()->findChild<QToolButton*>(QStringLiteral("userMenuButton"));
  ASSERT_NE(user, nullptr);
  EXPECT_EQ(user->text(), QStringLiteral("me"));
  QSignalSpy approved(c.get(), &AlarmConsole::logoutApproved);
  claim(c.get(), QStringLiteral("a1"));
  logout->trigger();
  EXPECT_EQ(approved.count(), 0);
  EXPECT_TRUE(c->logoutPending());
  EXPECT_TRUE(find(c.get(), QStringLiteral("S16-06-logout"))->isVisible());
  handover->trigger();  // 인계 칸(대기 단계)
  EXPECT_EQ(c->handover(), AlarmConsole::Handover::Idle);
  ASSERT_TRUE(waitUntil([&] { return find<QComboBox>(c.get(), QStringLiteral("S16-06-to"))->count() == 2; }, kWaitMs));
  find<QPushButton>(c.get(), QStringLiteral("S16-06-ask"))->click();
  find<QPushButton>(c.get(), QStringLiteral("S16-06-do"))->click();
  ASSERT_TRUE(waitUntil([&] { return approved.count() == 1; }, kWaitMs));
}
