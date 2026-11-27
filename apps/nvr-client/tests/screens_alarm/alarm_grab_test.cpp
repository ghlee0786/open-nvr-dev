// 알람 콘솔(S16) 와이어프레임 대조용 grab — NVR_GRAB_DIR 가 있을 때만 돈다(없으면 건너뜀).
// 캔버스 Alarm.dc.html 의 처음 상태(AppBar · a1 내 담당 · 메모 · 절차 2/5 · a3 상위 보고 · a4 김관제 · 오늘 처리 37 · 인계 메모)를
// 가짜 서버로 꾸며 1440×900 으로 띄우고 PNG 로 남긴다. scripts/e2e-compare.ps1 -Board Alarm -Client <png> 로 비교한다.
// 영상 칸도 비워 두지 않는다: 반복 재생은 가짜 Media 서버(listen(0))로 실제 재생 중 상태까지 보낸 뒤, 라이브는 가짜 라이브 소스로
// 캔버스 그림(펜스 · ROI · 사람)과 같은 장면 프레임을 넣어 영상 위 표기(심각도 · −5초 반복 · 시각 · 라이브 · ● REC)를 함께 본다.
#include <optional>

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QDir>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QSettings>
#include <QTest>
#include <gtest/gtest.h>

#include "gridview/live_source.h"
#include "net/rest_client.h"
#include "screens/alarm/alarm_console.h"
#include "screens/alarm/alarm_replay.h"
#include "support/fake_http_server.h"
#include "support/fake_media_server.h"
#include "support/qt_test_util.h"
#include "support/sample_video.h"
#include "ui/app_bar.h"
#include "ui/theme.h"
#include "video/live_pipeline.h"
#include "video/video_frame.h"

using namespace nvr::client;
using namespace nvr::client::screens::alarm;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::FakeMediaServer;
using nvr::client::test::waitUntil;
using nlohmann::json;
using Response = FakeHttpServer::Response;
namespace proto = nvr::media;

namespace {

constexpr qint64 kSec = 1'000'000;

// 캔버스와 같은 시각(02:42:30 · 이 PC 표준시)
qint64 canvasNow() {
  const QDateTime t(QDate(2026, 10, 24), QTime(2, 42, 30));
  return t.toMSecsSinceEpoch() * 1000;
}

// 캔버스 영상 칸 SVG(viewBox 320×180)와 같은 장면 — 카메라 영상 대신 넣는 시험 프레임이라 색은 그림 값 그대로다
QImage cameraScene(bool alarm, int person_x) {
  QImage img(1280, 720, QImage::Format_ARGB32);
  QPainter p(&img);
  p.setRenderHint(QPainter::Antialiasing);
  p.scale(img.width() / 320.0, img.height() / 180.0);
  p.fillRect(QRectF(0, 0, 320, 180), QColor(0x0E, 0x13, 0x18));
  p.fillRect(QRectF(0, 56, 320, 124), QColor(0x12, 0x18, 0x1F));
  p.setPen(QPen(QColor(0x25, 0x30, 0x40), 1.2));
  const int lines[][4] = {{20, 180, 96, 56}, {80, 180, 136, 56}, {140, 180, 176, 56}, {200, 180, 216, 56}, {260, 180, 256, 56}, {320, 180, 296, 56}};
  for (const auto& l : lines) p.drawLine(QPointF(l[0], l[1]), QPointF(l[2], l[3]));
  const QColor body(0x3A, 0x46, 0x56);
  if (alarm) {
    QPen fence(QColor(0x5C, 0x65, 0x73), 2);
    fence.setDashPattern({1.5, 1.5});
    p.setPen(fence);
    p.drawLine(QPointF(0, 70), QPointF(320, 62));
    p.setPen(QPen(QColor(0xFF, 0x5B, 0x52), 3));
    p.setBrush(Qt::NoBrush);
    p.drawRect(QRectF(186, 74, 56, 74));
    p.setPen(Qt::NoPen);
    p.setBrush(body);
    p.drawEllipse(QPointF(214, 92), 7, 7);
    p.drawRoundedRect(QRectF(207, 99, 14, 30), 3, 3);
  } else {
    p.setPen(Qt::NoPen);
    p.setBrush(body);
    p.drawEllipse(QPointF(person_x, 96), 7, 7);
    p.drawRoundedRect(QRectF(person_x - 7, 103, 14, 30), 3, 3);
  }
  p.end();
  return img;
}

std::shared_ptr<video::VideoFrame> bgraFrame(const QImage& img) {
  auto f = std::make_shared<video::VideoFrame>();
  f->width = img.width();
  f->height = img.height();
  f->format = video::VideoFrame::Format::BGRA;
  f->planes[0] = QByteArray(reinterpret_cast<const char*>(img.constBits()), static_cast<int>(img.sizeInBytes()));
  f->strides[0] = static_cast<int>(img.bytesPerLine());
  return f;
}

// 라이브 칸 — 카메라마다 캔버스 장면 한 장(사람 위치는 캔버스 nearDefs: c7 250 · c8 120 · c6 70)
class SceneLiveSource : public gridview::ILiveSource {
 public:
  gridview::LiveHandle* open(const QString& camera, QSize, QObject* owner) override {
    auto* h = new gridview::LiveHandle(owner);
    const int x = camera == QLatin1String("c8") ? 120 : camera == QLatin1String("c6") ? 70 : 250;
    h->pipeline()->slot()->put(bgraFrame(cameraScene(false, x)));
    emit h->pipeline()->frameReady();
    return h;
  }
  void resize(gridview::LiveHandle*, QSize) override {}
  void close(gridview::LiveHandle*) override {}
};

}  // namespace

TEST(AlarmGrab, CanvasInitialState) {
  const QString dir = qEnvironmentVariable("NVR_GRAB_DIR");
  if (dir.isEmpty()) GTEST_SKIP() << "NVR_GRAB_DIR 없음";
  const QString data = test::tempDataDir();
  const QString ini = data + QStringLiteral("/client-grab.ini");
  // S3-05 — 셋째 모니터가 알람 모니터(캔버스 "모니터 3 · 관제석 2")
  std::vector<monitors::ScreenRef> screens;
  for (int i = 0; i < 3; ++i) {
    monitors::ScreenRef r;
    r.serial = "SN" + std::to_string(i + 1);
    r.name = "DELL " + std::to_string(i + 1);
    r.index = i;
    r.geometry = QRect(1920 * i, 0, 1920, 1080);
    screens.push_back(r);
  }
  {
    QSettings s(ini, QSettings::IniFormat);
    s.setValue(QStringLiteral("monitors/alarm_monitor"), QString::fromStdString(monitors::toJson(screens[2]).dump()));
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
  // 서버 alarms.id 는 정수 — 화면은 알람 번호 AL-0231 로 보인다
  json alarms = json::array({
      {{"id", 231}, {"event_id", "e231"}, {"camera_id", "c7"}, {"type", "intrusion"}, {"severity", 3}, {"state", "claimed"}, {"owner", "admin"},
       {"opened_us", at(2, 41, 18)}, {"summary", "영역 펜스 안쪽 · 사람 1"}, {"sop", sop1},
       {"nearby_camera_ids", json::array({"c8", "c6"})},
       {"quick_memos", json::array({"현장 확인 · 이상 없음", "순찰조 출동", "112 신고"})}},
      {{"id", 232}, {"camera_id", "c9"}, {"type", "recording.gap"}, {"severity", 3}, {"state", "open"},
       {"opened_us", at(2, 40, 55)}, {"summary", "연결 끊김 30초 이상"}},
      {{"id", 229}, {"camera_id", "c8"}, {"type", "tamper"}, {"severity", 2}, {"state", "escalated"},
       {"opened_us", at(2, 39, 2)}, {"summary", "화면 80% 가림"}},
      {{"id", 226}, {"camera_id", "c1"}, {"type", "io"}, {"severity", 2}, {"state", "claimed"}, {"owner", "김관제"},
       {"count", 3}, {"opened_us", at(2, 35, 40)}, {"summary", "IO 입력 1 · 3회 묶음"}},
      {{"id", 224}, {"camera_id", "c6"}, {"type", "line_crossing"}, {"severity", 1}, {"state", "open"},
       {"opened_us", at(2, 33, 12)}, {"summary", "방향 A→B"}},
  });
  json closed = json::array();
  for (int i = 0; i < 37; ++i)
    closed.push_back({{"id", "H" + std::to_string(i)}, {"camera_id", "c1"}, {"type", "motion"}, {"severity", 1},
                      {"state", "resolved"}, {"opened_us", now - 3600 * kSec}, {"closed_us", now - 3000 * kSec}});
  http.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::json(200, json::array({{{"id", "c7"}, {"name", "주차 BulletCam7"}, {"location", "주차장 › 지상 A구역"}, {"recording_state", "recording"}},
                                            {{"id", "c9"}, {"name", "후문 BulletCam9"}, {"location", "외곽 › 후문"}, {"recording_state", "gap"}},
                                            {{"id", "c8"}, {"name", "지하 DomeCam8"}, {"location", "주차장 › 지하 B1"}, {"recording_state", "recording"}},
                                            {{"id", "c1"}, {"name", "BulletCam1"}, {"location", "본관동 › 101호"}, {"recording_state", "recording"}},
                                            {{"id", "c6"}, {"name", "주차 BulletCam6"}, {"location", "주차장 › 지상 A구역"}, {"recording_state", "recording"}}}));
  });
  http.route("GET", "/api/v1/alarms", [&](const FakeHttpServer::Request& req) {
    if (req.query.queryItemValue(QStringLiteral("state")).contains(QStringLiteral("resolved"))) return Response::json(200, {{"items", closed}});
    return Response::json(200, {{"items", alarms}});
  });
  http.route("GET", "/api/v1/users", [](const auto&) {
    return Response::json(200, json::array({{{"username", "박야간"}, {"display_name", "박야간 · 관제 2조"}},
                                            {{"username", "이주간"}, {"display_name", "이주간 · 관제 1조"}}}));
  });
  net::RestClient rest;
  rest.setBaseUrl(http.url());

  // 반복 재생 — 가짜 Media 서버가 티켓으로 받고 OPEN_PLAYBACK 에 프레임을 보낸다(재생 중)
  FakeMediaServer media;
  ASSERT_TRUE(media.listen());
  SceneLiveSource live;

  AlarmConsole::Deps d;
  d.rest = &rest;
  d.live = &live;
  d.user = QStringLiteral("admin");
  d.now = [now] { return now; };
  d.reload_ms = 600000;
  d.sound_ms = 600000;
  d.blink_ms = 600000;
  d.settings_path = ini;
  d.station = QStringLiteral("관제석 2");
  d.screens = [screens] { return screens; };
  d.replay_endpoint = [&media](const QString&, const QString&, qint64, qint64,
                               std::function<void(std::optional<net::MediaEndpoint>, net::ApiError)> done) {
    net::MediaEndpoint ep;
    ep.host = QStringLiteral("127.0.0.1");
    ep.port = media.port();
    ep.ticket = QStringLiteral("alarm-ticket");
    done(ep, {});
  };
  AlarmConsole c(std::move(d));
  // AppBar — 캔버스 그대로(관제센터 A · admin · 이벤트 검색 · 리소스 배지)
  ASSERT_NE(c.appBar(), nullptr);
  c.appBar()->setCrumb(QStringLiteral("관제센터 A"));
  c.appBar()->setWorkspace(Workspace::Events);
  ResourceSnapshot snap;
  for (const auto& [kind, pct] : {std::pair{ResourceKind::Cpu, 18.0}, std::pair{ResourceKind::Gpu, 31.0}, std::pair{ResourceKind::Ram, 39.0},
                                  std::pair{ResourceKind::Disk, 62.0}, std::pair{ResourceKind::Net, 31.0}}) {
    ResourceMetric m;
    m.kind = kind;
    m.percent = pct;
    snap.metrics << m;
  }
  c.appBar()->setResources(snap);
  c.resize(1440, 900);
  c.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&c));
  ASSERT_TRUE(waitUntil([&] { return c.queue().size() == 5 && c.todayCount() == 37; }, 15000));
  c.select(QStringLiteral("231"));
  if (auto* memo = c.findChild<QPlainTextEdit*>(QStringLiteral("S16-04-memo")))
    memo->setPlainText(QStringLiteral("순찰조 2 출동, 02:44 현장 도착 — 외부인 귀가 조치"));
  if (auto* ho = c.findChild<QPlainTextEdit*>(QStringLiteral("S16-06-memo")))
    ho->setPlainText(QStringLiteral("후문 BulletCam9 끊김 — 시설팀 06시 점검 예정"));
  // 카메라 이름 · 다음 근무자 목록이 들어온 뒤 그린다
  ASSERT_TRUE(waitUntil([&] {
    auto* title = c.findChild<QLabel*>(QStringLiteral("S16-02-title"));
    auto* to = c.findChild<QComboBox*>(QStringLiteral("S16-06-to"));
    return title && title->text().contains(QStringLiteral("주차 BulletCam7")) && to && to->count() == 3;
  }, 15000));

  // 반복 재생: OPEN_PLAYBACK → STREAM_INFO + 키 프레임 하나(구간 시작 시각) → 재생 중
  // (처음 고른 AL-0232 의 재생이 먼저 열렸다 닫힌다 — 고른 AL-0231 카메라 c7 의 OPEN_PLAYBACK 을 기다린다)
  auto c7Open = [&]() -> std::optional<uint32_t> {
    const auto opens = media.receivedOf(proto::MsgType::OpenPlayback);
    for (auto it = opens.rbegin(); it != opens.rend(); ++it)
      if (it->json.dump().find("\"c7\"") != std::string::npos) return it->json.value("stream_id", 0u);
    return std::nullopt;
  };
  ASSERT_TRUE(waitUntil([&] { return c7Open().has_value(); }, 15000));
  const uint32_t sid = *c7Open();
  media.sendJson(proto::MsgType::StreamInfo, sid,
                 {{"stream_id", sid}, {"camera", "c7"}, {"codec", "h264"}, {"width", 320}, {"height", 180}, {"extradata", ""}});
  static const auto frames = test::makeSampleStream(nvr::Codec::H264, 320, 180, 1, 5);
  const proto::FrameMeta meta{at(2, 41, 13), uint32_t{proto::kFrameKey}, nvr::Codec::H264};
  media.sendRaw(FakeMediaServer::frameMessage(sid, meta, *frames[0].data));
  ASSERT_TRUE(waitUntil([&] { return c.replay()->state() == AlarmReplay::State::Playing; }, 15000));
  ASSERT_TRUE(waitUntil([&] { return c.replay()->pipeline()->slot()->serial() > 0; }, 15000));
  // 디코딩된 시험 패턴 대신 캔버스 장면(같은 슬롯 · 같은 그리기 경로)
  c.replay()->pipeline()->slot()->put(bgraFrame(cameraScene(true, 0)));
  emit c.replay()->pipeline()->frameReady();
  QApplication::processEvents();  // grab() 은 그 자리에서 다시 그린다(슬롯의 최신 프레임)
  const QString name = qEnvironmentVariable("NVR_GRAB_NAME", QStringLiteral("alarm-client"));
  ASSERT_TRUE(c.grab().save(QDir(dir).filePath(name + QStringLiteral(".png"))));
}
