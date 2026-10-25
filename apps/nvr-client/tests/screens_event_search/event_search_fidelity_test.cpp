// 와이어프레임 대조용 화면 찍기(S6 이벤트 검색 · S21 북마크 · 증거 보존) — 화면 없이(offscreen) 주 창을 1440×900 으로 띄워
// 가짜 서버(listen(0))의 캔버스와 같은 데이터로 채운 뒤 grab 한다. 환경 변수 NVR_FIDELITY_OUT 이 있으면 그 폴더에
// S6.png · S21.png 를 남기고(scripts/e2e-compare.ps1 -Board S6 -Client <png> 로 캔버스와 나란히 본다), 없으면 찍기만 확인한다.
#include <QAbstractButton>
#include <QBuffer>
#include <QDir>
#include <QImage>
#include <QPainter>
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
    if (r.alarm) e["data"] = {{"alarm_id", r.alarm}};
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
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  http.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::json(200, json::array({{{"id", "c7"}, {"name", "주차 BulletCam7 · 지상 A"}},
                                            {{"id", "c6"}, {"name", "주차 BulletCam6 · 지상 A"}},
                                            {{"id", "c8"}, {"name", "지하 DomeCam8 · 지하 B1"}},
                                            {{"id", "p1"}, {"name", "정문 PTZ-01 · 정문"}},
                                            {{"id", "c1"}, {"name", "BulletCam1 · 101호"}},
                                            {{"id", "c3"}, {"name", "DomeCam3 · 102호"}}}));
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
  http.route("GET", "/api/v1/bookmarks", [=](const auto&) {
    auto b = [](const char* id, const char* name, const char* cam, qint64 from, qint64 to, bool locked, qint64 until,
                const char* case_no, const char* owner, qint64 size) {
      json j = {{"id", id},       {"name", name},         {"camera", cam},       {"at_us", from},   {"end_us", to},
                {"locked", locked}, {"lock_until_us", until}, {"case_no", case_no}, {"owner", owner}, {"size_bytes", size}};
      return j;
    };
    json list = json::array();
    list.push_back(b("night", "야간 주차장 침입", "c7", at(10, 23, 2, 40), at(10, 23, 2, 50), true, at(10, 23, 0, 0) + 182 * kDay,
                     "내부 2026-118", "김관제", 3'100'000'000LL));
    list.back()["pending_export"] = "EX-20261023-0034";
    list.back()["memo"] = "외부인 펜스 넘어 진입 → 순찰조 귀가 조치. 재발 시 경찰 신고 예정.";
    list.push_back(b("gate", "정문 차량 출입 확인", "p1", at(10, 23, 14, 3), at(10, 23, 14, 8), true, at(11, 22, 0, 0),
                     "경찰 공문 2026-1023-17호", "김관제", 400'000'000LL));
    list.back()["pending_export"] = "EX-20261023-0031";
    list.push_back(b("bell", "비상벨 오작동", "c1", at(10, 22, 10, 52), at(10, 22, 10, 54), false, 0, "", "박관제", 0));
    list.push_back(b("crash", "주차 접촉 사고", "c6", at(10, 15, 18, 21), at(10, 15, 18, 40), true, at(10, 29, 0, 0),
                     "보험 접수 2026-1016", "박관제", 1'200'000'000LL));
    list.push_back(b("lobby", "분실물(로비)", "c3", at(10, 9, 12, 0), at(10, 9, 13, 0), true, at(11, 9, 0, 0), "열람 요구 #12",
                     "박관제 · 결재 이보안", 2'900'000'000LL));
    list.back()["request_id"] = "12";
    list.back()["request_step"] = "approval";
    list.back()["request_due_us"] = at(10, 24, 0, 0);
    list.back()["request_note"] = "접수 10-14 · 박관제 · 본인 외 얼굴 가림 필요";
    list.back()["links"] = "열람 요구 #12 · 반출 SR-12(결재 대기)";
    list.back()["memo"] = "본인 가방 분실 시각 확인 요청. 본인 외 3명 얼굴 가림 필요.";
    list.push_back(b("fence", "외곽 펜스 훼손", "c8", at(9, 30, 1, 10), at(9, 30, 1, 40), true, at(10, 23, 0, 0) + 159 * kDay,
                     "내부 2026-104", "김관제", 1'800'000'000LL));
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

  // 캔버스 처음 상태: 최근 7일 · 매일 이 시각대만(22:00~06:00) · 토 · 일 끔
  page->setPeriod(Period::Last7Days);
  if (auto* tod = window.findChild<QAbstractButton*>("S6-03-toggle")) tod->click();
  for (const char* d : {"S6-03-dow-6", "S6-03-dow-7"})
    if (auto* b = window.findChild<QAbstractButton*>(d)) b->click();
  page->search();
  ASSERT_TRUE(waitFor([&] { return window.findChild<QWidget*>("S6-08")->property("searchPhase").toString() == "done"; }));
  ASSERT_TRUE(waitFor([&] { return page->events().size() == 12; }));
  // 스냅샷이 다 오면 카드 · 상세가 다시 그려진다
  ASSERT_TRUE(waitFor([&] {
    for (const EventItem& e : page->events())
      if (!page->hasSnapshot(e.id)) return false;
    return true;
  }));
  QCoreApplication::processEvents();
  save(&window, QStringLiteral("S6.png"));

  ws->showTab(EventsWorkspace::Tab::Evidence);
  EvidencePage* ev = ws->evidence();
  ASSERT_TRUE(waitFor([&] { return ev->state()->state() == ui::kit::ScreenState::State::Ready; }));
  for (int i = 0; i < ev->visible().size(); ++i)
    if (ev->visible()[i].id == QLatin1String("lobby")) ev->selectRow(i);
  QCoreApplication::processEvents();
  save(&window, QStringLiteral("S21.png"));
}
