// 알람 콘솔(S16) 와이어프레임 대조용 grab — NVR_GRAB_DIR 가 있을 때만 돈다(없으면 건너뜀).
// 캔버스 Alarm.dc.html 의 처음 상태(a1 내 담당 · 메모 · 절차 2/5 · a3 상위 보고 · a4 김관제 · 오늘 처리 37)를
// 가짜 서버로 꾸며 1440×900 으로 띄우고 PNG 로 남긴다. scripts/e2e-compare.ps1 -Board Alarm -Client <png> 로 비교한다.
#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QLabel>
#include <QPlainTextEdit>
#include <QSettings>
#include <QTest>
#include <gtest/gtest.h>

#include "net/rest_client.h"
#include "screens/alarm/alarm_console.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::alarm;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitUntil;
using nlohmann::json;
using Response = FakeHttpServer::Response;

namespace {

constexpr qint64 kSec = 1'000'000;

// 캔버스와 같은 시각(02:42:30 · 이 PC 표준시)
qint64 canvasNow() {
  const QDateTime t(QDate(2026, 10, 24), QTime(2, 42, 30));
  return t.toMSecsSinceEpoch() * 1000;
}

}  // namespace

TEST(AlarmGrab, CanvasInitialState) {
  const QString dir = qEnvironmentVariable("NVR_GRAB_DIR");
  if (dir.isEmpty()) GTEST_SKIP() << "NVR_GRAB_DIR 없음";
  const QString data = test::tempDataDir();
  const QString ini = data + QStringLiteral("/client-grab.ini");
  {
    QSettings s(ini, QSettings::IniFormat);
    s.setValue(QStringLiteral("alarm/monitor"), 3);  // 캔버스 "모니터 3 · 관제석 2"
  }
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  const qint64 now = canvasNow();
  auto at = [&](int h, int m, int s) { return QDateTime(QDate(2026, 10, 24), QTime(h, m, s)).toMSecsSinceEpoch() * 1000; };

  FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  json sop1 = json::array({{{"label", "영상으로 사람 확인(오경보 아님)"}, {"done", true}},
                           {{"label", "경비원 무전 호출 — 순찰조 2"}, {"done", true}},
                           {{"label", "현장 도착 확인"}},
                           {{"label", "필요 시 112 신고 · 번호 기록"}},
                           {{"label", "북마크 + 증거 보존 잠금(S21)"}}});
  json alarms = json::array({
      {{"id", "AL-0231"}, {"camera_id", "c7"}, {"type", "intrusion"}, {"severity", 3}, {"state", "claimed"}, {"owner", "me"},
       {"opened_us", at(2, 41, 18)}, {"summary", "영역 펜스 안쪽 · 사람 1"}, {"sop", sop1},
       {"nearby_camera_ids", json::array({"c8", "c6"})},
       {"quick_memos", json::array({"현장 확인 · 이상 없음", "순찰조 출동", "112 신고"})}},
      {{"id", "AL-0232"}, {"camera_id", "c9"}, {"type", "recording.gap"}, {"severity", 3}, {"state", "open"},
       {"opened_us", at(2, 40, 55)}, {"summary", "연결 끊김 30초 이상"}},
      {{"id", "AL-0229"}, {"camera_id", "c8"}, {"type", "tamper"}, {"severity", 2}, {"state", "escalated"},
       {"opened_us", at(2, 39, 2)}, {"summary", "화면 80% 가림"}},
      {{"id", "AL-0226"}, {"camera_id", "c1"}, {"type", "io"}, {"severity", 2}, {"state", "claimed"}, {"owner", "김관제"},
       {"count", 3}, {"opened_us", at(2, 35, 40)}, {"summary", "IO 입력 1 · 3회 묶음"}},
      {{"id", "AL-0224"}, {"camera_id", "c6"}, {"type", "line_crossing"}, {"severity", 1}, {"state", "open"},
       {"opened_us", at(2, 33, 12)}, {"summary", "방향 A→B"}},
  });
  json closed = json::array();
  for (int i = 0; i < 37; ++i)
    closed.push_back({{"id", "H" + std::to_string(i)}, {"camera_id", "c1"}, {"type", "motion"}, {"severity", 1},
                      {"state", "resolved"}, {"opened_us", now - 3600 * kSec}, {"closed_us", now - 3000 * kSec}});
  http.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::json(200, json::array({{{"id", "c7"}, {"name", "주차 BulletCam7"}, {"location", "주차장 › 지상 A구역"}, {"recording_state", "recording"}},
                                            {{"id", "c9"}, {"name", "후문 BulletCam9"}, {"location", "외곽 › 후문"}},
                                            {{"id", "c8"}, {"name", "지하 DomeCam8"}, {"location", "주차장 › 지하 B1"}},
                                            {{"id", "c1"}, {"name", "BulletCam1"}, {"location", "본관동 › 101호"}},
                                            {{"id", "c6"}, {"name", "주차 BulletCam6"}, {"location", "주차장 › 지상 A구역"}}}));
  });
  http.route("GET", "/api/v1/alarms", [&](const FakeHttpServer::Request& req) {
    if (req.query.hasQueryItem(QStringLiteral("state"))) return Response::json(200, {{"items", closed}});
    return Response::json(200, {{"items", alarms}});
  });
  http.route("GET", "/api/v1/users", [](const auto&) {
    return Response::json(200, json::array({{{"username", "박야간"}, {"display_name", "박야간 · 관제 2조"}},
                                            {{"username", "이주간"}, {"display_name", "이주간 · 관제 1조"}}}));
  });
  net::RestClient rest;
  rest.setBaseUrl(http.url());

  AlarmConsole::Deps d;
  d.rest = &rest;
  d.user = QStringLiteral("me");
  d.now = [now] { return now; };
  d.reload_ms = 600000;
  d.sound_ms = 600000;
  d.blink_ms = 600000;
  d.settings_path = ini;
  d.station = QStringLiteral("관제석 2");
  d.monitor_count = [] { return 3; };
  // 반복 재생 — 가짜 Media 없이 그린다(엔드포인트가 답하지 않음 = 재생 준비 중)
  d.replay_endpoint = [](const QString&, const QString&, qint64, qint64,
                         std::function<void(std::optional<net::MediaEndpoint>, net::ApiError)>) {};
  AlarmConsole c(std::move(d));
  c.resize(1440, 900);
  c.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&c));
  ASSERT_TRUE(waitUntil([&] { return c.queue().size() == 5 && c.todayCount() == 37; }, 15000));
  c.select(QStringLiteral("AL-0231"));
  if (auto* memo = c.findChild<QPlainTextEdit*>(QStringLiteral("S16-04-memo")))
    memo->setPlainText(QStringLiteral("순찰조 2 출동, 02:44 현장 도착 — 외부인 귀가 조치"));
  // 카메라 이름이 들어온 뒤 그린다
  ASSERT_TRUE(waitUntil([&] {
    auto* title = c.findChild<QLabel*>(QStringLiteral("S16-02-title"));
    return title && title->text().contains(QStringLiteral("주차 BulletCam7"));
  }, 15000));
  QApplication::processEvents();
  const QString name = qEnvironmentVariable("NVR_GRAB_NAME", QStringLiteral("alarm-client"));
  ASSERT_TRUE(c.grab().save(QDir(dir).filePath(name + QStringLiteral(".png"))));
}
