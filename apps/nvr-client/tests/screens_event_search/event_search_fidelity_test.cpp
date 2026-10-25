// 와이어프레임 대조용 화면 찍기(S6 이벤트 검색 · S21 북마크 · 증거 보존) — 화면 없이(offscreen) 주 창을 1440×900 으로 띄워
// 가짜 서버(listen(0))의 캔버스와 같은 데이터로 채운 뒤 grab 한다. 환경 변수 NVR_FIDELITY_OUT 이 있으면 그 폴더에
// S6.png · S21.png 를 남기고(scripts/e2e-compare.ps1 -Board S6 -Client <png> 로 캔버스와 나란히 본다), 없으면 찍기만 확인한다.
#include <QAbstractButton>
#include <QAbstractItemView>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QStatusBar>
#include <QTest>
#include <QTreeWidget>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/event_search/events_workspace.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/help_button.h"
#include "ui/kit/data_table.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/metrics.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::event_search;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;

namespace {

const QTimeZone kSeoul(QByteArrayLiteral("Asia/Seoul"));

qint64 at(int month, int day, int h, int m, int s = 0) {
  return QDateTime(QDate(2026, month, day), QTime(h, m, s), kSeoul).toMSecsSinceEpoch() * 1000;
}
constexpr qint64 kSec = 1'000'000;
constexpr qint64 kDay = 86400LL * kSec;

// 캔버스(EventSearch.dc.html)의 결과 12건
json canvasEvents() {
  struct Row {
    const char* id;
    int mo, d, h, mi, s;
    const char* type;
    const char* cam;
    int sev;
    bool acked;
    const char* alarm;
  };
  const Row rows[] = {{"e1", 10, 23, 2, 41, 18, "intrusion", "c7", 3, false, "AL-0231"},
                      {"e2", 10, 23, 2, 12, 5, "line_crossing", "c6", 1, false, nullptr},
                      {"e3", 10, 23, 1, 58, 47, "motion", "c8", 2, true, nullptr},
                      {"e4", 10, 23, 0, 31, 10, "line_crossing", "p1", 1, true, nullptr},
                      {"e5", 10, 22, 23, 44, 2, "intrusion", "c7", 3, true, "AL-0228"},
                      {"e6", 10, 22, 23, 10, 29, "motion", "c1", 2, false, nullptr},
                      {"e7", 10, 22, 5, 12, 40, "line_crossing", "c6", 1, true, nullptr},
                      {"e8", 10, 22, 3, 3, 13, "motion", "c8", 2, true, nullptr},
                      {"e9", 10, 21, 4, 47, 51, "intrusion", "p1", 3, true, "AL-0219"},
                      {"e10", 10, 21, 2, 20, 16, "line_crossing", "c6", 1, true, nullptr},
                      {"e11", 10, 20, 23, 59, 58, "motion", "c3", 2, true, nullptr},
                      {"e12", 10, 20, 22, 15, 37, "line_crossing", "p1", 1, true, nullptr}};
  json out = json::array();
  for (const Row& r : rows) {
    const qint64 t = at(r.mo, r.d, r.h, r.mi, r.s);
    json e = {{"id", r.id},        {"camera_id", r.cam},       {"type", r.type},
              {"severity", r.sev}, {"start_us", t},            {"end_us", t + 15 * kSec},
              {"source", std::string(r.type) == "motion" ? "tns1:VideoSource/MotionAlarm"
                                                         : "tns1:RuleEngine/FieldDetector/ObjectsInside"}};
    if (r.acked) e["acked_us"] = t + 60 * kSec;
    if (r.alarm) e["data"] = {{"alarm_id", r.alarm}, {"alarm_state", r.acked ? "resolved" : "claimed"}, {"alarm_owner", "u1"}};
    out.push_back(e);
  }
  return out;
}

json canvasFacets() {
  const int hours[] = {96, 121, 148, 112, 74, 58, 31, 22, 18, 20, 24, 19, 21, 23, 25, 22, 26, 34, 41, 47, 55, 63, 88, 104};
  json h = json::array();
  for (int v : hours) h.push_back(v);
  return {{"hour", h},
          {"type",
           {{"intrusion", {{"count", 212}, {"severity", 3}}},
            {"line_crossing", {{"count", 688}, {"severity", 1}}},
            {"motion", {{"count", 384}, {"severity", 2}}},
            {"tamper", {{"count", 3}, {"severity", 2}}},
            {"io", {{"count", 41}, {"severity", 1}}},
            {"camera.offline", {{"count", 9}, {"severity", 3}}}}}};
}

QByteArray fakeJpeg() {
  QImage img(320, 180, QImage::Format_RGB32);
  img.fill(QColor(14, 19, 24));
  QPainter p(&img);
  p.fillRect(0, 56, 320, 124, QColor(18, 24, 31));
  p.setPen(QPen(QColor(255, 165, 61), 3));
  p.drawRect(186, 74, 56, 74);
  p.end();
  QByteArray bytes;
  QBuffer buf(&bytes);
  buf.open(QIODevice::WriteOnly);
  img.save(&buf, "JPEG");
  return bytes;
}

// 오프스크린 플랫폼은 시스템 글꼴을 찾지 못한다 — 글꼴이 없으면 모든 글자가 12px 네모로 재어져 칩 · 단계 알약 폭이
// 실제 창(맑은 고딕)보다 넓게 잡히고 줄이 바뀐다. 앱 글꼴(맑은 고딕 → Segoe UI)을 올린다(있으면).
void loadFonts() {
  const QString dir = qEnvironmentVariable("WINDIR", QStringLiteral("C:/Windows")) + QStringLiteral("/Fonts/");
  for (const char* f : {"malgun.ttf", "malgunbd.ttf", "segoeui.ttf", "segoeuib.ttf", "consola.ttf"})
    if (QFile::exists(dir + QLatin1String(f))) QFontDatabase::addApplicationFont(dir + QLatin1String(f));
}

void save(QWidget* w, const QString& name) {
  const QImage shot = w->grab().toImage();
  ASSERT_FALSE(shot.isNull());
  const QString dir = qEnvironmentVariable("NVR_FIDELITY_OUT");
  if (dir.isEmpty()) return;
  QDir().mkpath(dir);
  ASSERT_TRUE(shot.save(QDir(dir).filePath(name)));
}

}  // namespace

// 주 창 1440×900 — S6(캔버스의 처음 상태: 최근 7일 · 매일 22:00~06:00 · 월~금) · S21(로비 분실물 · 열람 요구 #12 선택).
TEST(S6Fidelity, GrabSearchAndEvidence) {
  test::tempDataDir();
  loadFonts();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  // 캔버스 S6-04 트리: 본관(일부) › 정문 · 로비, 주차장(› 지상 A구역 · 지하 B1 — 상세 "주차장 › 지상 A구역"), 별관 · 외곽
  http.route("GET", "/api/v1/regions", [](const auto&) {
    return Response::json(200, json::array({{{"id", "main"}, {"name", "본관"}},
                                            {{"id", "gate"}, {"name", "정문"}, {"parent_id", "main"}},
                                            {{"id", "lobby"}, {"name", "로비"}, {"parent_id", "main"}},
                                            {{"id", "park"}, {"name", "주차장"}},
                                            {{"id", "parkA"}, {"name", "지상 A구역"}, {"parent_id", "park"}},
                                            {{"id", "parkB"}, {"name", "지하 B1"}, {"parent_id", "park"}},
                                            {{"id", "out"}, {"name", "별관 · 외곽"}}}));
  });
  http.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::json(200, json::array({{{"id", "c7"}, {"name", "주차 BulletCam7"}, {"region_id", "parkA"}},
                                            {{"id", "c6"}, {"name", "주차 BulletCam6"}, {"region_id", "parkA"}},
                                            {{"id", "c8"}, {"name", "지하 DomeCam8"}, {"region_id", "parkB"}},
                                            {{"id", "p1"}, {"name", "정문 PTZ-01"}, {"region_id", "gate"}},
                                            {{"id", "c1"}, {"name", "BulletCam1"}, {"region_id", "lobby"}},
                                            {{"id", "c3"}, {"name", "DomeCam3"}, {"region_id", "lobby"}},
                                            {{"id", "d1"}, {"name", "로비 DomeCam1"}, {"region_id", "lobby"}},
                                            {{"id", "d2"}, {"name", "로비 DomeCam2"}, {"region_id", "lobby"}},
                                            {{"id", "o1"}, {"name", "외곽 BulletCam2"}, {"region_id", "out"}},
                                            {{"id", "c9"}, {"name", "후문 BulletCam9"}, {"region_id", "out"}}}));
  });
  // 캔버스 S6-01 저장한 필터 3개(처음 상태 = 야간 주차장 침입)
  http.route("GET", "/api/v1/me/layout", [](const auto&) {
    return Response::json(
        200, {{"version", 1},
              {"saved_filters",
               json::array({{{"id", "night"},
                             {"name", "야간 주차장 침입"},
                             {"period", "7d"},
                             {"tod_from", "22:00"},
                             {"tod_to", "06:00"},
                             {"dow", "1-5"},
                             {"cameras", json::array({"p1", "c7", "c6", "c8"})},
                             {"types", json::array({"intrusion", "line_crossing", "motion"})}},
                            {{"id", "unack"}, {"name", "미확인 전체"}, {"shared", true}, {"period", "7d"}, {"acked", "unacked"}},
                            {{"id", "fail"},
                             {"name", "연결 끊김 · 녹화 실패"},
                             {"period", "7d"},
                             {"types", json::array({"camera.offline", "recording.failed"})}}})}});
  });
  http.route("GET", "/api/v1/events", [](const auto&) {
    return Response::json(200, {{"events", canvasEvents()},
                                {"next_cursor", ""},
                                {"total", 1284},
                                {"excluded_cameras", 2},
                                {"facets", canvasFacets()}});
  });
  const QByteArray jpeg = fakeJpeg();
  http.route(
      "GET", "/api/v1/events/",
      [jpeg](const FakeHttpServer::Request& req) {
        if (!req.path.endsWith(QLatin1String("/snapshot"))) return Response::error(404, "not_found", "없음");
        Response r;
        r.status = 200;
        r.headers << qMakePair(QByteArray("Content-Type"), QByteArray("image/jpeg"));
        r.body = jpeg;
        return r;
      },
      true);
  // 설치된 화면은 실제 시각을 쓴다 — 캔버스의 "D-6" · "D-1" 이 나오게 기한은 오늘 기준으로 둔다
  const qint64 now_us = QDateTime::currentMSecsSinceEpoch() * 1000;
  http.route("GET", "/api/v1/bookmarks", [=](const auto&) {
    auto b = [](const char* id, const char* name, json cams, qint64 from, qint64 to, bool locked, qint64 until,
                const char* case_no, const char* owner, qint64 size) {
      json j = {{"id", id},         {"name", name},           {"camera", cams[0]},   {"cameras", cams},  {"at_us", from},
                {"end_us", to},     {"locked", locked},       {"lock_until_us", until}, {"case_no", case_no}, {"owner", owner},
                {"size_bytes", size}};
      return j;
    };
    json list = json::array();
    // 캔버스: "주차 BulletCam7 외 2"(카메라 3대) · "정문 PTZ-01 외 1" · 로비 DomeCam1 · 로비 DomeCam2
    list.push_back(b("night", "야간 주차장 침입", json::array({"c7", "c8", "c6"}), at(10, 23, 2, 40), at(10, 23, 2, 50), true,
                     at(10, 23, 0, 0) + 182 * kDay, "내부 2026-118", "김관제", 3'100'000'000LL));
    list.back()["pending_export"] = "EX-20261023-0034";
    list.back()["memo"] = "외부인 펜스 넘어 진입 → 순찰조 귀가 조치. 재발 시 경찰 신고 예정.";
    list.push_back(b("gate", "정문 차량 출입 확인", json::array({"p1", "c1"}), at(10, 23, 14, 3), at(10, 23, 14, 8), true,
                     at(11, 22, 0, 0), "경찰 공문 2026-1023-17호", "김관제", 400'000'000LL));
    list.back()["pending_export"] = "EX-20261023-0031";
    list.push_back(b("bell", "비상벨 오작동", json::array({"c1"}), at(10, 22, 10, 52), at(10, 22, 10, 54), false, 0, "", "박관제", 0));
    list.push_back(b("crash", "주차 접촉 사고", json::array({"c6"}), at(10, 15, 18, 21), at(10, 15, 18, 40), true,
                     now_us + 5 * kDay + kDay / 2, "보험 접수 2026-1016", "박관제", 1'200'000'000LL));
    list.push_back(b("lobby", "분실물(로비)", json::array({"d1", "d2"}), at(10, 9, 12, 0), at(10, 9, 13, 0), true, at(11, 9, 0, 0),
                     "열람 요구 #12", "박관제 · 결재 이보안", 2'900'000'000LL));
    list.back()["request_id"] = "12";
    list.back()["request_step"] = "approval";
    list.back()["request_due_us"] = now_us + kDay / 2;
    list.back()["request_note"] = "접수 10-14 · 박관제 · 본인 외 얼굴 가림 필요";
    list.back()["links"] = "열람 요구 #12 · 반출 SR-12(결재 대기)";
    list.back()["memo"] = "본인 가방 분실 시각 확인 요청. 본인 외 3명 얼굴 가림 필요.";
    list.back()["updated_us"] = at(10, 23, 14, 31);  // 범례 "저장됨 14:31"
    list.back()["retention_days"] = 30;
    list.push_back(b("fence", "외곽 펜스 훼손", json::array({"c9"}), at(9, 30, 1, 10), at(9, 30, 1, 40), true,
                     at(10, 23, 0, 0) + 159 * kDay, "내부 2026-104", "김관제", 1'800'000'000LL));
    list.back()["node"] = "NODE-B";
    return Response::json(200, {{"bookmarks", list}, {"locked_bytes", 412'000'000'000LL}, {"volume_percent", 1.1}});
  });

  http.route("POST", "/api/v1/auth/login", [](const auto&) {
    return Response::json(200, {{"token", "tok"},
                                {"user", {{"id", "u1"}, {"username", "admin"}}},
                                {"permissions", json::array({"storage.manage", "request.manage"})},
                                {"cluster", {{"nodes", json::array()}}}});
  });
  net::SessionManager session;
  session.login({http.url().toString()}, QStringLiteral("admin"), QStringLiteral("pw"));
  ASSERT_TRUE(waitFor([&] { return session.state() == net::SessionManager::State::Online; }));
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installEventSearch(ctx);
  auto* ws = window.findChild<EventsWorkspace*>(QStringLiteral("eventsWorkspace"));
  ASSERT_NE(ws, nullptr);
  window.resize(1440, 900);
  window.setWorkspace(Workspace::Events);
  window.show();
  EventSearchPage* page = ws->search();
  ASSERT_TRUE(waitFor([&] { return page->query().cameras.isEmpty() && window.findChild<QWidget*>("S6-04-list"); }));
  ASSERT_TRUE(waitFor([&] { return !http.requests("GET", "/api/v1/cameras").isEmpty(); }));
  page->refreshCameras();
  ASSERT_TRUE(waitFor([&] { return page->savedFilters().size() == 3 && page->cameraTree()->topLevelItemCount() == 3; }));

  // 캔버스 처음 상태: 저장한 필터 '야간 주차장 침입' = 최근 7일 · 매일 22:00~06:00 · 월~금 · 정문 · 주차장 · 침입 · 라인 · 모션
  page->pickSaved(QStringLiteral("night"));
  ASSERT_TRUE(waitFor([&] { return window.findChild<QWidget*>("S6-08")->property("searchPhase").toString() == "done"; }));
  ASSERT_TRUE(waitFor([&] { return page->events().size() == 12; }));
  // 스냅샷이 다 오면 카드 · 상세가 다시 그려진다
  ASSERT_TRUE(waitFor([&] {
    for (const EventItem& e : page->events())
      if (!page->hasSnapshot(e.id)) return false;
    return true;
  }));
  QCoreApplication::processEvents();
  // 칩 줄이 칩 높이만큼 잡혔다(공용 QToolButton min-height 로 칩 아래 테두리가 잘리던 문제)
  for (const char* n : {"S6-02-custom", "S6-03-dow-1"}) {
    auto* chip = window.findChild<QWidget*>(n);
    ASSERT_NE(chip, nullptr);
    EXPECT_LE(chip->geometry().bottom(), chip->parentWidget()->rect().bottom()) << n;
  }
  // ---- 캔버스와 대조(그림만 남기지 않고 판정한다)
  auto w = [&](const char* name) { return window.findChild<QWidget*>(QString::fromLatin1(name)); };
  // S6-02 기간 칩 4개가 한 줄(캔버스 flex-wrap: 오늘 · 어제 · 최근 7일 · 이번 달 / 직접)
  EXPECT_EQ(w("S6-02-month")->y(), w("S6-02-today")->y());
  EXPECT_GT(w("S6-02-custom")->y(), w("S6-02-today")->y());
  // ? 단추는 모두 공용 원 모양(objectName helpButton, 지름 kHelpButton = 내용 16 + 테두리) — S6-01 · S6-04 · S6-05 포함.
  // 주 창 상태 표시줄의 ? 만 이름이 statusHelp 다(docs/designs/fidelity/README.md — E2E 가 구분, 모양은 QSS 가 같게 준다).
  int helps = 0;
  for (ui::HelpButton* h : window.findChildren<ui::HelpButton*>()) {
    if (!h->isVisibleTo(&window)) continue;
    ++helps;
    if (h != window.statusBar()->findChild<ui::HelpButton*>(QStringLiteral("statusHelp")))
      EXPECT_EQ(h->objectName(), QStringLiteral("helpButton")) << h->property("elementId").toString().toStdString();
    EXPECT_EQ(h->width(), ui::metrics::kHelpButton) << h->property("elementId").toString().toStdString();
  }
  EXPECT_GE(helps, 8);
  // S6-04 트리는 보이는 줄만큼(본관 일부 › 정문 · 로비, 주차장, 별관 · 외곽 = 5줄) — 아래 빈 띠 없이 유형이 온다
  QTreeWidget* tree = page->cameraTree();
  EXPECT_TRUE(tree->topLevelItem(0)->isExpanded());   // 본관 = 일부 → 편다
  EXPECT_FALSE(tree->topLevelItem(1)->isExpanded());  // 주차장 = 전부 → 접는다(캔버스)
  EXPECT_EQ(tree->topLevelItem(0)->text(1), QStringLiteral("일부"));
  EXPECT_EQ(tree->height(), 5 * tree->sizeHintForRow(0) + 2 * tree->frameWidth());
  EXPECT_EQ(w("S6-04")->geometry().bottom() + 1 + ui::metrics::kSpaceXl, w("S6-05")->y());
  // S6-09 · S6-10 카메라: 카드 = "이름 · 지역", 상세 = "이름 · 주차장 › 지상 A구역"(깊은 지역 경로)
  EXPECT_EQ(page->table()->model()->index(0, 2).data().toString(), QStringLiteral("주차 BulletCam7 · 지상 A구역"));
  EXPECT_EQ(window.findChild<QLabel*>("S6-10-camera")->text(), QStringLiteral("주차 BulletCam7 · 주차장 › 지상 A구역"));
  save(&window, QStringLiteral("S6.png"));

  ws->showTab(EventsWorkspace::Tab::Evidence);
  EvidencePage* ev = ws->evidence();
  ASSERT_TRUE(waitFor([&] { return ev->state()->state() == ui::kit::ScreenState::State::Ready; }));
  for (int i = 0; i < ev->visible().size(); ++i)
    if (ev->visible()[i].id == QLatin1String("lobby")) ev->selectRow(i);
  QCoreApplication::processEvents();
  // 범례는 표 바로 아래(와이어프레임) — 남는 높이는 범례 밑으로
  auto* table = window.findChild<QWidget*>(QStringLiteral("S21-01"));
  auto* legend = window.findChild<QWidget*>(QStringLiteral("S21-01-legend"));
  ASSERT_TRUE(table && legend);
  EXPECT_LT(legend->y() - table->geometry().bottom(), 24);
  // S21-01 · S21-02 카메라: 여러 대 = "첫 카메라 외 n", 상세 = 전부
  auto* model = ev->table()->model();
  EXPECT_EQ(model->index(0, 1).data().toString(), QStringLiteral("주차 BulletCam7 외 2"));
  EXPECT_EQ(model->index(1, 1).data().toString(), QStringLiteral("정문 PTZ-01 외 1"));
  EXPECT_EQ(window.findChild<QLabel*>("S21-02-camera")->text(), QStringLiteral("로비 DomeCam1 · 로비 DomeCam2"));
  // S21-05 단계 알약: 캔버스처럼 "✓ 가림 내보내기 › ● 결재 › 제공 · 종결" 이 한 줄, 앞 세 개는 윗줄. 글이 테두리에 붙지 않는다.
  auto step = [&](const char* id) { return window.findChild<QLabel*>(QStringLiteral("S21-05-step-%1").arg(QLatin1String(id))); };
  EXPECT_EQ(step("masked")->y(), step("approval")->y());
  EXPECT_EQ(step("approval")->y(), step("provide")->y());
  EXPECT_LT(step("locked")->y(), step("masked")->y());
  for (const char* id : {"received", "approval", "provide"})
    EXPECT_GE(step(id)->width(), step(id)->fontMetrics().horizontalAdvance(step(id)->text()) + 2 * ui::metrics::kSpaceMd) << id;
  // S21-01 고른 줄 왼쪽 3px ac 막대(캔버스 box-shadow inset 3px var(--ac))
  {
    QAbstractItemView* view = ev->table();
    int sel = -1;
    for (int i = 0; i < ev->visible().size(); ++i)
      if (ev->visible()[i].id == QLatin1String("lobby")) sel = i;
    const QRect r = view->visualRect(model->index(sel, 0));
    const QImage img = view->viewport()->grab().toImage();
    EXPECT_EQ(img.pixelColor(1, r.center().y()).rgb(), ui::ThemeManager::instance().color(u"ac").rgb());
    // 위 줄 맞춤: 제목 칸과 상태 칸의 첫 글 줄이 같은 높이 — 칸 위쪽 여백 안의 첫 글 픽셀 행을 찾는다
    auto firstInk = [&](int col) {
      const QRect c = view->visualRect(model->index(0, col));
      const QColor bg = img.pixelColor(c.right() - 2, c.top() + 2);
      for (int y = c.top() + 1; y < c.bottom(); ++y)
        for (int x = c.left() + 4; x < c.right() - 4; ++x)
          if (qAbs(img.pixelColor(x, y).lightness() - bg.lightness()) > 60) return y;
      return -1;
    };
    const int title_y = firstInk(0), status_y = firstInk(2), size_y = firstInk(5);
    EXPECT_GE(title_y, 0);
    EXPECT_LE(qAbs(title_y - status_y), 3) << title_y << " " << status_y;
    EXPECT_LE(qAbs(title_y - size_y), 3) << title_y << " " << size_y;
  }
  save(&window, QStringLiteral("S21.png"));
  // [잠금 해제] 단추 = 위험 단추 모양(bb 바탕) — 막는 것 없는 '주차 접촉 사고' 에서
  for (int i = 0; i < ev->visible().size(); ++i)
    if (ev->visible()[i].id == QLatin1String("crash")) ev->selectRow(i);
  QCoreApplication::processEvents();
  auto* unlock = window.findChild<QWidget*>(QStringLiteral("S21-04-unlock"));
  ASSERT_TRUE(unlock && unlock->isVisible());
  const QImage ub = unlock->grab().toImage();
  const QColor bb = ui::ThemeManager::instance().color(u"bb"), got = ub.pixelColor(ub.width() / 2, 4);
  EXPECT_LE(qAbs(got.red() - bb.red()) + qAbs(got.green() - bb.green()) + qAbs(got.blue() - bb.blue()), 12) << got.name().toStdString();
  save(&window, QStringLiteral("S21-unlock.png"));
}
