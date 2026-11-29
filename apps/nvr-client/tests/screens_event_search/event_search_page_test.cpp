// 이벤트 검색(S6) · 북마크 · 증거 보존(S21) 화면 시험 — 가짜 REST 로 요소 ID · 검색 요청 · 이어 받기 · 빈/오류/서버 준비 중 ·
// 확인(정보 이벤트 · 알람 연결 이벤트의 조치 메모) · 다중 선택 의도 · 재생 의도 · events.search · 북마크 목록 · 잠금 해제 확인 창 ·
// 설치(의도 · 작업 공간)를 본다.
#include <QAbstractButton>
#include <QBuffer>
#include <QCheckBox>
#include <QImage>
#include <QListView>
#include <QToolButton>
#include <QUrlQuery>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPointer>
#include <QTreeWidget>
#include <algorithm>
#include <cstdlib>
#include <QPushButton>
#include <QFile>
#include <QSignalSpy>
#include <QSet>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QTemporaryDir>
#include <QTest>
#include <QTimeEdit>
#include <gtest/gtest.h>

#include "layout/layout.h"
#include "layout/layout_model.h"

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/event_search/event_search_widgets.h"
#include "screens/event_search/events_workspace.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/data_table.h"
#include "ui/help_button.h"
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
    s.csv_path = [this] { return csv_file_; };
    s.me = {QStringLiteral("u1"), QStringLiteral("관제1")};
    EvidencePage::Deps e;
    e.rest = &rest_;
    e.zone = kSeoul;
    e.now = [] { return kNow; };
    ws_ = std::make_unique<EventsWorkspace>(s, e);
    ws_->resize(1440, 860);
    page_ = ws_->search();
    page_->refreshCameras();
    // 지역(GET /regions)이 없으면 평면 목록, 저장한 필터(GET /me/layout)가 없으면 서버 준비 중
    ASSERT_TRUE(waitFor([&] {
      return page_->cameraTree()->topLevelItemCount() == 2 &&
             find("S6-01-state")->property("screenState").toString() != QLatin1String("loading") &&
             http_.requests("GET", "/api/v1/regions").size() == 1;
    }));
  }

  QTreeWidgetItem* camera(int i) const { return page_->cameraTree()->topLevelItem(i); }
  QString alarmText() const { return find("S6-10-alarm")->property("plainText").toString(); }
  // 시각대를 끈다(처음 조건은 이미 꺼짐 — U-046 결함 4) — 시각대와 상관없는 시험용
  void todOff() {
    if (find<QAbstractButton>("S6-03-toggle")->isChecked()) find<QAbstractButton>("S6-03-toggle")->click();
  }

  template <class T = QWidget>
  T* find(const QString& name) const {
    return ws_->findChild<T*>(name);
  }
  // ? 단추는 objectName 이 공용 helpButton(원 모양 QSS)이라 요소 ID 를 property("elementId") 에 둔다
  QWidget* findId(const QString& id) const {
    if (QWidget* w = find(id)) return w;
    for (QWidget* w : ws_->findChildren<QWidget*>())
      if (w->property("elementId").toString() == id) return w;
    return nullptr;
  }
  // 와이어프레임 r.pick 흉내 — 표 · 카드의 그 줄을 마우스로 누른다
  void clickRow(QAbstractItemView* view, int row) {
    ws_->show();
    const QModelIndex idx = view->model()->index(row, 0);
    ASSERT_TRUE(waitFor([&] { return view->isVisible() && !view->visualRect(idx).isEmpty(); }));
    QTest::mouseClick(view->viewport(), Qt::LeftButton, {}, view->visualRect(idx).center());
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
  QString csv_file_;
  std::unique_ptr<EventsWorkspace> ws_;
  EventSearchPage* page_ = nullptr;
};

}  // namespace

// 화면 요소는 와이어프레임 요소 ID 로 찾을 수 있다.
TEST_F(EventSearchPageTest, ElementIds) {
  for (const char* id : {"S6", "S6-01", "S6-02", "S6-02-today", "S6-02-7d", "S6-02-from", "S6-02-to", "S6-03", "S6-03-toggle",
                         "S6-04", "S6-04-list", "S6-04-help", "S6-05", "S6-05-motion", "S6-05-motion-count", "S6-05-system",
                         "S6-06", "S6-06-acked", "S6-06-search", "S6-06-save", "S6-07", "S6-07-bars", "S6-08", "S6-08-hour",
                         "S6-08-excluded", "S6-08-thumbs", "S6-08-list", "S6-08-csv", "S6-08-searching", "S6-08-cancel",
                         "S6-08-skeletons", "S6-09", "S6-09-cards", "S6-09-list", "S6-09-state", "S6-10", "S6-10-snapshot-state",
                         "S6-11-memo", "S6-11-play", "S6-11-ack", "S6-11-export", "S6-11-bookmark", "S21", "S21-head",
                         "S21-help", "S21-01", "S21-01-filter-expired", "S21-01-legend", "S21-02", "S21-02-link", "S21-02-memo",
                         "S21-04", "S21-04-unlock", "S21-05", "S21-05-steps", "S21-05-intake", "S21-05-close", "S6-tab", "S21-tab"})
    EXPECT_NE(findId(QString::fromLatin1(id)), nullptr) << id;
  // ? 단추는 모두 공용 helpButton 모양(원 테두리) — objectName 을 요소 ID 로 바꾸면 공용 QSS 가 빠진다
  for (ui::HelpButton* h : ws_->findChildren<ui::HelpButton*>()) EXPECT_EQ(h->objectName(), QStringLiteral("helpButton"));
  for (const char* id : {"S6-01-help", "S6-04-help", "S6-05-help", "S21-help"})
    EXPECT_NE(qobject_cast<ui::HelpButton*>(findId(QString::fromLatin1(id))), nullptr) << id;
  // 저장한 필터는 계정 레이아웃에 칸이 없어 서버 준비 중, [필터 저장] 비활성 + 툴팁. CSV 는 검색 전이라 비활성.
  EXPECT_EQ(find("S6-01-state")->property("screenState").toString(), QStringLiteral("server_pending"));
  EXPECT_FALSE(find("S6-06-save")->isEnabled());
  EXPECT_TRUE(find("S6-06-save")->toolTip().startsWith(QStringLiteral("서버 준비 중")));
  EXPECT_FALSE(find("S6-08-csv")->isEnabled());
  EXPECT_FALSE(find("S6-08-csv")->toolTip().isEmpty());
  EXPECT_EQ(find("S6-07-state")->property("screenState").toString(), QStringLiteral("empty"));
  // 결과는 썸네일 보기가 처음(와이어프레임)
  EXPECT_EQ(find("S6-09")->property("view").toString(), QStringLiteral("thumb"));
  EXPECT_EQ(page_->view(), EventSearchPage::View::Thumb);
  // 처음 조건: 최근 7일 · 침입 · 라인 · 모션 · 매일 시각대는 꺼짐(U-046 결함 4 — 켜 두면 「오늘 · 검색」 이 낮 이벤트 0건).
  // 22:00~06:00(+1일) · 월~금 은 켤 때를 위해 미리 채워 둔다(디자인 S6-03 「처음 상태」)
  EXPECT_TRUE(find<QAbstractButton>("S6-02-7d")->isChecked());
  EXPECT_FALSE(find<QAbstractButton>("S6-03-toggle")->isChecked());
  EXPECT_FALSE(page_->query().tod_from_s.has_value());
  find<QAbstractButton>("S6-03-toggle")->click();
  EXPECT_EQ(find<QTimeEdit>("S6-03-from")->time(), QTime(22, 0));
  EXPECT_EQ(find<QTimeEdit>("S6-03-to")->time(), QTime(6, 0));
  EXPECT_TRUE(find("S6-03-nextDay")->isVisibleTo(ws_.get()));
  EXPECT_TRUE(find<QAbstractButton>("S6-03-dow-5")->isChecked());
  EXPECT_FALSE(find<QAbstractButton>("S6-03-dow-6")->isChecked());
  const EventQuery q = page_->query();
  EXPECT_EQ(q.types, (QStringList{QStringLiteral("intrusion"), QStringLiteral("line_crossing"), QStringLiteral("motion")}));
  EXPECT_EQ(q.dow_mask, 0x1f);
  // 시스템 이벤트 줄은 서버 유형 둘을 묶는다
  find<QCheckBox>("S6-05-system")->setChecked(true);
  EXPECT_TRUE(page_->query().types.contains(QStringLiteral("camera.offline")));
  EXPECT_TRUE(page_->query().types.contains(QStringLiteral("recording.failed")));
  // S21 머리: ? 는 세그먼트 바로 뒤(와이어프레임) — 탭을 바꾸면 세그먼트가 그 앞에 붙는다
  ws_->showTab(EventsWorkspace::Tab::Evidence);
  auto* bar = qobject_cast<QBoxLayout*>(find("S21-head")->layout());
  ASSERT_NE(bar, nullptr);
  EXPECT_EQ(bar->indexOf(find("eventsTabs")), 0);
  EXPECT_EQ(bar->indexOf(findId("S21-help")), 1);
}

// 탭 세그먼트는 보이는 화면의 위 줄 맨 앞에 붙는다(따로 탭 줄을 두지 않는다).
TEST_F(EventSearchPageTest, TabSegmentDocksIntoTopBar) {
  QWidget* seg = find("eventsTabs");
  ASSERT_NE(seg, nullptr);
  EXPECT_EQ(seg->parentWidget(), find("S6-01"));
  find<QAbstractButton>("S21-tab")->click();
  EXPECT_EQ(ws_->tab(), EventsWorkspace::Tab::Evidence);
  EXPECT_EQ(seg->parentWidget(), find("S21-head"));
  find<QAbstractButton>("S6-tab")->click();
  EXPECT_EQ(seg->parentWidget(), find("S6-01"));
}

// 필터 → GET /events 인자, 결과 표, 맨 위 선택 · 상세.
TEST_F(EventSearchPageTest, SearchSendsFilterAndFillsTable) {
  todOff();
  find<QAbstractButton>("S6-02-7d")->click();
  camera(1)->setCheckState(0, Qt::Checked);
  find<QCheckBox>("S6-05-intrusion")->setChecked(false);
  find<QCheckBox>("S6-05-line_crossing")->setChecked(false);
  find<QCheckBox>("S6-05-motion")->setChecked(true);
  find<QComboBox>("S6-06-acked")->setCurrentIndex(1);
  EXPECT_EQ(find<QLabel>("S6-04-count")->text(), QStringLiteral("1 / 2대"));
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
  EXPECT_FALSE(q.hasQueryItem("severity"));
  EXPECT_EQ(q.queryItemValue("acked"), QStringLiteral("false"));
  EXPECT_EQ(q.queryItemValue("facets"), QStringLiteral("hour,type"));
  EXPECT_FALSE(q.hasQueryItem("dow"));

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
  EXPECT_EQ(alarmText(), QStringLiteral("없음 · 정보 이벤트"));
  // 결과가 있으면 CSV 를 누를 수 있다
  EXPECT_TRUE(find("S6-08-csv")->isEnabled());
  // 서버가 facets 를 주지 않으면 분포만 서버 준비 중, 유형 건수는 비어 있다(받은 쪽으로 지어내지 않는다)
  EXPECT_EQ(find("S6-07-state")->property("screenState").toString(), QStringLiteral("server_pending"));
  EXPECT_TRUE(find<QLabel>("S6-05-motion-count")->text().isEmpty());
  EXPECT_FALSE(find("S6-08-excluded")->isVisibleTo(ws_.get()));
}

// 매일 시각대 · 요일(toggleTod · dw.pick): 시각대는 서버 인자, 요일은 서버 인자 + 받은 뒤 다시 거른다.
TEST_F(EventSearchPageTest, TimeOfDayAndWeekday) {
  // 처음 = 꺼짐(U-046 결함 4) — 켜면 미리 채운 22:00~06:00 · 월~금
  ASSERT_FALSE(find<QAbstractButton>("S6-03-toggle")->isChecked());
  find<QAbstractButton>("S6-03-toggle")->click();
  EXPECT_TRUE(find("S6-03-nextDay")->isVisibleTo(ws_.get()));  // 22:00~06:00 = 자정 넘김
  find<QAbstractButton>("S6-03-dow-5")->click();                // 금요일 끔(2026-10-23 은 금요일)
  find<QAbstractButton>("S6-03-dow-7")->click();                // 일요일 켬
  searchAndWait();
  const QUrlQuery q = http_.requests("GET", "/api/v1/events").last().query;
  EXPECT_EQ(q.queryItemValue("tod_from", QUrl::FullyDecoded), QStringLiteral("22:00"));
  EXPECT_EQ(q.queryItemValue("tod_to", QUrl::FullyDecoded), QStringLiteral("06:00"));
  EXPECT_EQ(q.queryItemValue("dow", QUrl::FullyDecoded), QStringLiteral("1-4,7"));
  EXPECT_EQ(page_->events().size(), 0);
  EXPECT_EQ(page_->resultState()->state(), SState::Empty);
  // 끄면 시각대 줄이 숨고 인자도 빠진다
  find<QAbstractButton>("S6-03-toggle")->click();
  EXPECT_FALSE(find("S6-03-row")->isVisibleTo(ws_.get()));
  searchAndWait();
  const QUrlQuery q2 = http_.requests("GET", "/api/v1/events").last().query;
  EXPECT_FALSE(q2.hasQueryItem("tod_from"));
  EXPECT_FALSE(q2.hasQueryItem("dow"));
  EXPECT_EQ(page_->events().size(), 3);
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
  // 0건 카드의 [이번 달로 넓히기] 단추를 누른다(신호를 바로 쏘지 않는다)
  auto* widen = page_->resultState()->findChild<QPushButton*>(QStringLiteral("stateAction"));
  ASSERT_NE(widen, nullptr);
  ASSERT_TRUE(widen->isVisibleTo(ws_.get()));
  EXPECT_EQ(widen->text(), QStringLiteral("이번 달로 넓히기"));
  widen->click();
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == 2 && phase() == "done"; }));
  EXPECT_EQ(http_.requests("GET", "/api/v1/events").last().query.queryItemValue("from").toLongLong(),
            at(QDate(2026, 10, 1), 0, 0));
  EXPECT_TRUE(find<QAbstractButton>("S6-02-month")->isChecked());
}

namespace {
json hourFacets();  // 아래(HourBarPickAndClear 앞)에 있다
}  // namespace

// 와이어프레임 search(patch) = { phase: searching, hour: -1, memo: false } — [검색] · Enter · [이번 달로 넓히기] 는 막대로 고른
// 시각 거름을 풀고 조치 메모 창을 닫는다. 막대(br.pick)와 [다시 시도]만 고른 시각을 그대로 싣는다.
TEST_F(EventSearchPageTest, RunSearchClearsHourAndMemo) {
  http_.route("GET", "/api/v1/events", [this](const FakeHttpServer::Request& r) {
    json body = {{"events", first_}, {"next_cursor", ""}};
    if (r.query.hasQueryItem("facets")) body["facets"] = hourFacets();
    return Response::json(200, body);
  });
  todOff();
  searchAndWait();
  page_->pickHour(2);
  ASSERT_TRUE(waitFor([&] { return phase() == QLatin1String("done") && page_->pickedHour() == 2; }));
  EXPECT_EQ(http_.requests("GET", "/api/v1/events").last().query.queryItemValue("tod_from", QUrl::FullyDecoded),
            QStringLiteral("02:00"));
  // 알람 연결 이벤트의 조치 메모 창을 연 채로 [검색]
  clickRow(page_->cards(), 2);  // e3 — AL-7
  find<QPushButton>("S6-11-ack")->click();
  ASSERT_TRUE(find("S6-11-memo")->isVisibleTo(ws_.get()));
  const auto before = http_.requests("GET", "/api/v1/events").size();
  find<QPushButton>("S6-06-search")->click();
  EXPECT_FALSE(find("S6-11-memo")->isVisibleTo(ws_.get()));  // 응답을 기다리지 않고 바로 닫힌다
  EXPECT_EQ(page_->pickedHour(), -1);
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == before + 1 && phase() == "done"; }));
  QUrlQuery q = http_.requests("GET", "/api/v1/events").last().query;
  EXPECT_FALSE(q.hasQueryItem("tod_from"));
  EXPECT_TRUE(q.hasQueryItem("facets"));
  EXPECT_FALSE(find("S6-08-hour")->isVisibleTo(ws_.get()));
  EXPECT_EQ(page_->hourBars()->selected(), -1);

  // 막대로 고른 검색이 실패 → 띠의 [다시 시도] 는 고른 시각 그대로 다시 보낸다
  http_.route("GET", "/api/v1/events", [](const auto&) { return Response::error(500, "internal", "고장"); });
  page_->pickHour(4);
  ASSERT_TRUE(waitFor([&] { return phase() == QLatin1String("error"); }));
  http_.route("GET", "/api/v1/events", [](const auto&) {
    return Response::json(200, {{"events", json::array()}, {"next_cursor", ""}});
  });
  auto* retry = page_->resultState()->findChild<QPushButton*>(QStringLiteral("stateBannerRetry"));
  ASSERT_NE(retry, nullptr);
  ASSERT_TRUE(retry->isVisibleTo(ws_.get()));
  retry->click();
  ASSERT_TRUE(waitFor([&] { return phase() == QLatin1String("done"); }));
  EXPECT_EQ(page_->pickedHour(), 4);
  EXPECT_EQ(http_.requests("GET", "/api/v1/events").last().query.queryItemValue("tod_from", QUrl::FullyDecoded),
            QStringLiteral("04:00"));
  // 0건 → [이번 달로 넓히기] 는 시각을 푼다
  ASSERT_EQ(page_->resultState()->state(), SState::Empty);
  auto* widen = page_->resultState()->findChild<QPushButton*>(QStringLiteral("stateAction"));
  ASSERT_TRUE(widen && widen->isVisibleTo(ws_.get()));
  widen->click();
  ASSERT_TRUE(waitFor([&] { return phase() == QLatin1String("done"); }));
  EXPECT_EQ(page_->pickedHour(), -1);
  q = http_.requests("GET", "/api/v1/events").last().query;
  EXPECT_FALSE(q.hasQueryItem("tod_from"));
  EXPECT_EQ(q.queryItemValue("from").toLongLong(), at(QDate(2026, 10, 1), 0, 0));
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
  // 검색 중(isSearching) = 진행 카드(스피너 · "검색 중…" · n대 · 기간 · [취소]) + 자리표시 카드 8장, 건수 "— 건"
  auto* views = find<QStackedWidget>("S6-09");
  EXPECT_EQ(views->currentWidget(), find("S6-08-searching"));
  EXPECT_TRUE(find("S6-08-cancel")->isVisibleTo(ws_.get()));
  EXPECT_EQ(find<QLabel>("S6-08-progress-meta")->text(), QStringLiteral("2대 · 최근 7일 합계"));
  EXPECT_EQ(find<SkeletonGrid>("S6-08-skeletons")->count(), EventSearchPage::kSkeletons);
  EXPECT_EQ(find<QLabel>("S6-08-count")->text(), QStringLiteral("— 건"));
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == 1; }));  // 첫 요청이 서버에 닿았다
  find<QPushButton>("S6-08-cancel")->click();
  EXPECT_EQ(phase(), QStringLiteral("idle"));
  EXPECT_EQ(page_->resultState()->state(), SState::Empty);
  EXPECT_EQ(views->currentWidget(), page_->cards());  // 썸네일 보기로 돌아온다
  // 더 늦게 오는(600ms) 두 번째 검색이 끝날 때면 취소한 첫 응답(300ms)은 이미 왔다 — 그것이 표에 붙지 않았어야 한다
  http_.route("GET", "/api/v1/events", [](const auto&) {
    Response r = Response::json(200, {{"events", json::array({event("z1", "a", at(kToday, 9, 0))})}, {"next_cursor", ""}});
    r.delay_ms = 600;
    return r;
  });
  page_->search();
  ASSERT_TRUE(waitFor([&] { return phase() == QLatin1String("done"); }));
  ASSERT_EQ(page_->events().size(), 1);
  EXPECT_EQ(page_->events()[0].id, QStringLiteral("z1"));
  EXPECT_EQ(page_->table()->model()->rowCount(), 1);
}

// 정보 이벤트는 바로 확인, 알람 연결 이벤트는 조치 메모(필수) → 알람 처리 요청.
TEST_F(EventSearchPageTest, AcknowledgeInfoAndAlarmEvent) {
  http_.route("POST", "/api/v1/events/e1/ack", [](const auto&) { return Response::json(200, {{"ok", true}}); });
  searchAndWait();
  find<QPushButton>("S6-11-ack")->click();
  ASSERT_TRUE(waitFor([&] { return page_->table()->model()->index(0, 3).data().toString() == QStringLiteral("✓ 확인됨"); }));
  EXPECT_FALSE(find("S6-11-ack")->isVisibleTo(ws_.get()));

  QSignalSpy notices(page_, &EventSearchPage::notice);
  page_->table()->selectRow(2);  // e3 — 알람 AL-7(처리 담당 없음)
  EXPECT_EQ(alarmText(), QStringLiteral("AL-7 · 미처리"));
  EXPECT_TRUE(find<QLabel>("S6-10-alarm")->text().contains(QStringLiteral("href=\"alarm:AL-7\"")));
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

// 다중 선택 → download.open(오른쪽 단추 메뉴) · export.open([내보내기]), 줄 활성화 · [이 시점 재생] → playback.open(5초 전),
// 북마크 → bookmark.add, 알람 번호 링크 → alarm.open.
TEST_F(EventSearchPageTest, IntentsFromSelection) {
  searchAndWait();
  QSignalSpy intents(page_, &EventSearchPage::intentRequested);
  page_->table()->selectAll();
  EXPECT_EQ(find("S6-11-export")->toolTip(), QStringLiteral("고른 이벤트 3건의 구간을 내보내기(S5)"));
  page_->downloadSelected();  // 메뉴 "내려받기 — 3건"
  find<QPushButton>("S6-11-export")->click();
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
  find<QAbstractButton>("S6-11-bookmark")->click();
  ASSERT_EQ(intents.size(), 4);
  EXPECT_EQ(intents[3][0].toString(), QStringLiteral("bookmark.add"));
  EXPECT_EQ(intents[3][1].toMap().value("camera").toString(), QStringLiteral("b"));
  // 알람 번호(S6-10 알람 칸 링크) → 알람 콘솔
  page_->table()->selectRow(2);
  emit find<QLabel>("S6-10-alarm")->linkActivated(QStringLiteral("alarm:AL-7"));
  ASSERT_EQ(intents.size(), 5);
  EXPECT_EQ(intents[4][0].toString(), QStringLiteral("alarm.open"));
  EXPECT_EQ(intents[4][1].toMap().value("alarm").toString(), QStringLiteral("AL-7"));
  EXPECT_EQ(intents[4][1].toMap().value("event").toString(), QStringLiteral("e3"));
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
  // 다른 화면이 연 검색은 그 구간 전부 — 매일 시각대 · 요일은 끈다
  EXPECT_FALSE(find<QAbstractButton>("S6-03-toggle")->isChecked());
  EXPECT_FALSE(q.hasQueryItem("tod_from"));
  // 초기화 = 처음 조건(최근 7일 · 시각대 꺼짐 — U-046 결함 4 · 기본 유형 · 전체 카메라)
  page_->resetFilter();
  EXPECT_EQ(page_->query().types,
            (QStringList{QStringLiteral("intrusion"), QStringLiteral("line_crossing"), QStringLiteral("motion")}));
  EXPECT_TRUE(page_->query().cameras.isEmpty());
  EXPECT_TRUE(find<QAbstractButton>("S6-02-7d")->isChecked());
  EXPECT_FALSE(find<QAbstractButton>("S6-03-toggle")->isChecked());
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
  EXPECT_EQ(find<QLabel>("S21-04-blocked")->text(), QStringLiteral("⊘ 열린 열람 요구 #12 이 걸려 있어 해제할 수 없습니다"));
  EXPECT_TRUE(find("S21-05")->isVisibleTo(ws_.get()));
  EXPECT_EQ(ev->askUnlock(), nullptr);

  clickRow(ev->table(), 1);  // b3 — 줄을 마우스로 고르면 상세가 바뀐다(r.pick)
  EXPECT_EQ(find<QLabel>("S21-02-title")->text(), QStringLiteral("출입 기록"));
  auto* unlock = find<QPushButton>("S21-04-unlock");
  ASSERT_TRUE(unlock->isEnabled());
  // [잠금 해제] = 와이어프레임 class="b d"(bb 바탕 · rect 글자) — 공용 보조 버튼 모양이 아니다
  {
    const QImage img = unlock->grab().toImage();
    const QColor bg = img.pixelColor(img.width() / 2, 4), want = ui::ThemeManager::instance().color(u"bb");
    EXPECT_LE(std::abs(bg.red() - want.red()) + std::abs(bg.green() - want.green()) + std::abs(bg.blue() - want.blue()), 12)
        << bg.name().toStdString();
  }
  auto openConfirm = [&] {
    unlock->click();
    return ev->findChild<ui::kit::DangerConfirm*>(QStringLiteral("S21-04-confirm"));
  };
  // cancelUnlock — [취소] · Esc 는 아무것도 보내지 않고 닫는다(기본 버튼 = 취소)
  QPointer<ui::kit::DangerConfirm> c1 = openConfirm();
  ASSERT_NE(c1, nullptr);
  EXPECT_TRUE(c1->cancelButton()->isDefault());
  c1->cancelButton()->click();
  ASSERT_TRUE(waitFor([&] { return c1.isNull(); }));
  QPointer<ui::kit::DangerConfirm> c2 = openConfirm();
  ASSERT_NE(c2, nullptr);
  QTest::keyClick(c2.data(), Qt::Key_Escape);
  ASSERT_TRUE(waitFor([&] { return c2.isNull(); }));
  EXPECT_TRUE(http_.requests("POST", "/api/v1/bookmarks/b3/unlock").isEmpty());
  // doUnlock
  ui::kit::DangerConfirm* dlg = openConfirm();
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

namespace {

json hourFacets() {
  json h = json::array();
  for (int i = 0; i < 24; ++i) h.push_back(i + 1);
  return {{"hour", h}, {"type", {{"motion", 384}, {"intrusion", {{"count", 212}, {"severity", 3}}}}}};
}

}  // namespace

// 와이어프레임 br.pick · clearHour: 막대 = 그 한 시간만(tod_from/to 로 다시 찾음 · 분포 유지), 같은 막대 · 칩 ✕ = 풀기.
TEST_F(EventSearchPageTest, HourBarPickAndClear) {
  http_.route("GET", "/api/v1/events", [this](const FakeHttpServer::Request& r) {
    json body = {{"events", first_}, {"next_cursor", ""}, {"total", 1284}, {"excluded_cameras", 2}};
    if (r.query.hasQueryItem("facets")) body["facets"] = hourFacets();
    return Response::json(200, body);
  });
  todOff();
  searchAndWait();
  EXPECT_EQ(find("S6-07-state")->property("screenState").toString(), QStringLiteral("ready"));
  ASSERT_EQ(page_->hourBars()->counts().size(), 24);
  EXPECT_EQ(find<QLabel>("S6-08-count")->text(), QStringLiteral("1,284건"));
  EXPECT_TRUE(find("S6-08-excluded")->isVisibleTo(ws_.get()));
  EXPECT_EQ(find<QLabel>("S6-08-excluded")->text(), QStringLiteral("권한 밖 2대 제외"));
  EXPECT_EQ(find<QLabel>("S6-05-motion-count")->text(), QStringLiteral("384"));
  EXPECT_TRUE(find<QLabel>("S6-05-intrusion-name")->text().contains(QStringLiteral("◆")));
  EXPECT_FALSE(find("S6-08-hour")->isVisibleTo(ws_.get()));

  // 02시 막대를 누른다(마우스)
  ws_->show();
  HourBars* bars = page_->hourBars();
  ASSERT_TRUE(waitFor([&] { return bars->isVisible() && bars->width() > 100; }));
  QTest::mouseClick(bars, Qt::LeftButton, {}, bars->barRect(2).center());
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == 2 && phase() == "done"; }));
  QUrlQuery q = http_.requests("GET", "/api/v1/events").last().query;
  EXPECT_EQ(q.queryItemValue("tod_from", QUrl::FullyDecoded), QStringLiteral("02:00"));
  EXPECT_EQ(q.queryItemValue("tod_to", QUrl::FullyDecoded), QStringLiteral("03:00"));
  EXPECT_FALSE(q.hasQueryItem("facets"));
  EXPECT_EQ(page_->pickedHour(), 2);
  EXPECT_EQ(bars->selected(), 2);
  EXPECT_EQ(bars->counts().size(), 24);  // 분포는 그대로
  EXPECT_TRUE(find("S6-08-hour")->isVisibleTo(ws_.get()));
  EXPECT_EQ(find<QAbstractButton>("S6-08-hour")->text(), QStringLiteral("02시만 ✕"));
  EXPECT_EQ(find<QLabel>("S6-08-count")->text(), QStringLiteral("3건"));  // 그 시각의 facets 건수

  // 칩 ✕ = 풀기 → 전체 조건으로 다시(facets 포함)
  find<QAbstractButton>("S6-08-hour")->click();
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == 3 && phase() == "done"; }));
  q = http_.requests("GET", "/api/v1/events").last().query;
  EXPECT_FALSE(q.hasQueryItem("tod_from"));
  EXPECT_TRUE(q.hasQueryItem("facets"));
  EXPECT_EQ(page_->pickedHour(), -1);
  EXPECT_FALSE(find("S6-08-hour")->isVisibleTo(ws_.get()));
  // 같은 막대를 두 번 = 풀기
  page_->pickHour(5);
  ASSERT_TRUE(waitFor([&] { return phase() == QLatin1String("done") && page_->pickedHour() == 5; }));
  page_->pickHour(5);
  EXPECT_EQ(page_->pickedHour(), -1);
}

// 와이어프레임 viewThumb · viewList: 같은 결과 · 같은 선택을 카드와 표로.
TEST_F(EventSearchPageTest, ViewToggleKeepsSelection) {
  searchAndWait();
  EXPECT_EQ(page_->view(), EventSearchPage::View::Thumb);
  EXPECT_EQ(page_->cards()->model()->rowCount(), 3);
  page_->table()->selectRow(1);
  find<QAbstractButton>("S6-08-list")->click();
  EXPECT_EQ(page_->view(), EventSearchPage::View::List);
  EXPECT_EQ(find("S6-09")->property("view").toString(), QStringLiteral("list"));
  EXPECT_TRUE(find<QAbstractButton>("S6-08-list")->isChecked());
  EXPECT_EQ(page_->selectedEvents().size(), 1);
  EXPECT_EQ(page_->selectedEvents()[0].id, QStringLiteral("e2"));
  find<QAbstractButton>("S6-08-thumbs")->click();
  EXPECT_EQ(page_->view(), EventSearchPage::View::Thumb);
  EXPECT_EQ(page_->cards()->selectionModel()->currentIndex().row(), 1);
  // 카드를 누르면 그 이벤트가 상세에(r.pick)
  ws_->show();
  const QModelIndex third = page_->cards()->model()->index(2, 0);
  ASSERT_TRUE(waitFor([&] { return page_->cards()->isVisible() && !page_->cards()->visualRect(third).isEmpty(); }));
  const QRect r = page_->cards()->visualRect(third);
  QTest::mouseClick(page_->cards()->viewport(), Qt::LeftButton, {}, r.center());
  EXPECT_TRUE(alarmText().startsWith(QStringLiteral("AL-7")));
}

// 0건(와이어프레임 widenMonth · resetFilter): 원인 + [이번 달로 넓히기](주 버튼) + [필터 초기화] → 초기화하고 다시 찾는다.
TEST_F(EventSearchPageTest, EmptyResetFilterSearchesAgain) {
  first_ = json::array();
  searchAndWait();  // 처음 조건 그대로
  ASSERT_EQ(page_->resultState()->state(), SState::Empty);
  auto* body = page_->resultState()->findChild<QLabel*>(QStringLiteral("stateBody"));
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(body->text(), QStringLiteral("최근 7일 · 카메라 2대 기준"));  // 처음 조건 = 시각대 꺼짐(U-046 결함 4) — 옛: "· 매일 22:00~06:00"
  auto* widen = page_->resultState()->findChild<QPushButton*>(QStringLiteral("stateAction"));
  EXPECT_EQ(widen->property("kind").toString(), QStringLiteral("primary"));
  auto* reset = find<QPushButton>("S6-08-reset");
  ASSERT_TRUE(reset->isVisibleTo(ws_.get()));
  // 조건을 바꾼 뒤 [필터 초기화] → 처음 조건으로 되돌리고 다시 찾는다
  find<QAbstractButton>("S6-02-today")->click();
  todOff();
  find<QCheckBox>("S6-05-tamper")->setChecked(true);
  reset->click();
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == 2 && phase() == "done"; }));
  EXPECT_TRUE(find<QAbstractButton>("S6-02-7d")->isChecked());
  EXPECT_FALSE(find<QAbstractButton>("S6-03-toggle")->isChecked());  // 처음 조건 = 시각대 꺼짐(U-046 결함 4)
  EXPECT_FALSE(find<QCheckBox>("S6-05-tamper")->isChecked());
  const QUrlQuery rq = http_.requests("GET", "/api/v1/events").last().query;
  EXPECT_FALSE(rq.hasQueryItem("tod_from"));
  EXPECT_FALSE(rq.hasQueryItem("dow"));  // 요일은 시각대를 켤 때만
  EXPECT_EQ(rq.queryItemValue("from").toLongLong(), at(QDate(2026, 10, 17), 0, 0));
  // 오류 카드로 바뀌면 [필터 초기화] 는 숨고 행동 버튼은 보조 모양
  http_.route("GET", "/api/v1/events", [](const auto&) { return Response::error(500, "internal", "고장"); });
  searchAndWait();
  EXPECT_FALSE(reset->isVisibleTo(ws_.get()));
  EXPECT_EQ(widen->property("kind").toString(), QStringLiteral("secondary"));
}

// 스냅샷: 서버가 JPEG 를 주면 카드 · 상세에, 404 면 그 구역만 서버 준비 중.
TEST_F(EventSearchPageTest, SnapshotAvailableOrPending) {
  searchAndWait();
  ASSERT_TRUE(waitFor([&] { return find("S6-10-snapshot-state")->property("screenState") == QStringLiteral("server_pending"); }));
  EXPECT_EQ(find("S6-09")->property("snapshotState").toString(), QStringLiteral("server_pending"));
  EXPECT_EQ(http_.requests("GET", "/api/v1/events/e1/snapshot").size(), 1);
  EXPECT_TRUE(http_.requests("GET", "/api/v1/events/e2/snapshot").isEmpty());  // 없는 서버에 결과마다 묻지 않는다
}

TEST_F(EventSearchPageTest, SnapshotLoads) {
  QImage img(32, 18, QImage::Format_RGB32);
  img.fill(Qt::darkGray);
  QByteArray jpeg;
  QBuffer buf(&jpeg);
  buf.open(QIODevice::WriteOnly);
  img.save(&buf, "JPEG");
  http_.route(
      "GET", "/api/v1/events/",
      [jpeg](const FakeHttpServer::Request& r) {
        if (!r.path.endsWith(QLatin1String("/snapshot")) || r.path.contains(QLatin1String("/e2/")))
          return Response::error(404, "not_found", "없음");
        Response res;
        res.headers << qMakePair(QByteArray("Content-Type"), QByteArray("image/jpeg"));
        res.body = jpeg;
        return res;
      },
      true);
  searchAndWait();
  ASSERT_TRUE(waitFor([&] { return page_->hasSnapshot("e1") && page_->hasSnapshot("e3"); }));
  EXPECT_EQ(find("S6-10-snapshot-state")->property("screenState").toString(), QStringLiteral("ready"));
  page_->table()->selectRow(1);  // e2 — 이 이벤트만 스냅샷이 없다
  ASSERT_TRUE(waitFor([&] { return find("S6-10-snapshot-state")->property("screenState") == QStringLiteral("empty"); }));
  EXPECT_FALSE(page_->hasSnapshot("e2"));
}

// 서버 GET /events/{id}/snapshot(apps/nvr-server/src/api/routes_event_get.cpp:43) — 그 이벤트의 스냅샷이 없으면
// 404 not_found + error.details.reason "no_snapshot"(api_server.cpp sendError → dto::errorJson). 라우트는 있고 그 항목만
// 없다는 뜻이다(ui::kit::classifyStatus = Error) — 첫 장이 그렇더라도 그 이벤트만 「스냅샷 없음」, 나머지는 계속 받는다.
TEST_F(EventSearchPageTest, SnapshotMissingMarksOnlyThatEvent) {
  QImage img(32, 18, QImage::Format_RGB32);
  img.fill(Qt::darkGray);
  QByteArray jpeg;
  QBuffer buf(&jpeg);
  buf.open(QIODevice::WriteOnly);
  img.save(&buf, "JPEG");
  http_.route(
      "GET", "/api/v1/events/",
      [jpeg](const FakeHttpServer::Request& r) {
        if (!r.path.endsWith(QLatin1String("/snapshot"))) return Response::error(404, "not_found", "없음");
        if (r.path.contains(QLatin1String("/e1/")))
          return Response::json(404, {{"error",
                                       {{"code", "not_found"},
                                        {"message", "이 이벤트의 스냅샷이 없다"},
                                        {"details", {{"reason", "no_snapshot"}}}}}});
        Response res;
        res.headers << qMakePair(QByteArray("Content-Type"), QByteArray("image/jpeg"));
        res.body = jpeg;
        return res;
      },
      true);
  searchAndWait();  // 맨 위 e1 이 골라져 첫 장으로 묻는다
  ASSERT_TRUE(waitFor([&] { return page_->hasSnapshot("e2") && page_->hasSnapshot("e3"); }));
  EXPECT_EQ(http_.requests("GET", "/api/v1/events/e1/snapshot").size(), 1);
  EXPECT_FALSE(page_->hasSnapshot("e1"));
  EXPECT_EQ(find("S6-09")->property("snapshotState").toString(), QStringLiteral("available"));
  EXPECT_EQ(find("S6-10-snapshot-state")->property("screenState").toString(), QStringLiteral("empty"));  // e1 상세 = 스냅샷 없음
}

// 와이어프레임 pick → memo:false: 메모 창은 다른 이벤트를 고르면 닫히고, 정보 이벤트는 메모 없이 바로 확인.
TEST_F(EventSearchPageTest, MemoClosesOnOtherSelection) {
  searchAndWait();
  page_->table()->selectRow(2);  // e3 — 알람 AL-7
  find<QPushButton>("S6-11-ack")->click();
  EXPECT_TRUE(find("S6-11-memo")->isVisibleTo(ws_.get()));
  EXPECT_FALSE(find("S6-11-ack")->isVisibleTo(ws_.get()));
  EXPECT_TRUE(find("S6-11-memo-ok")->toolTip().contains(QStringLiteral("조치 메모")));
  page_->table()->selectRow(0);
  EXPECT_FALSE(find("S6-11-memo")->isVisibleTo(ws_.get()));
  EXPECT_TRUE(find("S6-11-ack")->isVisibleTo(ws_.get()));
  // 취소(closeMemo)
  page_->table()->selectRow(2);
  find<QPushButton>("S6-11-ack")->click();
  find<QPushButton>("S6-11-memo-cancel")->click();
  EXPECT_FALSE(find("S6-11-memo")->isVisibleTo(ws_.get()));
}

// 북마크 아이콘 버튼 · B 키 → bookmark.add.
TEST_F(EventSearchPageTest, BookmarkIconAndKey) {
  searchAndWait();
  QSignalSpy intents(page_, &EventSearchPage::intentRequested);
  auto* b = find<QToolButton>("S6-11-bookmark");
  EXPECT_EQ(b->accessibleName(), QStringLiteral("북마크"));
  EXPECT_EQ(b->toolTip(), QStringLiteral("북마크 (B)"));
  EXPECT_FALSE(b->icon().isNull());
  b->click();
  ASSERT_EQ(intents.size(), 1);
  EXPECT_EQ(intents[0][0].toString(), QStringLiteral("bookmark.add"));
  EXPECT_EQ(intents[0][1].toMap().value("camera").toString(), QStringLiteral("a"));
}

// 503(서버 전환 중) → 직전 결과를 흐리게 두고 '서버 전환 중' 띠.
TEST_F(EventSearchPageTest, FailoverShowsSwitching) {
  searchAndWait();
  http_.route("GET", "/api/v1/events", [](const auto&) { return Response::error(503, "not_active", "대기 노드"); });
  searchAndWait();
  EXPECT_EQ(page_->resultState()->state(), SState::Error);
  auto* text = page_->resultState()->findChild<QLabel*>(QStringLiteral("stateBannerText"));
  ASSERT_NE(text, nullptr);
  EXPECT_EQ(text->text(), QStringLiteral("서버 전환 중 — 전환되면 다시 검색합니다"));
  EXPECT_EQ(page_->table()->model()->rowCount(), 3);
}

namespace {

json savedLayout() {
  return {{"version", 3},
          {"saved_filters",
           json::array({{{"id", "night"},
                         {"name", "야간 주차장 침입"},
                         {"period", "7d"},
                         {"tod_from", "22:00"},
                         {"tod_to", "06:00"},
                         {"dow", "1-5"},
                         {"cameras", json::array({"b"})},
                         {"types", json::array({"intrusion"})}},
                        {{"id", "unack"}, {"name", "미확인 전체"}, {"shared", true}, {"period", "today"}, {"acked", "unacked"}},
                        {{"id", "fail"},
                         {"name", "연결 끊김 · 녹화 실패"},
                         {"period", "month"},
                         {"types", json::array({"camera.offline", "recording.failed"})}}})}};
}

}  // namespace

// 와이어프레임 sv.pick: 저장한 필터 칩(계정 레이아웃 saved_filters) — 누르면 그 조건으로 채우고 바로 찾는다.
// 손으로 조건을 바꾸거나 [필터 초기화]를 누르면 칩 선택이 풀린다.
TEST_F(EventSearchPageTest, SavedFilterChipSearches) {
  http_.route("GET", "/api/v1/me/layout", [](const auto&) { return Response::json(200, savedLayout()); });
  page_->refreshCameras();
  ASSERT_TRUE(waitFor([&] { return page_->savedFilters().size() == 3; }));
  EXPECT_EQ(find("S6-01-state")->property("screenState").toString(), QStringLiteral("ready"));
  EXPECT_FALSE(find("S6-01-state")->isVisibleTo(ws_.get()));
  // 저장(PUT)은 계정 레이아웃 동기화 경로가 생기기 전까지 비활성 + 이유
  EXPECT_FALSE(find("S6-06-save")->isEnabled());
  EXPECT_FALSE(find("S6-06-save")->toolTip().isEmpty());
  auto* night = find<QAbstractButton>("S6-01-night");
  auto* unack = find<QAbstractButton>("S6-01-unack");
  auto* fail = find<QAbstractButton>("S6-01-fail");
  ASSERT_TRUE(night && unack && fail);
  EXPECT_EQ(night->text(), QStringLiteral("야간 주차장 침입"));
  EXPECT_TRUE(unack->toolTip().contains(QStringLiteral("공유")));

  unack->click();
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == 1 && phase() == "done"; }));
  EXPECT_EQ(page_->pickedSaved(), QStringLiteral("unack"));
  EXPECT_TRUE(unack->isChecked());
  EXPECT_FALSE(night->isChecked());
  QUrlQuery q = http_.requests("GET", "/api/v1/events").last().query;
  EXPECT_EQ(q.queryItemValue("acked"), QStringLiteral("false"));
  EXPECT_EQ(q.queryItemValue("from").toLongLong(), at(kToday, 0, 0));
  EXPECT_FALSE(q.hasQueryItem("tod_from"));
  EXPECT_FALSE(q.hasQueryItem("types"));  // 유형이 없는 필터 = 전체 유형

  night->click();
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == 2 && phase() == "done"; }));
  EXPECT_TRUE(night->isChecked());
  EXPECT_FALSE(unack->isChecked());
  q = http_.requests("GET", "/api/v1/events").last().query;
  EXPECT_EQ(q.queryItemValue("cameras"), QStringLiteral("b"));
  EXPECT_EQ(q.queryItemValue("types"), QStringLiteral("intrusion"));
  EXPECT_EQ(q.queryItemValue("tod_from", QUrl::FullyDecoded), QStringLiteral("22:00"));
  EXPECT_EQ(q.queryItemValue("dow", QUrl::FullyDecoded), QStringLiteral("1-5"));
  EXPECT_FALSE(q.hasQueryItem("acked"));
  EXPECT_EQ(camera(1)->checkState(0), Qt::Checked);

  // 묶음 줄(연결 끊김 · 녹화 실패)은 두 유형이 다 있으면 켠다
  fail->click();
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == 3 && phase() == "done"; }));
  EXPECT_TRUE(find<QCheckBox>("S6-05-system")->isChecked());
  EXPECT_FALSE(find<QCheckBox>("S6-05-intrusion")->isChecked());
  EXPECT_TRUE(find<QAbstractButton>("S6-02-month")->isChecked());
  q = http_.requests("GET", "/api/v1/events").last().query;
  EXPECT_EQ(q.queryItemValue("types", QUrl::FullyDecoded), QStringLiteral("camera.offline,recording.failed"));

  // 손으로 바꾸면 칩이 풀린다
  find<QCheckBox>("S6-05-io")->setChecked(true);
  EXPECT_TRUE(page_->pickedSaved().isEmpty());
  EXPECT_FALSE(fail->isChecked());
  // 와이어프레임 resetFilter = search({ saved: 'night', period: '7d', tod: true }) — 처음 상태(첫 저장한 필터)로 되돌린다
  fail->click();
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == 4 && phase() == "done"; }));
  find<QAbstractButton>("S6-02-today")->click();
  page_->resetFilter();
  EXPECT_EQ(page_->pickedSaved(), QStringLiteral("night"));
  EXPECT_TRUE(night->isChecked());
  EXPECT_FALSE(fail->isChecked());
  EXPECT_TRUE(find<QAbstractButton>("S6-02-7d")->isChecked());
  EXPECT_TRUE(find<QAbstractButton>("S6-03-toggle")->isChecked());
  EXPECT_EQ(page_->query().cameras, QStringList{QStringLiteral("b")});
  EXPECT_EQ(page_->query().types, QStringList{QStringLiteral("intrusion")});
  // 0건 카드의 [필터 초기화] 도 같은 전환 + 다시 검색
  first_ = json::array();
  find<QAbstractButton>("S6-02-today")->click();
  EXPECT_TRUE(page_->pickedSaved().isEmpty());
  searchAndWait();
  auto* reset = find<QPushButton>("S6-08-reset");
  ASSERT_TRUE(reset->isVisibleTo(ws_.get()));
  const auto before = http_.requests("GET", "/api/v1/events").size();
  reset->click();
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/events").size() == before + 1 && phase() == "done"; }));
  EXPECT_EQ(page_->pickedSaved(), QStringLiteral("night"));
  EXPECT_EQ(http_.requests("GET", "/api/v1/events").last().query.queryItemValue("cameras"), QStringLiteral("b"));
}

// 로그아웃(직무 분리) — 앞 사용자의 결과 · 선택 · 상세 · 저장한 필터 칩 · 카메라 트리가 다음 사용자에게 남지 않는다.
TEST_F(EventSearchPageTest, SignedOutClearsPreviousUser) {
  http_.route("GET", "/api/v1/me/layout", [](const auto&) { return Response::json(200, savedLayout()); });
  page_->refreshCameras();
  ASSERT_TRUE(waitFor([&] { return page_->savedFilters().size() == 3; }));
  todOff();
  searchAndWait();
  ASSERT_EQ(page_->table()->model()->rowCount(), 3);
  ASSERT_EQ(find<QLabel>("S6-10-camera")->text(), QStringLiteral("정문"));  // 첫 줄이 골라져 상세가 보인다

  page_->signedOut();
  EXPECT_EQ(page_->table()->model()->rowCount(), 0);
  EXPECT_EQ(page_->cards()->model()->rowCount(), 0);
  EXPECT_TRUE(page_->events().isEmpty());
  EXPECT_TRUE(page_->nextCursor().isEmpty());
  EXPECT_TRUE(page_->selectedEvents().isEmpty());
  EXPECT_EQ(phase(), QStringLiteral("idle"));
  EXPECT_EQ(page_->resultState()->state(), SState::Empty);
  EXPECT_FALSE(find("S6-10-empty")->isHidden());  // 상세 = "결과에서 이벤트를 고르세요"
  EXPECT_TRUE(page_->savedFilters().isEmpty());
  EXPECT_TRUE(page_->pickedSaved().isEmpty());
  for (const char* id : {"S6-01-night", "S6-01-unack", "S6-01-fail"}) EXPECT_EQ(find(QString::fromLatin1(id)), nullptr) << id;
  EXPECT_EQ(page_->cameraTree()->topLevelItemCount(), 0);
  EXPECT_FALSE(page_->hasSnapshot(QStringLiteral("e1")));
  // 앞 결과의 카메라 이름 · 이벤트 글이 어느 라벨 · 속성에도 없다
  for (QLabel* l : page_->findChildren<QLabel*>())
    for (const char* old : {"정문", "로비", "AL-7", "ingest", "14:00:00"}) {
      EXPECT_FALSE(l->text().contains(QString::fromUtf8(old))) << l->objectName().toStdString() << " " << old;
      EXPECT_FALSE(l->property("plainText").toString().contains(QString::fromUtf8(old))) << old;
    }
}

// S6-06 [필터 저장]: 공용 계정 레이아웃 모델로 저장한다 — 화면이 따로 PUT 하지 않고(판 번호 · 다른 저장과 엇갈리지 않게),
// 모델이 saved_filters 를 들고 있으면 칩이 바로 바뀐다. 모델이 없으면 전처럼 비활성.
TEST_F(EventSearchPageTest, SaveFilterGoesThroughLayoutModel) {
  layout::LayoutModel model;
  layout::Layout l = layout::fromJson(savedLayout());
  model.replace(l);
  EventSearchPage::Deps s;
  s.rest = &rest_;
  s.zone = kSeoul;
  s.now = [] { return kNow; };
  s.model = &model;
  QString name = QStringLiteral("정문 미확인");
  s.ask_name = [&] { return name; };
  EvidencePage::Deps e;
  e.rest = &rest_;
  EventsWorkspace ws(s, e);
  ws.resize(1440, 860);
  EventSearchPage* page = ws.search();
  page->refreshCameras();
  ASSERT_TRUE(waitFor([&] { return page->savedFilters().size() == 3; }));
  auto* save = ws.findChild<QPushButton*>(QStringLiteral("S6-06-save"));
  ASSERT_NE(save, nullptr);
  EXPECT_TRUE(save->isEnabled());
  // 조건: 오늘 · 미확인만 · 카메라 b
  ws.findChild<QAbstractButton*>(QStringLiteral("S6-02-today"))->click();
  const auto puts = http_.requests("PUT", "/api/v1/me/layout").size();
  save->click();
  ASSERT_EQ(model.savedFilters().size(), 4u);
  const json added = model.savedFilters().back();
  EXPECT_EQ(added.value("name", ""), "정문 미확인");
  EXPECT_EQ(added.value("period", ""), "today");
  EXPECT_FALSE(added.value("id", "").empty());
  EXPECT_EQ(http_.requests("PUT", "/api/v1/me/layout").size(), puts);  // 화면은 직접 올리지 않는다
  ASSERT_TRUE(waitFor([&] { return page->savedFilters().size() == 4; }));
  EXPECT_NE(ws.findChild<QAbstractButton*>(QStringLiteral("S6-01-") + QString::fromStdString(added.value("id", ""))), nullptr);
  // 이름을 비우면(취소) 저장하지 않는다
  name.clear();
  save->click();
  EXPECT_EQ(model.savedFilters().size(), 4u);
}

// 저장한 필터가 빈 배열이면 "저장한 필터가 없습니다"(서버 준비 중이 아니다).
TEST_F(EventSearchPageTest, SavedFiltersEmpty) {
  http_.route("GET", "/api/v1/me/layout",
              [](const auto&) { return Response::json(200, {{"version", 1}, {"saved_filters", json::array()}}); });
  page_->refreshCameras();
  ASSERT_TRUE(waitFor([&] { return find("S6-01-state")->property("screenState").toString() == QLatin1String("empty"); }));
  EXPECT_EQ(find<QLabel>("S6-01-state")->text(), QStringLiteral("저장한 필터가 없습니다"));
}

// 새 사용자의 GET /me/layout 은 {"version":0} 뿐이다(apps/nvr-server/src/api/routes_auth.cpp:184-187 — 저장한 레이아웃이 없으면
// json{{"version", 0}}). saved_filters 칸이 없다 = 아직 저장한 필터가 없다(서버 준비 중이 아니다) — 첫 필터를 저장할 수 있어야 한다.
TEST_F(EventSearchPageTest, SavedFiltersMissingKeyAllowsFirstSave) {
  http_.route("GET", "/api/v1/me/layout", [](const auto&) { return Response::json(200, {{"version", 0}}); });
  page_->refreshCameras();
  ASSERT_TRUE(waitFor([&] { return find("S6-01-state")->property("screenState").toString() == QLatin1String("empty"); }));
  EXPECT_EQ(find<QLabel>("S6-01-state")->text(), QStringLiteral("저장한 필터가 없습니다"));

  // 공용 계정 레이아웃 모델이 같은 응답({"version":0})을 들고 있을 때 — [필터 저장] 이 되고 첫 필터가 모델에 들어간다
  layout::LayoutModel model;
  model.replace(layout::fromJson(json{{"version", 0}}));
  EventSearchPage::Deps s;
  s.rest = &rest_;
  s.zone = kSeoul;
  s.now = [] { return kNow; };
  s.model = &model;
  s.ask_name = [] { return QStringLiteral("첫 필터"); };
  EvidencePage::Deps e;
  e.rest = &rest_;
  EventsWorkspace ws(s, e);
  ws.resize(1440, 860);
  EventSearchPage* page = ws.search();
  page->refreshCameras();
  auto* save = ws.findChild<QPushButton*>(QStringLiteral("S6-06-save"));
  ASSERT_NE(save, nullptr);
  ASSERT_TRUE(waitFor([&] { return save->isEnabled(); }));
  EXPECT_EQ(save->property("screenState").toString(), QStringLiteral("ready"));
  EXPECT_EQ(ws.findChild<QWidget*>(QStringLiteral("S6-01-state"))->property("screenState").toString(), QStringLiteral("empty"));
  save->click();
  ASSERT_EQ(model.savedFilters().size(), 1u);
  EXPECT_EQ(model.savedFilters()[0].value("name", ""), "첫 필터");
  ASSERT_TRUE(waitFor([&] { return page->savedFilters().size() == 1; }));
}

// S6-04 지역 트리(GET /regions): 하위 일부만 고르면 상위에 "일부", 다 고르면 카메라 수. 카메라 없는 지역은 뺀다.
// 상세의 카메라 칸 = 이름 · 지역 경로.
TEST_F(EventSearchPageTest, RegionTreeMarksPartial) {
  http_.route("GET", "/api/v1/regions", [](const auto&) {
    return Response::json(200, json::array({{{"id", "main"}, {"name", "본관"}},
                                            {{"id", "gate"}, {"name", "정문"}, {"parent_id", "main"}},
                                            {{"id", "lobby"}, {"name", "로비"}, {"parent_id", "main"}},
                                            {{"id", "void"}, {"name", "빈 지역"}}}));
  });
  http_.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::json(200, json::array({{{"id", "a"}, {"name", "정문 PTZ"}, {"region_id", "gate"}},
                                            {{"id", "b"}, {"name", "로비 Dome"}, {"region_id", "lobby"}},
                                            {{"id", "c"}, {"name", "현관 Bullet"}, {"region_id", "lobby"}}}));
  });
  page_->refreshCameras();
  QTreeWidget* tree = page_->cameraTree();
  ASSERT_TRUE(waitFor([&] {
    return tree->topLevelItemCount() == 1 && tree->topLevelItem(0)->childCount() == 2 &&
           tree->topLevelItem(0)->child(1)->childCount() == 2;
  }));
  QTreeWidgetItem* main = tree->topLevelItem(0);
  QTreeWidgetItem* gate = main->child(0);
  QTreeWidgetItem* lobby = main->child(1);
  EXPECT_EQ(main->text(0), QStringLiteral("본관"));
  EXPECT_TRUE(main->isExpanded());    // 하위 지역이 있으면 편다
  EXPECT_FALSE(lobby->isExpanded());  // 카메라만 있으면 접는다
  // 높이 = 보이는 줄(본관 · 정문 · 로비)만큼 — 줄 아래에 빈 띠가 남지 않는다
  EXPECT_EQ(tree->height(), 3 * tree->sizeHintForRow(0) + 2 * tree->frameWidth());
  tree->expandItem(lobby);  // 두 번 누르기 · → 로 펴면 늘어난다
  EXPECT_EQ(tree->height(), 5 * tree->sizeHintForRow(0) + 2 * tree->frameWidth());
  tree->collapseItem(lobby);
  EXPECT_EQ(find<QLabel>("S6-04-count")->text(), QStringLiteral("3대"));

  lobby->child(0)->setCheckState(0, Qt::Checked);
  EXPECT_EQ(lobby->checkState(0), Qt::PartiallyChecked);
  EXPECT_EQ(lobby->text(1), QStringLiteral("일부"));
  EXPECT_EQ(main->text(1), QStringLiteral("일부"));
  EXPECT_TRUE(gate->text(1).isEmpty());
  EXPECT_EQ(find<QLabel>("S6-04-count")->text(), QStringLiteral("1 / 3대"));
  lobby->child(1)->setCheckState(0, Qt::Checked);
  EXPECT_EQ(lobby->text(1), QStringLiteral("2"));
  EXPECT_EQ(main->text(1), QStringLiteral("일부"));
  EXPECT_EQ(page_->query().cameras, (QStringList{QStringLiteral("b"), QStringLiteral("c")}));
  // 상위를 고르면 아래가 모두
  main->setCheckState(0, Qt::Checked);
  EXPECT_EQ(main->text(1), QStringLiteral("3"));
  EXPECT_EQ(page_->query().cameras.size(), 3);
  EXPECT_EQ(find<QLabel>("S6-04-count")->text(), QStringLiteral("3대"));

  searchAndWait();
  EXPECT_EQ(find<QLabel>("S6-10-camera")->text(), QStringLiteral("정문 PTZ · 본관 › 정문"));
  EXPECT_EQ(page_->table()->model()->index(0, 2).data().toString(), QStringLiteral("정문 PTZ · 정문"));
}

// 알람 칸(S6-10): 처리 담당이 나면 "처리 중(나)", 남이면 그 이름, 끝났으면 "처리 완료".
TEST_F(EventSearchPageTest, AlarmHandlerText) {
  first_[0]["data"] = {{"alarm_id", "AL-1"}, {"alarm_owner", "u1"}, {"alarm_state", "claimed"}};
  first_[1]["data"] = {{"alarm_id", "AL-2"}, {"alarm_owner", "김관제"}};
  first_[2]["data"] = {{"alarm_id", "AL-3"}, {"alarm_state", "resolved"}};
  searchAndWait();
  EXPECT_EQ(alarmText(), QStringLiteral("AL-1 · 처리 중(나)"));
  page_->table()->selectRow(1);
  EXPECT_EQ(alarmText(), QStringLiteral("AL-2 · 처리 중(김관제)"));
  page_->table()->selectRow(2);
  EXPECT_EQ(alarmText(), QStringLiteral("AL-3 · 처리 완료"));
}

// CSV(S6-08): 서버 GET /api/v1/events(apps/nvr-server/src/playback/routes.cpp:155-196)는 JSON 만 준다 — limit 1~1000(밖이면
// 400) · format 인자 없음 · 이어 받기는 cursor(응답 {"events":[…],"next_cursor":"…"}, 끝이면 ""). 클라이언트가 limit 1000 씩
// next_cursor 가 빌 때까지 받아 CSV 를 직접 쓴다. 서버가 주지 않으면(404) 비활성 + 서버 준비 중.
TEST_F(EventSearchPageTest, CsvExportPagesJsonAndWritesCsv) {
  find<QAbstractButton>("S6-03-toggle")->click();  // 시각대 켬 — CSV 가 지금 조건(tod_from)을 그대로 싣는지 본다
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  csv_file_ = dir.filePath(QStringLiteral("events.csv"));
  searchAndWait();
  auto* csv = find<QPushButton>("S6-08-csv");
  ASSERT_TRUE(csv->isEnabled());

  // 2500건 = 1000 · 1000 · 500 세 묶음. 서버처럼 limit 이 1~1000 밖이면 400 bad_request.
  static constexpr int kTotal = 2500;
  http_.route("GET", "/api/v1/events", [](const FakeHttpServer::Request& r) {
    bool ok = false;
    const int limit = r.query.queryItemValue("limit").toInt(&ok);
    if (!ok || limit < 1 || limit > 1000)
      return Response::error(400, "bad_request", "from · to · limit(1~1000) · tz_offset_min 이 틀렸다");
    const QString cursor = r.query.queryItemValue("cursor");
    const int from = cursor.isEmpty() ? 0 : cursor.mid(1).toInt();
    const int to = std::min(kTotal, from + limit);
    json list = json::array();
    for (int i = from; i < to; ++i) {
      const std::string id = "c" + std::to_string(i);
      list.push_back(event(id.c_str(), i % 2 ? "b" : "a", at(kToday, 14, 0) + i * kSec));
    }
    return Response::json(200, {{"events", list}, {"next_cursor", to < kTotal ? "p" + std::to_string(to) : ""}});
  });
  http_.clearRequests();
  QSignalSpy notices(page_, &EventSearchPage::notice);
  csv->click();
  ASSERT_TRUE(waitFor([&] { return notices.size() == 1; }, 10000));
  EXPECT_TRUE(notices[0][0].toString().startsWith(QStringLiteral("CSV 를 저장했습니다"))) << notices[0][0].toString().toStdString();
  EXPECT_TRUE(notices[0][0].toString().contains(QStringLiteral("(2500줄)")));

  const auto reqs = http_.requests("GET", "/api/v1/events");
  ASSERT_EQ(reqs.size(), 3);
  QStringList cursors;
  for (const auto& r : reqs) {
    const int limit = r.query.queryItemValue("limit").toInt();
    EXPECT_GE(limit, 1);
    EXPECT_LE(limit, 1000);
    EXPECT_FALSE(r.query.hasQueryItem("format"));
    EXPECT_FALSE(r.query.hasQueryItem("facets"));
    EXPECT_EQ(r.query.queryItemValue("tod_from", QUrl::FullyDecoded), QStringLiteral("22:00"));  // 지금 조건 그대로
    cursors << r.query.queryItemValue("cursor");
  }
  EXPECT_EQ(cursors, (QStringList{QString(), QStringLiteral("p1000"), QStringLiteral("p2000")}));

  QFile f(csv_file_);
  ASSERT_TRUE(f.open(QIODevice::ReadOnly));
  QByteArray data = f.readAll();
  ASSERT_TRUE(data.startsWith("\xEF\xBB\xBF"));
  const QStringList lines = QString::fromUtf8(data.mid(3)).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  ASSERT_EQ(lines.size(), kTotal + 1);  // 머리 + 전부
  EXPECT_TRUE(lines[0].startsWith(QStringLiteral("id,시각,")));
  QSet<QString> ids;
  for (int i = 1; i < lines.size(); ++i) ids.insert(lines[i].section(QLatin1Char(','), 0, 0));
  EXPECT_EQ(ids.size(), kTotal);
  for (int i : {0, 999, 1000, 1999, 2000, 2499}) EXPECT_TRUE(ids.contains(QStringLiteral("c%1").arg(i))) << i;
  EXPECT_EQ(lines[1], QStringLiteral("c0,2026-10-23 14:00:00,2026-10-23 14:00:00,모션 감지,motion,1,정문,a,,,"));

  // 서버가 /events 를 주지 않으면(404, details 없음) 서버 준비 중 · 비활성
  http_.route("GET", "/api/v1/events", [](const auto&) { return Response::error(404, "not_found", "없음"); });
  csv->click();
  ASSERT_TRUE(waitFor([&] { return notices.size() == 2; }));
  EXPECT_TRUE(notices[1][0].toString().startsWith(QStringLiteral("서버 준비 중")));
  EXPECT_FALSE(csv->isEnabled());
  EXPECT_TRUE(csv->toolTip().startsWith(QStringLiteral("서버 준비 중")));
  EXPECT_EQ(csv->property("screenState").toString(), QStringLiteral("server_pending"));
}

// CSV 주입(t183 MINOR · 총괄 보안): 칸이 = + - @ 또는 탭 · CR 로 시작하면 엑셀이 수식으로 실행한다 — 앞에 ' 를 붙여 글자로
// 둔다(OWASP CSV Injection). 쉼표 · 따옴표가 같이 있으면 ' 를 붙인 뒤 따옴표 이스케이프. 보통 값은 그대로.
TEST_F(EventSearchPageTest, CsvExportNeutralizesFormulaCells) {
  QTemporaryDir dir;
  ASSERT_TRUE(dir.isValid());
  csv_file_ = dir.filePath(QStringLiteral("events.csv"));
  searchAndWait();
  const std::vector<std::string> who{"=1+1", "+SUM(A1)", "-2+3", "@cmd", "\tx", "\rx", "=a,\"b", "kim"};
  http_.route("GET", "/api/v1/events", [&who](const FakeHttpServer::Request&) {
    json list = json::array();
    for (size_t i = 0; i < who.size(); ++i) {
      json e = event(("f" + std::to_string(i)).c_str(), "a", at(kToday, 14, 0) + static_cast<qint64>(i) * kSec, 1, true);
      e["acked_by"] = who[i];
      list.push_back(e);
    }
    return Response::json(200, {{"events", list}, {"next_cursor", ""}});
  });
  QSignalSpy notices(page_, &EventSearchPage::notice);
  find<QPushButton>("S6-08-csv")->click();
  ASSERT_TRUE(waitFor([&] { return notices.size() == 1; }, 10000));
  QFile f(csv_file_);
  ASSERT_TRUE(f.open(QIODevice::ReadOnly));
  const QString text = QString::fromUtf8(f.readAll().mid(3));
  for (const char* want : {",'=1+1,", ",'+SUM(A1),", ",'-2+3,", ",'@cmd,", ",'\tx,", ",\"'\rx\",", ",\"'=a,\"\"b\",", ",kim,"})
    EXPECT_TRUE(text.contains(QString::fromUtf8(want))) << want;
  for (const char* bad : {",=1+1,", ",+SUM(A1),", ",-2+3,", ",@cmd,"}) EXPECT_FALSE(text.contains(QString::fromUtf8(bad))) << bad;
}

namespace {

json evidenceList(qint64 now) {
  const qint64 day = 86400LL * kSec;
  return {{"bookmarks",
           json::array({{{"id", "b1"}, {"camera", "a"}, {"at_us", now - day}, {"name", "만료 잠금"}, {"locked", true},
                         {"lock_until_us", now - day}},
                        {{"id", "b2"},
                         {"camera", "b"},
                         {"at_us", now - 2 * day},
                         {"name", "열람"},
                         {"locked", true},
                         {"lock_until_us", now + 30 * day},
                         {"request_id", "12"},
                         {"request_step", "provide"},
                         {"request_export", "SR-12"},
                         {"request_due_us", now + 2 * day},
                         {"links", "열람 요구 #12 · 반출 SR-12"}},
                        {{"id", "b3"}, {"camera", "a"}, {"at_us", now}, {"name", "반출 대기"}, {"locked", true},
                         {"lock_until_us", now + 90 * day}, {"pending_export", "EX-9"}},
                        {{"id", "b4"}, {"camera", "a"}, {"at_us", now}, {"name", "북마크만"}}})},
          {"locked_bytes", 412'000'000'000LL},
          {"volume_percent", 1.1}};
}

}  // namespace

// S21 핸들러: 거름(기한 지남) · 합계 · 열람 요구 단계(지금 단계만) · 제공 · 종결 · 결재 대기 반출 막힘 · 접수 열고 닫기 · 증거 잠금.
TEST_F(EventSearchPageTest, EvidenceHandlers) {
  http_.route("GET", "/api/v1/bookmarks", [](const auto&) { return Response::json(200, evidenceList(kNow)); });
  http_.route("POST", "/api/v1/exports/SR-12/close", [](const auto&) { return Response::json(200, {{"ok", true}}); });
  http_.route("POST", "/api/v1/bookmarks/b4/lock", [](const auto&) { return Response::json(200, {{"ok", true}}); });
  EvidencePage* ev = ws_->evidence();
  ws_->showTab(EventsWorkspace::Tab::Evidence);
  ASSERT_TRUE(waitFor([&] { return ev->state()->state() == SState::Ready; }));
  EXPECT_EQ(find<QLabel>("S21-01-total")->text(), QStringLiteral("잠긴 구간 <b>412 GB</b> · 볼륨 1.1%"));
  find<QAbstractButton>("S21-01-filter-expired")->click();
  ASSERT_EQ(ev->visible().size(), 1);
  EXPECT_EQ(ev->visible()[0].id, QStringLiteral("b1"));
  EXPECT_TRUE(ev->table()->model()->index(0, 3).data().toString().endsWith(QStringLiteral("만료")));
  find<QLineEdit>("S21-01-search")->setText(QStringLiteral("없는 제목"));
  EXPECT_TRUE(find("S21-01-empty")->isVisibleTo(ws_.get()));
  find<QLineEdit>("S21-01-search")->clear();

  ev->setFilter(BookmarkFilter::Request);
  ASSERT_EQ(ev->visible().size(), 1);
  EXPECT_EQ(find<QLabel>("S21-02-link")->text(), QStringLiteral("열람 요구 #12 · 반출 SR-12"));
  EXPECT_EQ(find<QLabel>("S21-05-step-approval")->property("step").toString(), QStringLiteral("done"));
  EXPECT_EQ(find<QLabel>("S21-05-step-provide")->property("step").toString(), QStringLiteral("cur"));
  EXPECT_TRUE(find<QLabel>("S21-05-due")->property("soon").toBool());
  EXPECT_TRUE(find<QLabel>("S21-05-due")->text().startsWith(QStringLiteral("▲ 기한")));
  ASSERT_TRUE(find("S21-05-close")->isEnabled());
  QSignalSpy notices(ev, &EvidencePage::notice);
  find<QPushButton>("S21-05-close")->click();
  ASSERT_TRUE(waitFor([&] { return http_.requests("POST", "/api/v1/exports/SR-12/close").size() == 1; }));
  ASSERT_TRUE(waitFor([&] { return notices.size() == 1; }));
  EXPECT_EQ(notices[0][0].toString(), QStringLiteral("열람 요구 #12 을 제공 · 종결했습니다"));

  // 결재 대기 반출 → 해제 막힘
  ev->setFilter(BookmarkFilter::All);
  for (int i = 0; i < ev->visible().size(); ++i)
    if (ev->visible()[i].id == QLatin1String("b3")) ev->selectRow(i);
  EXPECT_FALSE(find("S21-04-unlock")->isVisibleTo(ws_.get()));
  EXPECT_EQ(find<QLabel>("S21-04-blocked")->text(), QStringLiteral("⊘ 결재 대기 반출 EX-9 이 걸려 있어 해제할 수 없습니다"));
  EXPECT_EQ(ev->askUnlock(), nullptr);

  // 북마크만 → [증거 잠금](lockNow), 잠금 해제 줄 없음
  for (int i = 0; i < ev->visible().size(); ++i)
    if (ev->visible()[i].id == QLatin1String("b4")) ev->selectRow(i);
  EXPECT_TRUE(find("S21-02-lock")->isVisibleTo(ws_.get()));
  EXPECT_FALSE(find("S21-02-extend")->isVisibleTo(ws_.get()));
  EXPECT_FALSE(find("S21-04")->isVisibleTo(ws_.get()));
  find<QPushButton>("S21-02-lock")->click();
  ASSERT_TRUE(waitFor([&] { return http_.requests("POST", "/api/v1/bookmarks/b4/lock").size() == 1; }));
  EXPECT_GT(http_.requests("POST", "/api/v1/bookmarks/b4/lock")[0].json().value("lock_until_us", qint64{0}), kNow);
  // "증거 잠금 — …" 뒤 목록을 다시 받는다
  ASSERT_TRUE(waitFor([&] { return notices.size() == 2 && ev->state()->state() == SState::Ready; }));

  // 열람 요구 접수(openIntake · closeIntake)
  ASSERT_TRUE(find("S21-05-intake")->isEnabled());
  find<QPushButton>("S21-05-intake")->click();
  EXPECT_TRUE(find("S21-05-form")->isVisibleTo(ws_.get()));
  EXPECT_EQ(find<QLabel>("S21-05-due-date")->text(), QStringLiteral("2026-11-02"));
  EXPECT_FALSE(find("S21-05-submit")->isEnabled());
  find<QPushButton>("S21-05-cancel")->click();
  EXPECT_FALSE(find("S21-05-form")->isVisibleTo(ws_.get()));

  // [접수] — 저장 실패(500)면 칸을 닫지 않고 적은 것을 남긴다(변경 유지 + 다시 시도 · 버리기)
  http_.route("POST", "/api/v1/subject-requests", [](const auto&) { return Response::error(500, "internal", "고장"); });
  find<QPushButton>("S21-05-intake")->click();
  find<QLineEdit>("S21-05-who")->setText(QStringLiteral("홍길동 010-0000-0000"));
  find<QLineEdit>("S21-05-what")->setText(QStringLiteral("10-22 14시경 로비 출입"));
  auto* submit = find<QPushButton>("S21-05-submit");
  ASSERT_TRUE(submit->isEnabled());
  const auto n0 = notices.size();
  submit->click();
  EXPECT_FALSE(submit->isEnabled());  // 보내는 중
  ASSERT_TRUE(waitFor([&] { return notices.size() == n0 + 1; }));
  EXPECT_TRUE(notices.last()[0].toString().endsWith(QStringLiteral("다시 시도")));
  EXPECT_TRUE(find("S21-05-form")->isVisibleTo(ws_.get()));
  EXPECT_EQ(find<QLineEdit>("S21-05-who")->text(), QStringLiteral("홍길동 010-0000-0000"));
  EXPECT_TRUE(submit->isEnabled());
  // [열람 요구 접수]를 다시 눌러도 적은 것이 지워지지 않는다
  find<QPushButton>("S21-05-intake")->click();
  EXPECT_EQ(find<QLineEdit>("S21-05-what")->text(), QStringLiteral("10-22 14시경 로비 출입"));
  // 다시 시도 → 성공: POST /subject-requests(기한 = 접수일 + 10일) 뒤 칸이 닫히고 비워진다
  http_.route("POST", "/api/v1/subject-requests", [](const auto&) { return Response::json(201, {{"id", "13"}}); });
  submit->click();
  ASSERT_TRUE(waitFor([&] { return notices.size() == n0 + 2; }));
  EXPECT_EQ(notices.last()[0].toString(), QStringLiteral("열람 요구를 접수했습니다 — 기한 2026-11-02"));
  const auto reqs = http_.requests("POST", "/api/v1/subject-requests");
  ASSERT_EQ(reqs.size(), 2);
  const json body = reqs.last().json();
  EXPECT_EQ(body["requester"], "홍길동 010-0000-0000");
  EXPECT_EQ(body["received"], "2026-10-23");
  EXPECT_EQ(body["due"], "2026-11-02");
  EXPECT_EQ(body["detail"], "10-22 14시경 로비 출입");
  EXPECT_FALSE(find("S21-05-form")->isVisibleTo(ws_.get()));
  EXPECT_TRUE(find<QLineEdit>("S21-05-who")->text().isEmpty());
}

// [기한 연장](S21-02) — 잠긴 항목의 기한을 6개월 늘린다(POST /bookmarks/{id}/lock {lock_until_us = 기한 + 6개월}).
TEST_F(EventSearchPageTest, EvidenceExtendLock) {
  http_.route("GET", "/api/v1/bookmarks", [](const auto&) { return Response::json(200, evidenceList(kNow)); });
  http_.route("POST", "/api/v1/bookmarks/b3/lock", [](const auto&) { return Response::json(200, {{"ok", true}}); });
  EvidencePage* ev = ws_->evidence();
  ws_->showTab(EventsWorkspace::Tab::Evidence);
  ASSERT_TRUE(waitFor([&] { return ev->state()->state() == SState::Ready; }));
  int b3 = -1;
  for (int i = 0; i < ev->visible().size(); ++i)
    if (ev->visible()[i].id == QLatin1String("b3")) b3 = i;
  ASSERT_GE(b3, 0);
  clickRow(ev->table(), b3);
  auto* extend = find<QPushButton>("S21-02-extend");
  ASSERT_TRUE(extend->isVisibleTo(ws_.get()));
  EXPECT_FALSE(find("S21-02-lock")->isVisibleTo(ws_.get()));
  QSignalSpy notices(ev, &EvidencePage::notice);
  extend->click();
  ASSERT_TRUE(waitFor([&] { return http_.requests("POST", "/api/v1/bookmarks/b3/lock").size() == 1; }));
  const qint64 day = 86400LL * kSec;
  EXPECT_EQ(http_.requests("POST", "/api/v1/bookmarks/b3/lock")[0].json()["lock_until_us"].get<qint64>(),
            kNow + 90 * day + EvidencePage::kLockUs);
  ASSERT_TRUE(waitFor([&] { return notices.size() == 1; }));
  EXPECT_EQ(notices[0][0].toString(), QStringLiteral("잠금 기한을 늘렸습니다"));
}

// 권한(공통 규칙: 숨기지 않고 비활성 + 툴팁) — 카메라 권한 비트(GET /cameras 의 effective_perms)로 미리 판정한다.
// S6 [확인](EVENT) · 북마크(BOOKMARK) · [이 시점 재생](PLAYBACK) · [내보내기](EXPORT) · CSV(EVENT),
// S21 [증거 잠금] · [기한 연장](BOOKMARK) · [재생] · [내보내기].
TEST_F(EventSearchPageTest, CameraPermissionsDisableBeforeClick) {
  using namespace nvr::perm;
  http_.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::json(200, json::array({{{"id", "a"}, {"name", "정문"}, {"effective_perms", LIVE}},
                                            {{"id", "b"}, {"name", "로비"}, {"effective_perms", ALL}}}));
  });
  http_.route("GET", "/api/v1/bookmarks", [](const auto&) { return Response::json(200, evidenceList(kNow)); });
  QSignalSpy perms(page_, &EventSearchPage::cameraPermsChanged);
  page_->refreshCameras();
  ASSERT_TRUE(waitFor([&] { return perms.size() == 1; }));
  searchAndWait();  // e1(a) 이 맨 위
  QSignalSpy intents(page_, &EventSearchPage::intentRequested);
  for (const char* id : {"S6-11-ack", "S6-11-bookmark", "S6-11-play", "S6-11-export"}) {
    EXPECT_FALSE(find(QString::fromLatin1(id))->isEnabled()) << id;
    EXPECT_TRUE(find(QString::fromLatin1(id))->toolTip().startsWith(QStringLiteral("권한: "))) << id;
  }
  EXPECT_EQ(find("S6-11-ack")->toolTip(), QStringLiteral("권한: EVENT 필요"));
  EXPECT_EQ(find("S6-11-bookmark")->toolTip(), QStringLiteral("권한: BOOKMARK 필요"));
  // B 키 · 메뉴로도 의도가 나가지 않는다
  page_->bookmarkCurrent();
  page_->playSelected();
  EXPECT_EQ(intents.size(), 0);
  // e2(b) 는 전부 된다
  clickRow(page_->cards(), 1);
  for (const char* id : {"S6-11-bookmark", "S6-11-play", "S6-11-export"}) EXPECT_TRUE(find(QString::fromLatin1(id))->isEnabled()) << id;
  // 여러 개 중 하나라도 EXPORT 가 없으면 내보내기 비활성
  page_->table()->selectAll();
  EXPECT_FALSE(find("S6-11-export")->isEnabled());
  // CSV — 고른 카메라 중 EVENT 가 하나라도 있으면 된다, 전부 없으면 비활성
  EXPECT_TRUE(find("S6-08-csv")->isEnabled());
  camera(0)->setCheckState(0, Qt::Checked);  // a 만
  EXPECT_FALSE(find("S6-08-csv")->isEnabled());
  EXPECT_EQ(find("S6-08-csv")->toolTip(), QStringLiteral("권한: EVENT 필요"));

  // S21 — 북마크 b4(카메라 a) 의 [증거 잠금] · [재생] · [내보내기]
  EvidencePage* ev = ws_->evidence();
  ws_->showTab(EventsWorkspace::Tab::Evidence);
  ASSERT_TRUE(waitFor([&] { return ev->state()->state() == SState::Ready; }));
  for (int i = 0; i < ev->visible().size(); ++i)
    if (ev->visible()[i].id == QLatin1String("b4")) ev->selectRow(i);
  auto* lock = find<QPushButton>("S21-02-lock");
  ASSERT_TRUE(lock->isVisibleTo(ws_.get()));
  EXPECT_FALSE(lock->isEnabled());
  EXPECT_EQ(lock->toolTip(), QStringLiteral("권한: BOOKMARK 필요"));
  EXPECT_FALSE(find("S21-02-play")->isEnabled());
  EXPECT_FALSE(find("S21-02-export")->isEnabled());
  ev->lockCurrent();
  EXPECT_TRUE(http_.requests("POST", "/api/v1/bookmarks/b4/lock").isEmpty());
  // b2(카메라 b) 는 잠김 — [기한 연장] 이 된다
  for (int i = 0; i < ev->visible().size(); ++i)
    if (ev->visible()[i].id == QLatin1String("b2")) ev->selectRow(i);
  EXPECT_TRUE(find("S21-02-extend")->isEnabled());
  EXPECT_TRUE(find("S21-02-play")->isEnabled());
}

// 서버 전환 중(S21): 변경 요청이 503 not_active 로 끝나면 '서버 전환 중' — 변경 버튼 · 메모 · 접수를 잠그고 그 요청을 모아
// 두었다가 전환이 끝나면(sessionRestored) 다시 보낸다.
TEST_F(EventSearchPageTest, EvidenceServerSwitchingQueuesAndResends) {
  http_.route("GET", "/api/v1/bookmarks", [](const auto&) { return Response::json(200, evidenceList(kNow)); });
  bool active = false;
  http_.route("POST", "/api/v1/bookmarks/b4/lock", [&active](const auto&) {
    return active ? Response::json(200, {{"ok", true}}) : Response::error(503, "not_active", "대기 노드");
  });
  net::SessionManager session;
  EvidencePage::Deps d;
  d.rest = &rest_;
  d.session = &session;
  d.zone = kSeoul;
  d.now = [] { return kNow; };
  EvidencePage ev(d);
  ev.reload();
  ASSERT_TRUE(waitFor([&] { return ev.state()->state() == SState::Ready; }));
  ev.setFilter(BookmarkFilter::BookmarkOnly);  // b4
  ASSERT_EQ(ev.visible().size(), 1);
  auto* lock = ev.findChild<QPushButton*>(QStringLiteral("S21-02-lock"));
  auto* memo = ev.findChild<QPlainTextEdit*>(QStringLiteral("S21-02-memo"));
  QSignalSpy notices(&ev, &EvidencePage::notice);
  lock->click();
  ASSERT_TRUE(waitFor([&] { return ev.switching(); }));
  EXPECT_EQ(notices.last()[0].toString(), QStringLiteral("서버 전환 중 — 전환되면 다시 보냅니다"));
  EXPECT_EQ(ev.queuedRequests(), 1);
  EXPECT_FALSE(lock->isEnabled());
  EXPECT_EQ(lock->toolTip(), QStringLiteral("서버 전환 중 — 전환되면 다시 보냅니다"));
  EXPECT_TRUE(memo->isReadOnly());
  // 전환이 끝나면 모아 둔 요청을 다시 보내고 잠금을 푼다
  active = true;
  emit session.sessionRestored();
  ASSERT_TRUE(waitFor([&] { return http_.requests("POST", "/api/v1/bookmarks/b4/lock").size() == 2; }));
  ASSERT_TRUE(waitFor([&] { return notices.last()[0].toString().startsWith(QStringLiteral("증거 잠금")); }));
  EXPECT_FALSE(ev.switching());
  EXPECT_EQ(ev.queuedRequests(), 0);
  EXPECT_FALSE(memo->isReadOnly());
}

// S21-01 칸 그리기 — 모든 칸이 같은 delegate(위 줄 맞춤 · 고른 줄 막대)
TEST_F(EventSearchPageTest, EvidenceRowsShareTopLineAndSelectionBar) {
  http_.route("GET", "/api/v1/bookmarks", [](const auto&) { return Response::json(200, evidenceList(kNow)); });
  EvidencePage* ev = ws_->evidence();
  ws_->showTab(EventsWorkspace::Tab::Evidence);
  ASSERT_TRUE(waitFor([&] { return ev->state()->state() == SState::Ready; }));
  for (int c = 0; c < ev->table()->model()->columnCount(); ++c)
    EXPECT_NE(qobject_cast<EvidenceCellDelegate*>(ev->table()->itemDelegateForColumn(c)), nullptr) << c;
  ws_->show();
  ev->selectRow(1);
  ASSERT_TRUE(waitFor([&] { return ev->table()->isVisible() && !ev->table()->visualRect(ev->table()->model()->index(1, 0)).isEmpty(); }));
  const QRect r = ev->table()->visualRect(ev->table()->model()->index(1, 0));
  const QImage img = ev->table()->viewport()->grab().toImage();
  const QColor ac = ui::ThemeManager::instance().color(u"ac");
  const QColor bar = img.pixelColor(QPoint(1, r.center().y()) * img.devicePixelRatio());
  EXPECT_EQ(bar.rgb(), ac.rgb()) << bar.name().toStdString();
  const QColor off = img.pixelColor(QPoint(1, ev->table()->visualRect(ev->table()->model()->index(0, 0)).center().y()) *
                                    img.devicePixelRatio());
  EXPECT_NE(off.rgb(), ac.rgb());
}

// 권한: 전역 권한이 없으면 잠금 해제 · 열람 요구 접수 · 제공 · 종결은 숨기지 않고 비활성 + "권한: … 필요".
TEST_F(EventSearchPageTest, EvidencePermissionsDisableWithTooltip) {
  http_.route("GET", "/api/v1/bookmarks", [](const auto&) { return Response::json(200, evidenceList(kNow)); });
  net::SessionManager session;  // 로그인 전 = 전역 권한 없음
  EvidencePage::Deps d;
  d.rest = &rest_;
  d.session = &session;
  d.zone = kSeoul;
  d.now = [] { return kNow; };
  EvidencePage ev(d);
  ev.reload();
  ASSERT_TRUE(waitFor([&] { return ev.state()->state() == SState::Ready; }));
  auto* intake = ev.findChild<QPushButton*>(QStringLiteral("S21-05-intake"));
  EXPECT_FALSE(intake->isEnabled());
  EXPECT_EQ(intake->toolTip(), QStringLiteral("권한: request.manage 필요"));
  ev.setFilter(BookmarkFilter::Expired);  // b1 — 막는 것 없음
  auto* unlock = ev.findChild<QPushButton*>(QStringLiteral("S21-04-unlock"));
  EXPECT_TRUE(unlock->isVisibleTo(&ev));
  EXPECT_FALSE(unlock->isEnabled());
  EXPECT_EQ(unlock->toolTip(), QStringLiteral("권한: storage.manage 필요"));
  EXPECT_EQ(ev.askUnlock(), nullptr);
  ev.setFilter(BookmarkFilter::Request);
  auto* close = ev.findChild<QPushButton*>(QStringLiteral("S21-05-close"));
  EXPECT_FALSE(close->isEnabled());
  EXPECT_EQ(close->toolTip(), QStringLiteral("권한: request.manage 필요"));
}

// S21-01 두 줄 칸(제목 + 다른 노드 칩 · 카메라 위 / 구간 아래) · 여러 카메라("외 n") · S21-04 영향 문장(보존기간으로 언제 지워지는지).
TEST_F(EventSearchPageTest, EvidenceCellsAndUnlockEffect) {
  http_.route("GET", "/api/v1/bookmarks", [](const auto&) {
    json body = evidenceList(kNow);
    body["bookmarks"][0]["retention_days"] = 30;              // b1 — 10-22 + 30일 = 11-21
    body["bookmarks"][2]["cameras"] = json::array({"a", "b"});  // b3 — 정문 외 1
    body["bookmarks"][3]["node"] = "NODE-B";                    // b4
    return Response::json(200, body);
  });
  EvidencePage* ev = ws_->evidence();
  ws_->showTab(EventsWorkspace::Tab::Evidence);
  ASSERT_TRUE(waitFor([&] { return ev->state()->state() == SState::Ready; }));
  auto* model = ev->table()->model();
  EXPECT_EQ(model->headerData(1, Qt::Horizontal).toString(), QStringLiteral("카메라 · 구간"));
  int b3 = -1, b4 = -1;
  for (int i = 0; i < ev->visible().size(); ++i) {
    if (ev->visible()[i].id == QLatin1String("b3")) b3 = i;
    if (ev->visible()[i].id == QLatin1String("b4")) b4 = i;
  }
  ASSERT_GE(b3, 0);
  ASSERT_GE(b4, 0);
  EXPECT_EQ(model->index(b3, 1).data().toString(), QStringLiteral("정문 외 1"));
  EXPECT_TRUE(model->index(b3, 1).data(EvidenceCellDelegate::kSubRole).toString().contains(QStringLiteral(" – ")));
  EXPECT_EQ(model->index(b4, 0).data(EvidenceCellDelegate::kSubRole).toString(), QStringLiteral("NODE-B"));
  EXPECT_TRUE(model->index(b3, 0).data(EvidenceCellDelegate::kSubRole).toString().isEmpty());
  ev->selectRow(b3);
  EXPECT_EQ(find<QLabel>("S21-02-camera")->text(), QStringLiteral("정문 · 로비"));

  ev->setFilter(BookmarkFilter::Expired);  // b1
  ui::kit::DangerConfirm* dlg = ev->askUnlock();
  ASSERT_NE(dlg, nullptr);
  bool found = false;
  for (QLabel* l : dlg->findChildren<QLabel*>())
    if (l->text().contains(QStringLiteral("보존기간(30일)이 11-21 에 끝나므로"))) found = true;
  EXPECT_TRUE(found);
  dlg->reject();
}

// S21-02 메모: 고친 뒤 잠깐 쉬면(또는 다른 항목으로 옮기면) PUT /bookmarks/{id} {memo}, 범례 끝에 "저장됨 HH:mm".
// 서버가 주지 않으면 메모 칸은 읽기 전용 + 서버 준비 중.
TEST_F(EventSearchPageTest, EvidenceMemoSaves) {
  http_.route("GET", "/api/v1/bookmarks", [](const auto&) { return Response::json(200, evidenceList(kNow)); });
  http_.route("PUT", "/api/v1/bookmarks/b4", [](const auto&) { return Response::json(200, {{"ok", true}}); });
  EvidencePage* ev = ws_->evidence();
  ws_->showTab(EventsWorkspace::Tab::Evidence);
  ASSERT_TRUE(waitFor([&] { return ev->state()->state() == SState::Ready; }));
  EXPECT_FALSE(find<QLabel>("S21-01-legend")->text().contains(QStringLiteral("저장됨")));
  auto select = [&](const char* id) {
    for (int i = 0; i < ev->visible().size(); ++i)
      if (ev->visible()[i].id == QLatin1String(id)) ev->selectRow(i);
  };
  select("b4");
  auto* memo = find<QPlainTextEdit>("S21-02-memo");
  EXPECT_FALSE(memo->isReadOnly());
  memo->setPlainText(QStringLiteral("현장 확인 완료"));
  ASSERT_TRUE(waitFor([&] { return http_.requests("PUT", "/api/v1/bookmarks/b4").size() == 1; }));
  EXPECT_EQ(http_.requests("PUT", "/api/v1/bookmarks/b4")[0].json()["memo"], "현장 확인 완료");
  ASSERT_TRUE(waitFor([&] { return find<QLabel>("S21-01-legend")->text().endsWith(QStringLiteral("저장됨 15:00")); }));
  // 다른 항목으로 옮기면 타이머를 기다리지 않고 바로 보낸다
  memo->setPlainText(QStringLiteral("현장 확인 완료 · 사진 첨부"));
  select("b1");
  ASSERT_TRUE(waitFor([&] { return http_.requests("PUT", "/api/v1/bookmarks/b4").size() == 2; }));
  EXPECT_TRUE(memo->toPlainText().isEmpty());  // b1 의 메모
  select("b4");
  EXPECT_EQ(memo->toPlainText(), QStringLiteral("현장 확인 완료 · 사진 첨부"));

  // S21 클라이언트 맞춤(f304): 목록(GET)이 된 서버의 PUT 404 는 「그 북마크가 없거나(그새 지워짐) 볼 권한이 없다」 —
  // 서버 준비 중이 아니다. 메모는 되돌리고 목록을 다시 읽는다(칸은 그대로 쓸 수 있다).
  QSignalSpy notices(ev, &EvidencePage::notice);
  const auto gets = http_.requests("GET", "/api/v1/bookmarks").size();
  http_.route("PUT", "/api/v1/bookmarks/b4", [](const auto&) { return Response::error(404, "not_found", "북마크가 없다"); });
  memo->setPlainText(QStringLiteral("세 번째"));
  ev->saveMemo();
  ASSERT_TRUE(waitFor([&] { return notices.size() == 1; }));
  EXPECT_TRUE(notices[0][0].toString().startsWith(QStringLiteral("북마크가 없거나 볼 권한이 없습니다"))) << notices[0][0].toString().toStdString();
  EXPECT_FALSE(memo->isReadOnly());
  ASSERT_TRUE(waitFor([&] { return http_.requests("GET", "/api/v1/bookmarks").size() > gets; }));

  // 서버에 메모 저장이 없다(405 — 경로는 있고 PUT 이 없다) → 읽기 전용 + 서버 준비 중
  http_.route("PUT", "/api/v1/bookmarks/b4", [](const auto&) { return Response::error(405, "method_not_allowed", "없음"); });
  select("b4");
  memo->setPlainText(QStringLiteral("네 번째"));
  ev->saveMemo();
  ASSERT_TRUE(waitFor([&] { return notices.size() == 2; }));
  EXPECT_TRUE(notices[1][0].toString().startsWith(QStringLiteral("서버 준비 중")));
  EXPECT_TRUE(memo->isReadOnly());
  EXPECT_TRUE(memo->toolTip().startsWith(QStringLiteral("서버 준비 중")));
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
