// 이벤트 검색(S6) · 북마크 · 증거 보존(S21) 화면 시험 — 가짜 REST 로 요소 ID · 검색 요청 · 이어 받기 · 빈/오류/서버 준비 중 ·
// 확인(정보 이벤트 · 알람 연결 이벤트의 조치 메모) · 다중 선택 의도 · 재생 의도 · events.search · 북마크 목록 · 잠금 해제 확인 창 ·
// 설치(의도 · 작업 공간)를 본다.
#include <QAbstractButton>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/event_search/events_workspace.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/data_table.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::event_search;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));
const QDate kToday(2026, 10, 23);

qint64 at(QDate d, int h, int m, int s = 0) { return QDateTime(d, QTime(h, m, s), kSeoul).toMSecsSinceEpoch() * 1000; }

const qint64 kNow = at(kToday, 15, 0);
constexpr qint64 kSec = 1'000'000;

json event(const char* id, const char* cam, qint64 start, int sev = 1, bool acked = false, const char* alarm = nullptr) {
  json e = {{"id", id}, {"camera_id", cam}, {"type", "motion"}, {"severity", sev}, {"start_us", start}, {"end_us", start},
            {"source", "ingest"}};
  if (acked) e["acked_us"] = start + kSec;
  if (alarm) e["data"] = {{"alarm_id", alarm}};
  return e;
}

class EventSearchPageTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    http_.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "a"}, {"name", "정문"}}, {{"id", "b"}, {"name", "로비"}}}));
    });
    http_.route("GET", "/api/v1/events", [this](const FakeHttpServer::Request& r) {
      if (r.query.queryItemValue("cursor").isEmpty())
        return Response::json(200, {{"events", first_}, {"next_cursor", next_}});
      return Response::json(200, {{"events", json::array({event("e9", "b", at(kToday, 1, 0))})}, {"next_cursor", ""}});
    });
    rest_.setBaseUrl(http_.url());
    EventSearchPage::Deps s;
    s.rest = &rest_;
    s.zone = kSeoul;
    s.now = [] { return kNow; };
    EvidencePage::Deps e;
    e.rest = &rest_;
    e.zone = kSeoul;
    e.now = [] { return kNow; };
    ws_ = std::make_unique<EventsWorkspace>(s, e);
    ws_->resize(1440, 860);
    page_ = ws_->search();
    page_->refreshCameras();
    ASSERT_TRUE(waitFor([&] { return find<QListWidget>("S6-04-list")->count() == 2; }));
  }

  template <class T = QWidget>
  T* find(const QString& name) const {
    return ws_->findChild<T*>(name);
  }

  QString phase() const { return find("S6-08")->property("searchPhase").toString(); }

  void searchAndWait() {
    page_->search();
    ASSERT_TRUE(waitFor([&] { return phase() != QLatin1String("searching"); }));
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  json first_ = json::array({event("e1", "a", at(kToday, 14, 0), 3), event("e2", "b", at(kToday, 13, 0), 1, true),
                             event("e3", "a", at(kToday, 12, 0), 2, false, "AL-7")});
  std::string next_ = "";
  std::unique_ptr<EventsWorkspace> ws_;
  EventSearchPage* page_ = nullptr;
};

}  // namespace

// 화면 요소는 와이어프레임 요소 ID 로 찾을 수 있다.
TEST_F(EventSearchPageTest, ElementIds) {
  for (const char* id : {"S6", "S6-01", "S6-02", "S6-02-today", "S6-02-7d", "S6-02-from", "S6-02-to", "S6-03", "S6-03-toggle",
                         "S6-04", "S6-04-list", "S6-05", "S6-05-motion", "S6-05-severity", "S6-06", "S6-06-acked",
                         "S6-06-search", "S6-07", "S6-08", "S6-08-download", "S6-08-export", "S6-09", "S6-09-state",
                         "S6-10", "S6-11-play", "S6-11-ack", "S6-11-export", "S6-11-bookmark", "S21", "S21-01", "S21-02",
                         "S21-04-unlock", "S21-05-intake", "S6-tab", "S21-tab"})
    EXPECT_NE(find(QString::fromLatin1(id)), nullptr) << id;
  // 서버에 없는 것은 서버 준비 중
  EXPECT_EQ(find("S6-07-state")->property("screenState").toString(), QStringLiteral("server_pending"));
  EXPECT_EQ(find("S6-10-snapshot-state")->property("screenState").toString(), QStringLiteral("server_pending"));
  EXPECT_EQ(find("S6-01-state")->property("screenState").toString(), QStringLiteral("server_pending"));
}

// 필터 → GET /events 인자, 결과 표, 맨 위 선택 · 상세.
TEST_F(EventSearchPageTest, SearchSendsFilterAndFillsTable) {
  find<QAbstractButton>("S6-02-7d")->click();
  find<QListWidget>("S6-04-list")->item(1)->setCheckState(Qt::Checked);
  find<QCheckBox>("S6-05-motion")->setChecked(true);
  find<QComboBox>("S6-05-severity")->setCurrentIndex(1);
  find<QComboBox>("S6-06-acked")->setCurrentIndex(1);
  EXPECT_TRUE(find("S6-06-search")->property("dirty").toBool());
  searchAndWait();
  EXPECT_FALSE(find("S6-06-search")->property("dirty").toBool());
  const auto reqs = http_.requests("GET", "/api/v1/events");
  ASSERT_EQ(reqs.size(), 1);
  const QUrlQuery& q = reqs[0].query;
  EXPECT_EQ(q.queryItemValue("from").toLongLong(), at(QDate(2026, 10, 17), 0, 0));
  EXPECT_EQ(q.queryItemValue("to").toLongLong(), at(kToday.addDays(1), 0, 0));
  EXPECT_EQ(q.queryItemValue("cameras"), QStringLiteral("b"));
  EXPECT_EQ(q.queryItemValue("types"), QStringLiteral("motion"));
  EXPECT_EQ(q.queryItemValue("severity"), QStringLiteral("2"));
  EXPECT_EQ(q.queryItemValue("acked"), QStringLiteral("false"));

  EXPECT_EQ(phase(), QStringLiteral("done"));
  EXPECT_EQ(page_->resultState()->state(), SState::Ready);
  auto* model = page_->table()->model();
  ASSERT_EQ(model->rowCount(), 3);
  EXPECT_EQ(model->index(0, 0).data().toString(), QStringLiteral("2026-10-23 14:00:00"));
  EXPECT_EQ(model->index(0, 1).data().toString(), QStringLiteral("◆ 모션 감지"));
  EXPECT_EQ(model->index(0, 2).data().toString(), QStringLiteral("정문"));
  EXPECT_EQ(model->index(1, 3).data().toString(), QStringLiteral("✓ 확인됨"));
  EXPECT_EQ(find<QLabel>("S6-08-count")->text(), QStringLiteral("3건"));
  EXPECT_EQ(find<QLabel>("S6-10-camera")->text(), QStringLiteral("정문"));
  EXPECT_EQ(find<QLabel>("S6-10-alarm")->text(), QStringLiteral("없음 · 정보 이벤트"));
}

// 매일 시각대 · 요일: 시각대는 서버 인자, 요일은 받은 뒤 거른다.
TEST_F(EventSearchPageTest, TimeOfDayAndWeekday) {
  find<QAbstractButton>("S6-03-toggle")->click();
  EXPECT_TRUE(find("S6-03-nextDay")->isVisibleTo(ws_.get()));  // 22:00~06:00 = 자정 넘김
  find<QAbstractButton>("S6-03-dow-5")->click();                // 금요일 끔(2026-10-23 은 금요일)
  searchAndWait();
  const QUrlQuery q = http_.requests("GET", "/api/v1/events").last().query;
  EXPECT_EQ(q.queryItemValue("tod_from", QUrl::FullyDecoded), QStringLiteral("22:00"));
  EXPECT_EQ(q.queryItemValue("tod_to", QUrl::FullyDecoded), QStringLiteral("06:00"));
  EXPECT_EQ(page_->events().size(), 0);
  EXPECT_EQ(page_->resultState()->state(), SState::Empty);
}

// 필터 안 어디서든 Enter = 검색(목록 · 입력 칸이 키를 먹지 않는다).
TEST_F(EventSearchPageTest, EnterSearches) {
  ws_->show();
  ws_->activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(ws_.get()));
  for (const char* id : {"S6-04-list", "S6-02-from"}) {
    const auto before = http_.requests("GET", "/api/v1/events").size();
    QWidget* w = find(QString::fromLatin1(id));
    w->setFocus();
    QTest::keyClick(w, Qt::Key_Return);
    ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == before + 1; })) << id;
    ASSERT_TRUE(waitFor([&] { return phase() == QLatin1String("done"); }));
  }
}

// 다음 커서가 있으면 아래 끝에서 이어 받는다.
TEST_F(EventSearchPageTest, LoadMoreWithCursor) {
  next_ = "1:e3";
  searchAndWait();
  EXPECT_EQ(find<QLabel>("S6-08-count")->text(), QStringLiteral("3건+"));
  // 표가 다 차지 않으면 스스로 다음 묶음을 부른다
  ASSERT_TRUE(waitFor([&] { return page_->events().size() == 4; }));
  EXPECT_EQ(http_.requests("GET", "/api/v1/events").last().query.queryItemValue("cursor", QUrl::FullyDecoded),
            QStringLiteral("1:e3"));
  EXPECT_TRUE(page_->nextCursor().isEmpty());
  EXPECT_EQ(find<QLabel>("S6-08-count")->text(), QStringLiteral("4건"));
}

// 0건 → 원인 + [이번 달로 넓히기], 누르면 이번 달로 다시 찾는다.
TEST_F(EventSearchPageTest, EmptyThenWidenToMonth) {
  first_ = json::array();
  searchAndWait();
  EXPECT_EQ(page_->resultState()->state(), SState::Empty);
  EXPECT_EQ(find<QLabel>("S6-08-count")->text(), QStringLiteral("0건"));
  emit page_->resultState()->actionRequested();
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == 2 && phase() == "done"; }));
  EXPECT_EQ(http_.requests("GET", "/api/v1/events").last().query.queryItemValue("from").toLongLong(),
            at(QDate(2026, 10, 1), 0, 0));
}

// 404 → 서버 준비 중 · 403 → 권한 없음 · 연결 실패는 직전 결과를 흐리게 두고 오류.
TEST_F(EventSearchPageTest, ProbeStates) {
  searchAndWait();
  ASSERT_EQ(page_->table()->model()->rowCount(), 3);
  http_.route("GET", "/api/v1/events", [](const auto&) { return Response::error(500, "internal", "고장"); });
  searchAndWait();
  EXPECT_EQ(phase(), QStringLiteral("error"));
  EXPECT_EQ(page_->resultState()->state(), SState::Error);
  EXPECT_EQ(page_->table()->model()->rowCount(), 3);  // 직전 결과 유지
  http_.route("GET", "/api/v1/events", [](const auto&) { return Response::error(403, "forbidden", "권한 없음"); });
  searchAndWait();
  EXPECT_EQ(page_->resultState()->state(), SState::NoPermission);
  http_.route("GET", "/api/v1/events", [](const auto&) { return Response::error(404, "not_found", "없음"); });
  searchAndWait();
  EXPECT_EQ(page_->resultState()->state(), SState::ServerPending);
}

// 검색 중 [취소] — 늦게 온 응답은 버린다.
TEST_F(EventSearchPageTest, CancelDropsLateResponse) {
  http_.route("GET", "/api/v1/events", [this](const auto&) {
    Response r = Response::json(200, {{"events", first_}, {"next_cursor", ""}});
    r.delay_ms = 300;
    return r;
  });
  page_->search();
  EXPECT_EQ(phase(), QStringLiteral("searching"));
  EXPECT_TRUE(find("S6-08-cancel")->isVisibleTo(ws_.get()));
  find<QPushButton>("S6-08-cancel")->click();
  EXPECT_EQ(phase(), QStringLiteral("idle"));
  QTest::qWait(600);
  EXPECT_EQ(page_->table()->model()->rowCount(), 0);
}

// 정보 이벤트는 바로 확인, 알람 연결 이벤트는 조치 메모(필수) → 알람 처리 요청.
TEST_F(EventSearchPageTest, AcknowledgeInfoAndAlarmEvent) {
  http_.route("POST", "/api/v1/events/e1/ack", [](const auto&) { return Response::json(200, {{"ok", true}}); });
  searchAndWait();
  find<QPushButton>("S6-11-ack")->click();
  ASSERT_TRUE(waitFor([&] { return page_->table()->model()->index(0, 3).data().toString() == QStringLiteral("✓ 확인됨"); }));
  EXPECT_FALSE(find("S6-11-ack")->isVisibleTo(ws_.get()));

  QSignalSpy notices(page_, &EventSearchPage::notice);
  page_->table()->selectRow(2);  // e3 — 알람 AL-7
  EXPECT_EQ(find<QLabel>("S6-10-alarm")->text(), QStringLiteral("AL-7"));
  find<QPushButton>("S6-11-ack")->click();
  EXPECT_TRUE(find("S6-11-memo")->isVisibleTo(ws_.get()));
  EXPECT_FALSE(find("S6-11-memo-ok")->isEnabled());
  find<QPlainTextEdit>("S6-11-memo-text")->setPlainText(QStringLiteral("순찰조 확인"));
  ASSERT_TRUE(find("S6-11-memo-ok")->isEnabled());
  find<QPushButton>("S6-11-memo-ok")->click();
  ASSERT_TRUE(waitFor([&] { return notices.size() == 1; }));
  EXPECT_EQ(notices[0][0].toString(), QStringLiteral("서버 준비 중 — POST /api/v1/alarms/AL-7/resolve"));
  const auto posts = http_.requests("POST", "/api/v1/alarms/AL-7/resolve");
  ASSERT_EQ(posts.size(), 1);
  EXPECT_EQ(posts[0].json()["memo"], "순찰조 확인");
  EXPECT_EQ(page_->table()->model()->index(2, 3).data().toString(), QStringLiteral("○ 미확인"));
}

// 다중 선택 → download.open · export.open, 줄 활성화 · [이 시점 재생] → playback.open(5초 전), 북마크 → bookmark.add.
TEST_F(EventSearchPageTest, IntentsFromSelection) {
  searchAndWait();
  QSignalSpy intents(page_, &EventSearchPage::intentRequested);
  page_->table()->selectAll();
  find<QPushButton>("S6-08-download")->click();
  find<QPushButton>("S6-08-export")->click();
  ASSERT_EQ(intents.size(), 2);
  EXPECT_EQ(intents[0][0].toString(), QStringLiteral("download.open"));
  EXPECT_EQ(intents[1][0].toString(), QStringLiteral("export.open"));
  const QVariantMap args = intents[0][1].toMap();
  EXPECT_EQ(args.value("cameras").toStringList(), (QStringList{QStringLiteral("a"), QStringLiteral("b")}));
  EXPECT_EQ(args.value("start_us").toLongLong(), at(kToday, 12, 0) - kClipBeforeUs);
  EXPECT_EQ(args.value("end_us").toLongLong(), at(kToday, 14, 0) + kClipAfterUs);

  page_->table()->selectRow(1);
  emit page_->table()->activated(page_->table()->model()->index(1, 0));
  ASSERT_EQ(intents.size(), 3);
  EXPECT_EQ(intents[2][0].toString(), QStringLiteral("playback.open"));
  EXPECT_EQ(intents[2][1].toMap().value("cameras").toStringList(), QStringList{QStringLiteral("b")});
  EXPECT_EQ(intents[2][1].toMap().value("at_us").toLongLong(), at(kToday, 13, 0) - kClipBeforeUs);
  find<QPushButton>("S6-11-bookmark")->click();
  ASSERT_EQ(intents.size(), 4);
  EXPECT_EQ(intents[3][0].toString(), QStringLiteral("bookmark.add"));
  EXPECT_EQ(intents[3][1].toMap().value("camera").toString(), QStringLiteral("b"));
}

// events.search — 카메라 · 기간 · 유형을 채우고 바로 찾는다(목록에 없는 유형도 싣는다).
TEST_F(EventSearchPageTest, OpenSearchFillsConditions) {
  page_->openSearch({QStringLiteral("a")}, at(kToday, 9, 0), at(kToday, 10, 0), QStringLiteral("camera.offline_x"));
  ASSERT_TRUE(waitFor([&] { return phase() == QLatin1String("done"); }));
  const QUrlQuery q = http_.requests("GET", "/api/v1/events").last().query;
  EXPECT_EQ(q.queryItemValue("cameras"), QStringLiteral("a"));
  EXPECT_EQ(q.queryItemValue("from").toLongLong(), at(kToday, 9, 0));
  EXPECT_EQ(q.queryItemValue("to").toLongLong(), at(kToday, 10, 1));  // 끝 분 포함
  EXPECT_EQ(q.queryItemValue("types"), QStringLiteral("camera.offline_x"));
  EXPECT_TRUE(find<QAbstractButton>("S6-02-custom")->isChecked());
  page_->resetFilter();
  EXPECT_TRUE(page_->query().types.isEmpty());
  EXPECT_TRUE(page_->query().cameras.isEmpty());
}

// S21: 서버에 북마크가 없으면 서버 준비 중, 있으면 목록 · 거름 · 상세 · 잠금 해제 막힘 · 확인 창.
TEST_F(EventSearchPageTest, EvidencePendingThenList) {
  EvidencePage* ev = ws_->evidence();
  find<QAbstractButton>("S21-tab")->click();
  ASSERT_TRUE(waitFor([&] { return ev->state()->state() == SState::ServerPending; }));
  EXPECT_FALSE(find("S21-05-intake")->isEnabled());

  const qint64 day = 86400LL * kSec;
  http_.route("GET", "/api/v1/bookmarks", [=](const auto&) {
    return Response::json(
        200, {{"bookmarks", json::array({{{"id", "b1"}, {"camera", "a"}, {"at_us", kNow - day}, {"name", "주차장 사고"}},
                                         {{"id", "b2"},
                                          {"camera", "b"},
                                          {"at_us", kNow - 2 * day},
                                          {"locked", true},
                                          {"lock_until_us", kNow + 3 * day},
                                          {"request_id", "12"}},
                                         {{"id", "b3"}, {"camera", "a"}, {"at_us", kNow}, {"name", "출입 기록"},
                                          {"locked", true}, {"lock_until_us", kNow + 90 * day}}})}});
  });
  http_.route("POST", "/api/v1/bookmarks/b3/unlock", [](const auto&) { return Response::json(200, {{"ok", true}}); });
  ev->reload();
  ASSERT_TRUE(waitFor([&] { return ev->state()->state() == SState::Ready; }));
  EXPECT_TRUE(find("S21-05-intake")->isEnabled());
  EXPECT_EQ(ev->table()->model()->rowCount(), 3);
  EXPECT_EQ(ev->table()->model()->index(0, 1).data().toString(), QStringLiteral("정문"));  // 검색 쪽 카메라 이름
  EXPECT_FALSE(find("S21-04-unlock")->isVisibleTo(ws_.get()));                            // 북마크만 — 잠금 해제 없음

  ev->setFilter(BookmarkFilter::Locked);
  ASSERT_EQ(ev->visible().size(), 2);
  EXPECT_EQ(ev->visible()[0].id, QStringLiteral("b2"));
  EXPECT_FALSE(find("S21-04-unlock")->isEnabled());
  EXPECT_EQ(find<QLabel>("S21-04-blocked")->text(), QStringLiteral("⊘ 열람 요구 #12 이 걸려 있어 해제할 수 없습니다"));
  EXPECT_TRUE(find("S21-05")->isVisibleTo(ws_.get()));
  EXPECT_EQ(ev->askUnlock(), nullptr);

  ev->selectRow(1);  // b3
  ASSERT_TRUE(find("S21-04-unlock")->isEnabled());
  ui::kit::DangerConfirm* dlg = ev->askUnlock();
  ASSERT_NE(dlg, nullptr);
  auto* pw = dlg->findChild<QLineEdit*>(QStringLiteral("S21-04-password"));
  ASSERT_NE(pw, nullptr);
  dlg->reasonEdit()->setText(QStringLiteral("사건 종결"));
  dlg->nameEdit()->setText(QStringLiteral("출입 기록"));
  EXPECT_FALSE(dlg->executeButton()->isEnabled());  // 비밀번호가 비었다
  pw->setText(QStringLiteral("secret"));
  ASSERT_TRUE(dlg->executeButton()->isEnabled());
  dlg->executeButton()->click();
  ASSERT_TRUE(waitFor([&] { return http_.requests("POST", "/api/v1/bookmarks/b3/unlock").size() == 1; }));
  const json body = http_.requests("POST", "/api/v1/bookmarks/b3/unlock")[0].json();
  EXPECT_EQ(body["reason"], "사건 종결");
  EXPECT_EQ(body["password"], "secret");
}

// 설치 — 이벤트 작업 공간 · 의도 events.search · bookmark.list.
TEST(EventSearchInstall, RegistersWorkspaceAndIntents) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  net::SessionManager session;
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installEventSearch(ctx);
  EXPECT_TRUE(host.hasIntent(QStringLiteral("events.search")));
  EXPECT_TRUE(host.hasIntent(QStringLiteral("bookmark.list")));
  auto* ws = window.findChild<EventsWorkspace*>(QStringLiteral("eventsWorkspace"));
  ASSERT_NE(ws, nullptr);
  EXPECT_NE(window.findChild<EventSearchPage*>(QStringLiteral("S6")), nullptr);

  host.invoke(QStringLiteral("bookmark.list"));
  EXPECT_EQ(window.workspace(), Workspace::Events);
  EXPECT_EQ(ws->tab(), EventsWorkspace::Tab::Evidence);
  window.setWorkspace(Workspace::Live);
  host.invoke(QStringLiteral("events.search"), {{QStringLiteral("cameras"), QVariantList{QStringLiteral("cam1")}},
                                                {QStringLiteral("from_us"), at(kToday, 9, 0)},
                                                {QStringLiteral("to_us"), at(kToday, 10, 0)}});
  EXPECT_EQ(window.workspace(), Workspace::Events);
  EXPECT_EQ(ws->tab(), EventsWorkspace::Tab::Search);
  EXPECT_EQ(ws->search()->query().cameras, QStringList{QStringLiteral("cam1")});
}
