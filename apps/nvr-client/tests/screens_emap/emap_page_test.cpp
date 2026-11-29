// E-map(S17) 화면 시험 — 서버처럼 상태를 갖는 가짜 REST(지역 · 카메라 · 지도 API · 이벤트 · 알람)로
// offscreen 그리기(평면도 · 부채꼴 · 상태 고리 · 핫스팟) · 계층 이동(핫스팟 · 하위 지도 · 상위 · 층) · 미리보기 의도 ·
// 깜박임(동작 줄이기) · 편집(카메라 MIME 놓기 · 옮기기 · 방향 · 평면도 20 MB) · 저장 · 저장 실패(다시 시도 · 버리기) ·
// 지도 API 없음(서버 준비 중) · 평면도 없음 · 오류 · 권한 없음 · SSE · 의도 emap.open 설치를 본다.
#include <algorithm>
#include <cmath>

#include <QApplication>
#include <QLineF>
#include <QtMath>
#include <QBuffer>
#include <QComboBox>
#include <QDropEvent>
#include <QGuiApplication>
#include <QWheelEvent>
#include <QFile>
#include <QLabel>
#include <QListWidget>
#include <QMimeData>
#include <QPushButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "layout/mime.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "net/sse_client.h"
#include "screens/emap/emap_canvas.h"
#include "screens/emap/emap_page.h"
#include "screens/emap/emap_state_view.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/format_time.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/toast.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::emap;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitUntil;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

constexpr qint64 kNow = 1'800'000'000'000'000;
constexpr int kWaitMs = 15000;
const QColor kPlanColor(10, 200, 30);  // 시험 평면도(단색 PNG)

QByteArray pngBytes(QSize size, const QColor& color) {
  QImage img(size, QImage::Format_RGB32);
  img.fill(color);
  QByteArray bytes;
  QBuffer buf(&bytes);
  buf.open(QIODevice::WriteOnly);
  img.save(&buf, "PNG");
  return bytes;
}

// 색이 가까운가(안티앨리어싱 · 반투명 겹침을 넉넉히 본다)
bool similar(const QColor& a, const QColor& b, int tol = 40) {
  return std::abs(a.red() - b.red()) <= tol && std::abs(a.green() - b.green()) <= tol &&
         std::abs(a.blue() - b.blue()) <= tol;
}

// 둘레 고리를 찾는다 — 원 가운데에서 반지름 r 근처에 그 색이 있는가
bool ringHas(const QImage& img, QPoint c, int r, const QColor& color) {
  for (int dx = -2; dx <= 2; ++dx)
    for (int dy = -2; dy <= 2; ++dy)
      if (similar(img.pixelColor(c + QPoint(r + dx, dy)), color, 30)) return true;
  return false;
}

class EmapTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    regions_ = json::array({
        {{"id", "campus"}, {"parent_id", nullptr}, {"name", "캠퍼스"}, {"sort", 0}},
        {{"id", "f1"}, {"parent_id", "campus"}, {"name", "본관동 1층"}, {"sort", 0}},
        {{"id", "f2"}, {"parent_id", "campus"}, {"name", "본관동 2층"}, {"sort", 1}},
        {{"id", "gate"}, {"parent_id", "f1"}, {"name", "정문 구역"}, {"sort", 0}},
    });
    cams_ = {
        {"c1", {{"id", "c1"}, {"name", "로비 DomeCam1"}, {"region_id", "f1"}, {"map_id", "f1"}, {"map_x", 0.6}, {"map_y", 0.42}}},
        {"c2", {{"id", "c2"}, {"name", "로비 DomeCam2"}, {"region_id", "f1"}, {"map_id", "f1"}, {"map_x", 0.9}, {"map_y", 0.14}}},
        {"c3", {{"id", "c3"}, {"name", "BulletCam1"}, {"region_id", "f1"}, {"map_id", "f1"}, {"map_x", 0.1}, {"map_y", 0.8}}},
        {"c4", {{"id", "c4"}, {"name", "DomeCam3"}, {"region_id", "f1"}, {"map_id", "f1"}, {"map_x", 0.52}, {"map_y", 0.12},
                {"conn_state", "offline"}}},
        {"c5", {{"id", "c5"}, {"name", "복도 DomeCam4"}, {"region_id", "f1"}, {"map_id", nullptr}}},
        {"g1", {{"id", "g1"}, {"name", "정문 PTZ-01"}, {"region_id", "gate"}, {"map_id", nullptr}}},
        {"o1", {{"id", "o1"}, {"name", "2층 DomeCam5"}, {"region_id", "f2"}, {"map_id", nullptr}}},
    };
    maps_ = {
        {"f1", {{"id", "f1"},
                {"image", {{"content_type", "image/png"}, {"bytes", 1}}},
                {"cameras", {{{"camera", "c1"}, {"dir_deg", 300}, {"fov_deg", 60}, {"range", 0.2}},
                             {{"camera", "c3"}, {"dir_deg", 0}, {"fov_deg", 90}, {"range", 0.25}}}},
                {"hotspots", {{{"region_id", "gate"}, {"x", 0.3}, {"y", 0.55}, {"w", 0.2}, {"h", 0.2}}}}}},
    };
    images_["f1"] = pngBytes(QSize(400, 250), kPlanColor);
    http_.route("GET", "/api/v1/regions", [this](const auto&) {
      if (regions_status_ != 200) return Response::error(regions_status_, QStringLiteral("internal"), QStringLiteral("NODE-A 응답 없음"));
      return Response::json(200, regions_);
    });
    http_.route("GET", "/api/v1/cameras", [this](const auto&) {
      json a = json::array();
      for (const auto& [k, v] : cams_) a.push_back(v);
      return Response::json(200, a);
    });
    http_.route("GET", "/api/v1/maps", [this](const auto&) {
      if (!maps_api_) return Response::error(404, QStringLiteral("not_found"), QStringLiteral("없음"));
      json a = json::array();
      for (const auto& [k, v] : maps_) a.push_back(v);
      return Response::json(200, a);
    });
    http_.route("GET", "/api/v1/maps/", [this](const FakeHttpServer::Request& req) {
      const std::string id = req.path.section(QLatin1Char('/'), -2, -2).toStdString();
      if (image_status_ != 200) return Response::error(image_status_, QStringLiteral("internal"), QStringLiteral("디스크 오류"));
      if (!images_.count(id)) return Response::error(404, QStringLiteral("not_found"), QStringLiteral("없음"));
      return Response::json(200, {{"content_type", "image/png"}, {"data_base64", images_[id].toBase64().toStdString()}});
    }, true);
    http_.route("PUT", "/api/v1/maps/", [this](const FakeHttpServer::Request& req) {
      if (put_status_ != 200) return Response::error(put_status_, QStringLiteral("internal"), QStringLiteral("NODE-A 응답 없음"));
      const bool image = req.path.endsWith(QStringLiteral("/image"));
      const std::string id = req.path.section(QLatin1Char('/'), image ? -2 : -1, image ? -2 : -1).toStdString();
      json& m = maps_[id];
      m["id"] = id;
      if (image) {
        images_[id] = QByteArray::fromBase64(QByteArray::fromStdString(req.json()["data_base64"].get<std::string>()));
        m["image"] = {{"content_type", req.json()["content_type"]}, {"bytes", images_[id].size()}};
      } else {
        m["cameras"] = req.json()["cameras"];
        m["hotspots"] = req.json()["hotspots"];
      }
      return Response::json(200, m);
    }, true);
    http_.route("PUT", "/api/v1/cameras/", [this](const FakeHttpServer::Request& req) {
      if (put_status_ != 200) return Response::error(put_status_, QStringLiteral("internal"), QStringLiteral("NODE-A 응답 없음"));
      json& c = cams_[req.path.section(QLatin1Char('/'), -1).toStdString()];
      c.update(req.json());
      return Response::json(200, c);
    }, true);
    http_.route("GET", "/api/v1/events", [](const auto&) {
      // 서버 꼴(playback/routes.cpp listEvents): {events, next_cursor}(U-054 K2 ⑧)
      return Response::json(200, {{"events", json::array({{{"id", "e1"}, {"camera_id", "c1"}, {"type", "motion"},
                                                          {"start_us", kNow - 60'000'000}, {"severity", 2}}})},
                                  {"next_cursor", nullptr}});
    });
    http_.route("GET", "/api/v1/alarms", [](const auto&) {
      return Response::json(200, json::array({{{"id", "a1"}, {"camera_id", "c2"}, {"state", "open"}}}));
    });
    rest_.setBaseUrl(http_.url());
  }

  std::unique_ptr<EmapPage> page(net::SessionManager* session = nullptr, bool reduced = false) {
    EmapPage::Deps d;
    d.rest = &rest_;
    d.session = session;
    d.now = [] { return kNow; };
    d.reduced_motion = [reduced] { return reduced; };
    d.pick_file = [this](QWidget*) { return pick_; };
    auto p = std::make_unique<EmapPage>(std::move(d));
    p->resize(1440, 860);
    p->show();
    EXPECT_TRUE(waitUntil([&] { return p->loaded(); }, kWaitMs));
    return p;
  }
  // f1(평면도 있음)을 열고 이미지 · 상태가 올 때까지. 이벤트(GET /events)와 알람(GET /alarms)은 따로 오고
  // 도착 순서가 정해져 있지 않다 — 둘 다 기다린다(한쪽만 기다리면 동시 실행 때 흔들린다).
  std::unique_ptr<EmapPage> f1Page(net::SessionManager* session = nullptr, bool reduced = false) {
    auto p = page(session, reduced);
    p->openMap(QStringLiteral("f1"));
    EXPECT_TRUE(waitUntil([&] { return p->canvas()->hasPlanImage(); }, kWaitMs));
    EXPECT_TRUE(waitUntil([&] {
      const QStringList st = states(p.get());
      return st.contains(QStringLiteral("c2=alarm")) && st.contains(QStringLiteral("c1=event"));
    }, kWaitMs));
    return p;
  }

  template <class T = QWidget>
  static T* find(QWidget* root, const QString& name) {
    T* w = root->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  static QStringList states(EmapPage* p) { return p->canvas()->property("cameraStates").toStringList(); }
  static QString saveState(EmapPage* p) { return find<QLabel>(p, QStringLiteral("S17-05-status"))->property("saveState").toString(); }
  static ui::kit::ScreenState* pageState(EmapPage* p) { return find<ui::kit::ScreenState>(p, QStringLiteral("S17-state")); }
  static MapStateView::State mapState(EmapPage* p) { return p->mapState()->state(); }
  static QString sub(QListWidget* list, int row) { return list->item(row)->data(Qt::UserRole + 1).toString(); }
  static void click(QWidget* w, QPoint at) { QTest::mouseClick(w, Qt::LeftButton, {}, at); }
  static void drop(EmapCanvas* canvas, const QStringList& cameras, QPointF at) {
    std::unique_ptr<QMimeData> mime(layout::makeCameraMime(cameras));
    QDragEnterEvent enter(at.toPoint(), Qt::CopyAction, mime.get(), Qt::LeftButton, {});
    QApplication::sendEvent(canvas, &enter);
    QDropEvent ev(at, Qt::CopyAction, mime.get(), Qt::LeftButton, {});
    QApplication::sendEvent(canvas, &ev);
  }
  int writes() const {
    int n = 0;
    for (const auto& r : http_.requests())
      if (r.method != "GET") ++n;
    return n;
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  json regions_;
  std::map<std::string, json> cams_, maps_;
  std::map<std::string, QByteArray> images_;
  int regions_status_ = 200, put_status_ = 200, image_status_ = 200;
  bool maps_api_ = true;
  QString pick_;
};

}  // namespace

TEST_F(EmapTest, OpensFirstRootAsCampusWithSubMapBoxes) {
  auto p = page();
  EXPECT_EQ(p->objectName(), QStringLiteral("S17"));
  EXPECT_EQ(p->currentMap(), QStringLiteral("campus"));
  EXPECT_EQ(pageState(p.get())->state(), SState::Ready);
  EXPECT_EQ(mapState(p.get()), MapStateView::State::Ready);
  // 평면도 · 서버 핫스팟이 없으면 하위 지역을 건물 상자로(캠퍼스 보기)
  EXPECT_EQ(p->canvas()->property("hotspotCount").toInt(), 2);
  EXPECT_TRUE(p->canvas()->property("buildingView").toBool());
  auto* subs = find<QListWidget>(p.get(), QStringLiteral("S17-03-list"));
  ASSERT_EQ(subs->count(), 2);
  EXPECT_TRUE(find(p.get(), QStringLiteral("S17-03"))->isVisible());
  EXPECT_EQ(subs->item(0)->text(), QStringLiteral("본관동 1층"));
  // 하위(정문) 포함 6대 · 이벤트 c1 + 알람 c2 — 상태는 따로 오므로 기다린다
  EXPECT_TRUE(waitUntil([&] { return sub(subs, 0) == QStringLiteral("6대 · 이벤트 2"); }, kWaitMs)) << sub(subs, 0).toStdString();
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S17-01-up"))->isVisible());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S17-01-path"))->text(), QStringLiteral("캠퍼스"));
  // 건물 상자 덧붙임(캔버스 bd.meta): 하위 지도가 있으면 그 이름들, 없고 평면도도 없으면 "평면도 없음"
  QMap<QString, QString> details;
  for (const EmapCanvas::Spot& s : p->canvas()->spots()) details.insert(s.hotspot.region, s.detail);
  EXPECT_EQ(details.value(QStringLiteral("f1")), QStringLiteral("정문 구역"));
  EXPECT_EQ(details.value(QStringLiteral("f2")), QStringLiteral("평면도 없음"));
  // 상자를 누르면 그 지도
  const auto box = p->canvas()->spotRect(QStringLiteral("f2"));
  ASSERT_TRUE(box.has_value());
  click(p->canvas(), box->center());
  EXPECT_EQ(p->currentMap(), QStringLiteral("f2"));
}

TEST_F(EmapTest, DrawsPlanConesStatusRingsAndHotspotsOffscreen) {
  auto p = f1Page();
  EmapCanvas* canvas = p->canvas();
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S17-01-path"))->text(), QStringLiteral("캠퍼스 › 본관동 1층"));
  const QStringList st = states(p.get());
  EXPECT_TRUE(st.contains(QStringLiteral("c1=event")));
  EXPECT_TRUE(st.contains(QStringLiteral("c2=alarm")));
  EXPECT_TRUE(st.contains(QStringLiteral("c3=ok")));
  EXPECT_TRUE(st.contains(QStringLiteral("c4=offline")));  // GET /cameras conn_state
  EXPECT_FALSE(st.join(QLatin1Char(',')).contains(QStringLiteral("c5=")));  // 지도에 놓이지 않음
  EXPECT_EQ(canvas->property("hotspotCount").toInt(), 1);
  EXPECT_FALSE(find<QLabel>(p.get(), QStringLiteral("S17-01-plan"))->isVisible());
  // 와이어프레임 대조 PNG 는 emap_fidelity_test(NVR_TEST_GRAB_DIR)가 남긴다
  const QImage img = canvas->grab().toImage();
  const qreal dpr = img.devicePixelRatio();
  auto at = [&](QPointF w) { return (w * dpr).toPoint(); };
  // 평면도 이미지(아무것도 없는 곳)
  EXPECT_TRUE(similar(img.pixelColor(at(canvas->toWidget(QPointF(0.8, 0.9)))), kPlanColor, 12));
  // 부채꼴 — c3 오른쪽(0°) 안쪽은 강조색이 섞여 평면도 색과 달라진다
  const QColor cone = img.pixelColor(at(canvas->toWidget(QPointF(0.1, 0.8)) + QPointF(60, 0)));
  EXPECT_FALSE(similar(cone, kPlanColor, 8));
  // 부채꼴 모양 = 캔버스와 같은 이등변 삼각형(c3: 0° · 시야각 90° · 축 길이 L). 축 0.9L · 옆 0.8L 은 삼각형 안이지만
  // 카메라에서 1.2L 이라 호(부채꼴)라면 밖이다. 축 1.1L 은 둘 다 밖.
  {
    const QPointF c3(*canvas->cameraCenter(QStringLiteral("c3")));
    const double L = 0.25 * std::max(canvas->planRect().width(), canvas->planRect().height());
    EXPECT_FALSE(similar(img.pixelColor(at(c3 + QPointF(0.9 * L, -0.8 * L))), kPlanColor, 8)) << "삼각형 모서리 쪽이 비었다";
    EXPECT_TRUE(similar(img.pixelColor(at(c3 + QPointF(1.1 * L, 0))), kPlanColor, 12)) << "축 길이 밖까지 칠했다";
  }
  // 이름표 글(캔버스 "로비 DomeCam1 · ! 모션 14:32:07" · "DomeCam3 · ✕ 끊김") — 기호는 아이콘이라 글에는 없다
  for (const auto& pin : canvas->pins()) {
    if (pin.id == QLatin1String("c1"))
      EXPECT_EQ(pin.note, QStringLiteral("모션 ") + ui::kit::formatTime(kNow - 60'000'000, ui::kit::TimeFormat::Time));
    if (pin.id == QLatin1String("c4")) EXPECT_EQ(pin.note, QStringLiteral("끊김"));
    if (pin.id == QLatin1String("c3")) EXPECT_TRUE(pin.note.isEmpty());
  }
  // 상태 고리 = 토큰 색(정상 ok · 끊김 rec)
  auto& theme = ui::ThemeManager::instance();
  EXPECT_TRUE(ringHas(img, at(*canvas->cameraCenter(QStringLiteral("c3"))), int(14 * dpr), theme.color(u"ok")));
  EXPECT_TRUE(ringHas(img, at(*canvas->cameraCenter(QStringLiteral("c4"))), int(14 * dpr), theme.color(u"rec")));
  // 원 배지(캔버스 자리 +8 · −20, 14px): 상태색 바탕 + inv 기호 아이콘 — 이벤트 ev · 끊김 rec
  auto badge = [&](const QString& id, const QColor& bg) {
    const QPointF b = QPointF(*canvas->cameraCenter(id)) + QPointF(15, -13);
    bool has_bg = false, has_mark = false;
    for (int dx = -5; dx <= 5; ++dx)
      for (int dy = -5; dy <= 5; ++dy) {
        if (dx * dx + dy * dy > 25) continue;
        const QColor px = img.pixelColor(at(b + QPointF(dx, dy)));
        has_bg |= similar(px, bg, 20);
        has_mark |= similar(px, theme.color(u"inv"), 30);
      }
    return has_bg && has_mark;
  };
  EXPECT_TRUE(badge(QStringLiteral("c1"), theme.color(u"ev")));
  EXPECT_TRUE(badge(QStringLiteral("c4"), theme.color(u"rec")));
  EXPECT_FALSE(badge(QStringLiteral("c3"), theme.color(u"ev")));  // 정상은 배지 없음
  // 오른쪽 목록 — 지도에 없는 카메라도 보인다
  auto* list = find<QListWidget>(p.get(), QStringLiteral("S17-02-list"));
  EXPECT_EQ(list->count(), 5);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S17-02-count"))->text(), QStringLiteral("5"));
  EXPECT_EQ(list->item(4)->text(), QStringLiteral("복도 DomeCam4"));
  EXPECT_EQ(sub(list, 4), QStringLiteral("지도에 없음"));
  // 행 오른쪽 작은 글 = 상태(이벤트 유형 · 끊김 · 알람), 기호 · 색은 kStatusRole
  for (int i = 0; i < list->count(); ++i) {
    const QString id = list->item(i)->data(Qt::UserRole).toString();
    if (id == QLatin1String("c1")) EXPECT_EQ(sub(list, i), QStringLiteral("모션"));  // 캔버스 "모션"(짧은 이름)
    if (id == QLatin1String("c4")) EXPECT_EQ(sub(list, i), QStringLiteral("끊김"));
    if (id == QLatin1String("c2")) EXPECT_EQ(sub(list, i), QStringLiteral("알람"));
  }
  // 하위 지역(정문)은 평면도 핫스팟이 덮으므로 목록 칸은 숨긴다
  EXPECT_FALSE(find(p.get(), QStringLiteral("S17-03"))->isVisible());
  // 끌면 카메라 MIME(그리드가 받는다)
  std::unique_ptr<QMimeData> mime(list->model()->mimeData({list->model()->index(0, 0)}));
  ASSERT_NE(mime, nullptr);
  EXPECT_EQ(layout::parseCameraMime(mime.get()), (QStringList{list->item(0)->data(Qt::UserRole).toString()}));
  // 시야각 끄기
  find<QPushButton>(p.get(), QStringLiteral("S17-01-cones"))->click();
  const QImage off = canvas->grab().toImage();
  EXPECT_TRUE(similar(off.pixelColor(at(canvas->toWidget(QPointF(0.1, 0.8)) + QPointF(60, 0))), kPlanColor, 12));
  // 확대
  const QRectF before = canvas->planRect();
  click(find<QPushButton>(p.get(), QStringLiteral("S17-01-zoom-in")), {5, 5});
  EXPECT_GT(canvas->planRect().width(), before.width());
  click(find<QPushButton>(p.get(), QStringLiteral("S17-01-zoom-fit")), {5, 5});
  EXPECT_EQ(canvas->planRect(), before);
}

TEST_F(EmapTest, HierarchyNavigation) {
  auto p = f1Page();
  // 층 단추: 부모 + 형제
  auto* floor_campus = find<QAbstractButton>(p.get(), QStringLiteral("S17-01-floor-campus"));
  EXPECT_TRUE(floor_campus->isVisible());
  EXPECT_FALSE(floor_campus->isChecked());
  auto* floor_f2 = find<QAbstractButton>(p.get(), QStringLiteral("S17-01-floor-f2"));
  EXPECT_TRUE(waitUntil([&] { return floor_f2->isVisible(); }, kWaitMs));
  EXPECT_FALSE(floor_f2->isChecked());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S17-01-floor-f1"))->isChecked());
  // f.pick(go): 보던 층(f1)을 다시 누르면 sel 유지, 다른 지도로 가면 sel = '', 돌아와도 비어 있다(캔버스 sel: v === 'f1' ? s.sel : '')
  p->selectCamera(QStringLiteral("c1"));
  find<QAbstractButton>(p.get(), QStringLiteral("S17-01-floor-f1"))->click();
  EXPECT_EQ(p->currentMap(), QStringLiteral("f1"));
  EXPECT_EQ(p->previewCamera(), QStringLiteral("c1"));
  EXPECT_TRUE(find(p.get(), QStringLiteral("S17-04"))->isVisible());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S17-01-floor-f1"))->isChecked());
  find<QAbstractButton>(p.get(), QStringLiteral("S17-01-floor-campus"))->click();
  ASSERT_EQ(p->currentMap(), QStringLiteral("campus"));
  EXPECT_TRUE(p->previewCamera().isEmpty());
  EXPECT_TRUE(p->canvas()->selected().isEmpty());
  // 캠퍼스(최상위)에도 층 단추가 있다(캔버스 캠퍼스 보기) — 캠퍼스 켬
  EXPECT_TRUE(find(p.get(), QStringLiteral("S17-01-floors"))->isVisible());
  EXPECT_TRUE(find<QAbstractButton>(p.get(), QStringLiteral("S17-01-floor-campus"))->isChecked());
  find<QAbstractButton>(p.get(), QStringLiteral("S17-01-floor-f1"))->click();
  ASSERT_EQ(p->currentMap(), QStringLiteral("f1"));
  EXPECT_TRUE(p->previewCamera().isEmpty());
  EXPECT_FALSE(find(p.get(), QStringLiteral("S17-04"))->isVisible());
  // 핫스팟 → 하위 지도
  const auto spot = p->canvas()->spotRect(QStringLiteral("gate"));
  ASSERT_TRUE(spot.has_value());
  click(p->canvas(), spot->center());
  ASSERT_EQ(p->currentMap(), QStringLiteral("gate"));
  // 평면도 · 놓인 카메라 · 하위가 없다 → 판 안 빈 상태(평면도 없음 + [평면도 올리기])
  EXPECT_EQ(mapState(p.get()), MapStateView::State::Empty);
  EXPECT_EQ(p->mapState()->property("screenState").toString(), QStringLiteral("empty"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S17-01-state-title"))->text(), QStringLiteral("평면도 없음 · 정문 구역"));
  EXPECT_TRUE(find<QPushButton>(p.get(), QStringLiteral("S17-01-state-action"))->isEnabled());
  EXPECT_FALSE(find(p.get(), QStringLiteral("S17-legend"))->isVisible());  // 범례 · 확대는 판 상태와 함께 숨김
  auto* gate_list = find<QListWidget>(p.get(), QStringLiteral("S17-02-list"));
  ASSERT_EQ(gate_list->count(), 1);
  EXPECT_EQ(sub(gate_list, 0), QString());  // 평면도가 없는 지도에는 "지도에 없음" 을 붙이지 않는다(캔버스 f2 목록)
  auto* up =find<QPushButton>(p.get(), QStringLiteral("S17-01-up"));
  ASSERT_TRUE(up->isVisible());
  up->click();
  EXPECT_EQ(p->currentMap(), QStringLiteral("f1"));
  EXPECT_EQ(mapState(p.get()), MapStateView::State::Ready);  // 받은 평면도는 다시 받지 않는다
  EXPECT_TRUE(find(p.get(), QStringLiteral("S17-legend"))->isVisible());
  // 층 단추 = 형제 지도
  find<QAbstractButton>(p.get(), QStringLiteral("S17-01-floor-f2"))->click();
  EXPECT_TRUE(waitUntil([&] { return p->currentMap() == QLatin1String("f2"); }, kWaitMs));
  // 하위 지역 목록 — 평면도가 있어도 핫스팟이 덮지 않은 하위가 있으면 보인다(서버 핫스팟을 지운다)
  maps_["f1"]["hotspots"] = json::array();
  p->reload();
  ASSERT_TRUE(waitUntil([&] { return p->loaded() && p->currentMap() == QLatin1String("f2"); }, kWaitMs));
  p->openMap(QStringLiteral("f1"));
  auto* subs = find<QListWidget>(p.get(), QStringLiteral("S17-03-list"));
  ASSERT_TRUE(waitUntil([&] { return subs->count() == 1 && find(p.get(), QStringLiteral("S17-03"))->isVisible(); }, kWaitMs));
  emit subs->itemClicked(subs->item(0));
  EXPECT_TRUE(waitUntil([&] { return p->currentMap() == QLatin1String("gate"); }, kWaitMs));
}

TEST_F(EmapTest, PreviewAndIntents) {
  auto p = f1Page();
  QSignalSpy spy(p.get(), &EmapPage::intentRequested);
  click(p->canvas(), *p->canvas()->cameraCenter(QStringLiteral("c1")));
  ASSERT_EQ(p->previewCamera(), QStringLiteral("c1"));
  auto* preview = find<QWidget>(p.get(), QStringLiteral("S17-04"));
  EXPECT_TRUE(preview->isVisible());
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S17-04-name"))->text(), QStringLiteral("로비 DomeCam1"));
  // 상태 줄 = 기호 아이콘(이벤트 flag — 범례 · 목록 · 배지와 같음) + 라이브와 같은 긴 이름
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S17-04-status"))->text().startsWith(QStringLiteral("모션 감지 ")));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S17-04-status"))->text().endsWith(QStringLiteral(" · 미확인")));
  auto* status_icon = find<QLabel>(p.get(), QStringLiteral("S17-04-status-icon"));
  EXPECT_EQ(Status(status_icon->property("statusIcon").toInt()), Status::Event);
  EXPECT_FALSE(status_icon->pixmap().isNull());
  EXPECT_EQ(p->canvas()->selected(), QStringLiteral("c1"));
  find<QPushButton>(p.get(), QStringLiteral("S17-04-live"))->click();
  find<QPushButton>(p.get(), QStringLiteral("S17-04-playback"))->click();
  ASSERT_EQ(spy.size(), 2);
  EXPECT_EQ(spy[0][0].toString(), QStringLiteral("live.focusCamera"));
  EXPECT_EQ(spy[0][1].toMap().value(QStringLiteral("camera")).toString(), QStringLiteral("c1"));
  EXPECT_EQ(spy[1][0].toString(), QStringLiteral("playback.open"));
  const QVariantMap args = spy[1][1].toMap();
  EXPECT_EQ(args.value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("c1")});
  EXPECT_EQ(args.value(QStringLiteral("at_us")).toLongLong(), kNow - 60'000'000 - 5'000'000);  // 이벤트 5초 전
  // 끊긴 카메라 — 영상 자리에 신호 없음
  click(p->canvas(), *p->canvas()->cameraCenter(QStringLiteral("c4")));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S17-04-video-text"))->text(), QStringLiteral("신호 없음"));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S17-04-video-icon"))->isVisible());  // ✕ 기호 아이콘
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S17-04-status"))->text(), QStringLiteral("연결 끊김"));
  EXPECT_EQ(Status(find<QLabel>(p.get(), QStringLiteral("S17-04-status-icon"))->property("statusIcon").toInt()),
            Status::Offline);
  // 목록 클릭도 미리보기, 빈 곳 클릭은 닫기
  auto* list = find<QListWidget>(p.get(), QStringLiteral("S17-02-list"));
  const QString third = list->item(2)->data(Qt::UserRole).toString();
  emit list->itemClicked(list->item(2));
  EXPECT_TRUE(waitUntil([&] { return p->previewCamera() == third; }, kWaitMs));
  EXPECT_NE(p->findChild<QWidget*>(QStringLiteral("S17-02-list-row-2")), nullptr);  // E2E 가 누르는 행 자리표
  click(p->canvas(), p->canvas()->toWidget(QPointF(0.8, 0.95)).toPoint());
  EXPECT_TRUE(p->previewCamera().isEmpty());
  EXPECT_FALSE(preview->isVisible());
  // 놓이지 않은 카메라로 focus — 지도 · 목록은 그대로, 미리보기는 열린다
  p->focusCamera(QStringLiteral("g1"));
  EXPECT_EQ(p->currentMap(), QStringLiteral("gate"));
  EXPECT_EQ(p->previewCamera(), QStringLiteral("g1"));
}

TEST_F(EmapTest, BlinkFollowsToggleAndReducedMotion) {
  auto p = f1Page();
  EXPECT_TRUE(p->canvas()->blinking());
  EXPECT_TRUE(p->canvas()->property("blinking").toBool());
  find<QPushButton>(p.get(), QStringLiteral("S17-01-blink"))->click();
  EXPECT_FALSE(p->canvas()->blinking());
  p.reset();
  auto r = f1Page(nullptr, /*reduced=*/true);
  EXPECT_FALSE(r->canvas()->blinking());  // 동작 줄이기면 깜박이지 않는다(고리는 늘 보인다)
  const QImage img = r->canvas()->grab().toImage();
  const qreal dpr = img.devicePixelRatio();
  EXPECT_TRUE(ringHas(img, (QPointF(*r->canvas()->cameraCenter(QStringLiteral("c1"))) * dpr).toPoint(), int(18 * dpr),
                      ui::ThemeManager::instance().color(u"ev")));
}

TEST_F(EmapTest, EditDropMoveConeAndSave) {
  auto p = f1Page();
  auto* edit = find<QPushButton>(p.get(), QStringLiteral("S17-05-edit"));
  ASSERT_TRUE(edit->isEnabled());
  edit->click();
  ASSERT_TRUE(p->editing());
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S17-05"))->isVisible());
  EXPECT_TRUE(p->canvas()->property("editing").toBool());
  // 캔버스 [저장]은 주 버튼 · 늘 켬 — 바꾼 것이 없으면 이유를 툴팁에
  auto* save_btn = find<QPushButton>(p.get(), QStringLiteral("S17-05-save"));
  EXPECT_TRUE(save_btn->isEnabled());
  EXPECT_EQ(save_btn->property("kind").toString(), QStringLiteral("primary"));
  EXPECT_EQ(save_btn->toolTip(), QStringLiteral("바꾼 내용이 없습니다 — 누르면 편집을 끝냅니다"));
  // 트리 · 목록에서 끌어 온 카메라(다른 지역 o1 포함)를 놓는다
  drop(p->canvas(), {QStringLiteral("c5"), QStringLiteral("o1")}, p->canvas()->toWidget(QPointF(0.7, 0.7)));
  ASSERT_EQ(p->draft().moved.size(), 2);
  EXPECT_NEAR(p->draft().moved[QStringLiteral("c5")].x(), 0.7, 0.01);
  EXPECT_TRUE(states(p.get()).contains(QStringLiteral("o1=ok")));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("dirty"));
  // 원을 끌어 옮긴다
  const QPoint from = *p->canvas()->cameraCenter(QStringLiteral("c3"));
  const QPoint to = p->canvas()->toWidget(QPointF(0.2, 0.9)).toPoint();
  QTest::mousePress(p->canvas(), Qt::LeftButton, {}, from);
  QMouseEvent move(QEvent::MouseMove, QPointF(to), p->canvas()->mapToGlobal(QPointF(to)), Qt::NoButton, Qt::LeftButton, {});
  QApplication::sendEvent(p->canvas(), &move);
  QTest::mouseRelease(p->canvas(), Qt::LeftButton, {}, to);
  ASSERT_TRUE(p->draft().moved.contains(QStringLiteral("c3")));
  EXPECT_NEAR(p->draft().moved[QStringLiteral("c3")].y(), 0.9, 0.01);
  // 방향 · 시야각(고른 카메라 = 방금 옮긴 c3)
  auto* dir = find<QSpinBox>(p.get(), QStringLiteral("S17-05-dir"));
  ASSERT_TRUE(dir->isEnabled());
  EXPECT_EQ(dir->value(), 0);
  dir->setValue(135);
  ASSERT_TRUE(p->draft().cones.contains(QStringLiteral("c3")));
  EXPECT_DOUBLE_EQ(p->draft().cones[QStringLiteral("c3")].dir_deg, 135);
  // 다른 지도로 가려 하면 막는다(초안 보호)
  p->openMap(QStringLiteral("f2"));
  EXPECT_EQ(p->currentMap(), QStringLiteral("f1"));

  find<QPushButton>(p.get(), QStringLiteral("S17-05-save"))->click();
  ASSERT_TRUE(waitUntil([&] { return !p->editing() && !p->busy() && saveState(p.get()) == QLatin1String("saved"); }, kWaitMs));
  EXPECT_EQ(cams_["c5"]["map_id"], "f1");
  EXPECT_NEAR(cams_["o1"]["map_x"].get<double>(), 0.73, 0.01);  // 두 번째는 조금 비켜 놓는다
  EXPECT_NEAR(cams_["c3"]["map_y"].get<double>(), 0.9, 0.01);
  bool found = false;
  for (const json& c : maps_["f1"]["cameras"])
    if (c["camera"] == "c3") found = c["dir_deg"].get<double>() == 135;
  EXPECT_TRUE(found);
  EXPECT_EQ(maps_["f1"]["hotspots"].size(), 1u);  // 핫스팟은 그대로 보낸다
  EXPECT_EQ(writes(), 4);
  ASSERT_TRUE(waitUntil([&] { return states(p.get()).contains(QStringLiteral("c5=ok")); }, kWaitMs));  // 다시 불러옴
}

TEST_F(EmapTest, SaveFailureKeepsDraftThenRetryOrDiscard) {
  auto p = f1Page();
  p->setEditing(true);
  p->placeCamera(QStringLiteral("c5"), QPointF(0.5, 0.5));
  p->setCone(QStringLiteral("c5"), Cone{90, 40, 0.2});
  put_status_ = 500;
  p->save();
  ASSERT_TRUE(waitUntil([&] { return p->saveFailed(); }, kWaitMs));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("failed"));
  auto* band = find<QWidget>(p.get(), QStringLiteral("S17-failed"));
  EXPECT_TRUE(band->isVisible());
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S17-failed-text"))->text().contains(QStringLiteral("NODE-A 응답 없음")));
  EXPECT_TRUE(p->editing());  // 편집 내용은 남는다
  EXPECT_EQ(p->draft().moved.size(), 1);
  EXPECT_TRUE(states(p.get()).contains(QStringLiteral("c5=ok")));
  // 다시 시도 → 남은 요청부터
  put_status_ = 200;
  find<QPushButton>(p.get(), QStringLiteral("S17-retry"))->click();
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QLatin1String("saved"); }, kWaitMs));
  EXPECT_FALSE(band->isVisible());
  EXPECT_EQ(cams_["c5"]["map_id"], "f1");

  // 버리기 — 서버 값으로 되돌린다
  p->setEditing(true);
  p->placeCamera(QStringLiteral("c1"), QPointF(0.05, 0.05));
  put_status_ = 503;
  p->save();
  ASSERT_TRUE(waitUntil([&] { return p->saveFailed(); }, kWaitMs));
  find<QPushButton>(p.get(), QStringLiteral("S17-discard"))->click();
  EXPECT_FALSE(p->editing());
  EXPECT_TRUE(p->draft().empty());
  ASSERT_TRUE(waitUntil([&] { return p->loaded() && !band->isVisible(); }, kWaitMs));
  EXPECT_DOUBLE_EQ(cams_["c1"]["map_x"].get<double>(), 0.6);
}

TEST_F(EmapTest, PlanUploadRejectsOver20MbAndUploads) {
  auto p = f1Page();
  p->setEditing(true);
  QTemporaryDir dir;
  // 21 MB — 읽지 않고 거부
  const QString big = dir.filePath(QStringLiteral("big.png"));
  {
    QFile f(big);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write(pngBytes(QSize(4, 4), Qt::white));
    f.resize(21LL * 1024 * 1024);
  }
  pick_ = big;
  find<QPushButton>(p.get(), QStringLiteral("S17-05-image"))->click();
  auto* err = find<QLabel>(p.get(), QStringLiteral("S17-05-image-error"));
  EXPECT_TRUE(err->isVisible());
  EXPECT_TRUE(err->text().contains(QStringLiteral("20 MB")));
  EXPECT_TRUE(err->text().contains(QStringLiteral("21.0 MB")));
  EXPECT_TRUE(p->draft().image.isEmpty());
  // 형식이 아니면 거부
  const QString txt = dir.filePath(QStringLiteral("plan.svg"));
  {
    QFile f(txt);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write("hello");
  }
  EXPECT_FALSE(p->loadPlanFile(txt));
  EXPECT_TRUE(err->text().contains(QStringLiteral("PNG · SVG")));
  // SVG 평면도
  const QString svg = dir.filePath(QStringLiteral("plan.svg"));
  {
    QFile f(svg);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write("<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"200\" height=\"100\"><rect width=\"200\" height=\"100\" "
            "fill=\"rgb(200,20,20)\"/></svg>");
  }
  pick_ = svg;
  find<QPushButton>(p.get(), QStringLiteral("S17-05-image"))->click();
  EXPECT_FALSE(err->isVisible());
  EXPECT_EQ(p->draft().image_type, QStringLiteral("image/svg+xml"));
  const QImage shown = p->canvas()->grab().toImage();
  EXPECT_TRUE(similar(shown.pixelColor((p->canvas()->toWidget(QPointF(0.8, 0.95)) * shown.devicePixelRatio()).toPoint()),
                   QColor(200, 20, 20), 12));
  p->save();
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QLatin1String("saved"); }, kWaitMs));
  EXPECT_EQ(maps_["f1"]["image"]["content_type"], "image/svg+xml");
  EXPECT_TRUE(images_["f1"].contains("<svg"));
  EXPECT_EQ(http_.requests("PUT", QStringLiteral("/api/v1/maps/f1/image")).size(), 1);
}

// S17 클라이언트 맞춤(서버 core2 529c): 평면도 경로(PUT /maps/{id}/image)는 아직 서버에 없다 — 404 는 그 부분만 서버 준비 중으로
// 두고 나머지(위치 · 부채꼴)는 저장한다. 다시 시도 띠로 남은 저장을 막지 않는다
TEST_F(EmapTest, PlanRouteMissingSavesRestAndMarksImagePending) {
  auto p = f1Page();
  http_.route("PUT", "/api/v1/maps/f1/image", [](const auto&) { return Response::error(404, QStringLiteral("not_found"), QStringLiteral("없는 경로")); });
  p->setEditing(true);
  QTemporaryDir dir;
  const QString png = dir.filePath(QStringLiteral("plan.png"));
  {
    QFile f(png);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write(pngBytes(QSize(8, 8), Qt::white));
  }
  ASSERT_TRUE(p->loadPlanFile(png));
  p->placeCamera(QStringLiteral("c5"), QPointF(0.5, 0.5));
  p->setCone(QStringLiteral("c5"), Cone{90, 40, 0.2});
  p->save();
  ASSERT_TRUE(waitUntil([&] { return !p->busy() && saveState(p.get()) == QLatin1String("saved"); }, kWaitMs)) << saveState(p.get()).toStdString();
  EXPECT_FALSE(p->saveFailed());
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S17-failed"))->isVisible());
  EXPECT_EQ(cams_["c5"]["map_id"], "f1");
  bool cone = false;
  for (const json& c : maps_["f1"]["cameras"])
    if (c["camera"] == "c5") cone = c["dir_deg"].get<double>() == 90;
  EXPECT_TRUE(cone);
  auto* toast = p->findChild<ui::kit::Toast*>();
  ASSERT_NE(toast, nullptr);
  // 다시 편집하면 평면도 올리기는 서버 준비 중
  p->setEditing(true);
  auto* image = find<QPushButton>(p.get(), QStringLiteral("S17-05-image"));
  EXPECT_FALSE(image->isEnabled());
  EXPECT_TRUE(image->toolTip().startsWith(QStringLiteral("서버 준비 중"))) << image->toolTip().toStdString();
}

// 리뷰 2629 MINOR: 평면도만 바꾼 저장이 그 평면도까지 빠지면 아무것도 저장되지 않았다 — 「저장됨」 이라 하지 않는다
TEST_F(EmapTest, PlanOnlySaveWithMissingRouteIsNotSaved) {
  auto p = f1Page();
  http_.route("PUT", "/api/v1/maps/f1/image", [](const auto&) { return Response::error(404, QStringLiteral("not_found"), QStringLiteral("없는 경로")); });
  p->setEditing(true);
  QTemporaryDir dir;
  const QString png = dir.filePath(QStringLiteral("plan.png"));
  {
    QFile f(png);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write(pngBytes(QSize(8, 8), Qt::white));
  }
  ASSERT_TRUE(p->loadPlanFile(png));
  p->save();
  ASSERT_TRUE(waitUntil([&] { return !p->busy() && !p->editing(); }, kWaitMs));
  EXPECT_NE(saveState(p.get()), QStringLiteral("saved"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S17-05-status"))->text(), QStringLiteral("평면도는 아직 올릴 수 없습니다"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S17-failed-text"))->textFormat(), Qt::PlainText);  // 서버 글이 든다
}

// S17 클라이언트 맞춤: 목록을 읽은 뒤의 PUT /maps/{id} 404 = 그 지역이 없어짐(다른 관리자가 지움 · 볼 수 없게 됨) —
// 다시 보내도 같다: 다시 시도 없이 까닭과 [변경 버리기]만
TEST_F(EmapTest, MapGoneAfterLoadOffersDiscardOnly) {
  auto p = f1Page();
  http_.route("PUT", "/api/v1/maps/f1", [](const auto&) { return Response::error(404, QStringLiteral("not_found"), QStringLiteral("지역이 없다")); });
  p->setEditing(true);
  p->setCone(QStringLiteral("c3"), Cone{45, 60, 0.2});
  p->save();
  ASSERT_TRUE(waitUntil([&] { return p->saveFailed(); }, kWaitMs));
  const QString text = find<QLabel>(p.get(), QStringLiteral("S17-failed-text"))->text();
  EXPECT_TRUE(text.contains(QStringLiteral("이 지역이 없거나 볼 권한이 없습니다"))) << text.toStdString();
  EXPECT_FALSE(text.contains(QStringLiteral("서버 준비 중"))) << text.toStdString();
  EXPECT_FALSE(find<QWidget>(p.get(), QStringLiteral("S17-retry"))->isVisible());
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S17-discard"))->isVisible());
  // 다음 실패(500)는 다시 시도가 다시 보인다
  find<QPushButton>(p.get(), QStringLiteral("S17-discard"))->click();
  ASSERT_TRUE(waitUntil([&] { return p->loaded() && !p->saveFailed(); }, kWaitMs));
  http_.route("PUT", "/api/v1/maps/f1", [](const auto&) { return Response::error(500, QStringLiteral("internal"), QStringLiteral("디스크")); });
  p->setEditing(true);
  p->setCone(QStringLiteral("c3"), Cone{50, 60, 0.2});
  p->save();
  ASSERT_TRUE(waitUntil([&] { return p->saveFailed(); }, kWaitMs));
  EXPECT_TRUE(find<QWidget>(p.get(), QStringLiteral("S17-retry"))->isVisible());
}

TEST_F(EmapTest, WithoutMapsApiPositionsStillWork) {
  maps_api_ = false;
  auto p = page();
  p->openMap(QStringLiteral("f1"));
  EXPECT_FALSE(p->mapsAvailable());
  auto* chip = find<QLabel>(p.get(), QStringLiteral("S17-01-plan"));
  EXPECT_TRUE(chip->isVisible());
  EXPECT_TRUE(chip->toolTip().contains(QStringLiteral("GET /api/v1/maps")));
  EXPECT_FALSE(p->canvas()->hasPlanImage());
  EXPECT_TRUE(states(p.get()).contains(QStringLiteral("c3=ok")));  // PRD map_x · map_y 로 그린다
  for (const auto& pin : p->canvas()->pins()) EXPECT_FALSE(pin.cone.has_value());
  EXPECT_FALSE(find<QPushButton>(p.get(), QStringLiteral("S17-01-cones"))->isEnabled());
  p->setEditing(true);
  auto* image = find<QPushButton>(p.get(), QStringLiteral("S17-05-image"));
  EXPECT_FALSE(image->isEnabled());
  EXPECT_TRUE(image->toolTip().startsWith(QStringLiteral("서버 준비 중")));
  EXPECT_FALSE(find<QSpinBox>(p.get(), QStringLiteral("S17-05-dir"))->isEnabled());
  p->placeCamera(QStringLiteral("c5"), QPointF(0.3, 0.3));
  p->save();
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QLatin1String("saved"); }, kWaitMs));
  EXPECT_EQ(writes(), 1);  // PUT /cameras/c5 만
  EXPECT_EQ(cams_["c5"]["map_id"], "f1");
}

TEST_F(EmapTest, ErrorStatesAndRetry) {
  regions_status_ = 500;
  auto p = std::make_unique<EmapPage>(EmapPage::Deps{&rest_, nullptr, nullptr, [] { return kNow; }, [] { return false; }, {}});
  p->resize(1200, 800);
  p->show();
  auto* state = pageState(p.get());
  ASSERT_TRUE(waitUntil([&] { return state->state() == SState::Error; }, kWaitMs));
  regions_status_ = 200;
  emit state->retryRequested();
  ASSERT_TRUE(waitUntil([&] { return state->state() == SState::Ready; }, kWaitMs));
  // 평면도 이미지: 불러오는 중(요청이 이벤트 루프에 있는 동안) → 오류(지도 · 원인 · 시도 n회) → [다시 시도]
  image_status_ = 500;
  p->openMap(QStringLiteral("f1"));
  EXPECT_EQ(mapState(p.get()), MapStateView::State::Loading);
  EXPECT_EQ(p->mapState()->property("screenState").toString(), QStringLiteral("loading"));
  ASSERT_TRUE(waitUntil([&] { return mapState(p.get()) == MapStateView::State::Error; }, kWaitMs));
  EXPECT_EQ(state->state(), SState::Ready);  // 화면 전체는 그대로 — 판 안만 오류
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S17-01-state-sub"))->text(),
            QStringLiteral("본관동 1층 · 디스크 오류 · 시도 1회"));
  find<QPushButton>(p.get(), QStringLiteral("S17-01-state-retry"))->click();
  EXPECT_EQ(mapState(p.get()), MapStateView::State::Loading);
  ASSERT_TRUE(waitUntil([&] { return mapState(p.get()) == MapStateView::State::Error; }, kWaitMs));
  EXPECT_TRUE(find<QLabel>(p.get(), QStringLiteral("S17-01-state-sub"))->text().endsWith(QStringLiteral("시도 2회")));
  image_status_ = 200;
  find<QPushButton>(p.get(), QStringLiteral("S17-01-state-retry"))->click();
  ASSERT_TRUE(waitUntil([&] { return p->canvas()->hasPlanImage() && mapState(p.get()) == MapStateView::State::Ready; },
                        kWaitMs));
  // 지역이 없으면 빈 상태 → 지역 · 그룹 열기
  regions_ = json::array();
  p->reload();
  ASSERT_TRUE(waitUntil([&] { return state->state() == SState::Empty; }, kWaitMs));
  QSignalSpy spy(p.get(), &EmapPage::intentRequested);
  emit state->actionRequested();
  ASSERT_EQ(spy.size(), 1);
  EXPECT_EQ(spy[0][1].toMap().value(QStringLiteral("page")).toString(), QStringLiteral("region_group"));
}

TEST_F(EmapTest, NoPermissionDisablesEditWithTooltip) {
  net::SessionManager session;  // 로그인 전 = 권한 없음
  auto p = f1Page(&session);
  auto* edit = find<QPushButton>(p.get(), QStringLiteral("S17-05-edit"));
  EXPECT_FALSE(edit->isEnabled());
  EXPECT_TRUE(edit->isVisible());  // 숨기지 않는다
  EXPECT_EQ(edit->toolTip(), ui::kit::permissionTooltip(QStringLiteral("camera.manage")));
  EXPECT_EQ(saveState(p.get()), QStringLiteral("readonly"));
  p->setEditing(true);
  EXPECT_FALSE(p->editing());
  p->placeCamera(QStringLiteral("c5"), QPointF(0.5, 0.5));
  EXPECT_TRUE(p->draft().empty());
  // 평면도 없는 지도의 빈 상태 — [평면도 올리기]는 숨기지 않고 비활성 + 권한 툴팁
  p->openMap(QStringLiteral("gate"));
  EXPECT_EQ(mapState(p.get()), MapStateView::State::Empty);
  auto* upload = find<QPushButton>(p.get(), QStringLiteral("S17-01-state-action"));
  EXPECT_TRUE(upload->isVisible());
  EXPECT_FALSE(upload->isEnabled());
  EXPECT_EQ(upload->toolTip(), ui::kit::permissionTooltip(QStringLiteral("camera.manage")));
  EXPECT_EQ(writes(), 0);

  // SSE — 이벤트 · 끊김 · 알람 처리
  p->openMap(QStringLiteral("f1"));
  emit session.sseEvent(net::SseEvent{QStringLiteral("camera_state"), {{"camera", "c3"}, {"state", "offline"}}, {}});
  EXPECT_TRUE(states(p.get()).contains(QStringLiteral("c3=offline")));
  emit session.sseEvent(net::SseEvent{QStringLiteral("alarm"), {{"id", "a1"}, {"state", "resolved"}}, {}});
  EXPECT_TRUE(states(p.get()).contains(QStringLiteral("c2=ok")));
  emit session.sseEvent(net::SseEvent{
      QStringLiteral("event"), {{"id", "e9"}, {"camera_id", "c2"}, {"type", "intrusion"}, {"start_us", kNow - 1'000'000}}, {}});
  EXPECT_TRUE(states(p.get()).contains(QStringLiteral("c2=event")));
}

// 와이어프레임 DCLogic 핸들러와 같은 상태 전환(문서 docs/designs/fidelity/s17-emap.md 의 핸들러 표)
TEST_F(EmapTest, WireframeHandlersToggleZoomCloseSel) {
  auto p = f1Page();
  EmapCanvas* canvas = p->canvas();
  // toggleCones: cones = !cones (켬 모양 = checked)
  auto* cones = find<QPushButton>(p.get(), QStringLiteral("S17-01-cones"));
  EXPECT_TRUE(cones->isChecked());
  EXPECT_TRUE(canvas->showCones());
  cones->click();
  EXPECT_FALSE(cones->isChecked());
  EXPECT_FALSE(canvas->showCones());
  cones->click();
  EXPECT_TRUE(canvas->showCones());
  // toggleBlink
  auto* blink = find<QPushButton>(p.get(), QStringLiteral("S17-01-blink"));
  EXPECT_TRUE(canvas->blinking());
  blink->click();
  EXPECT_FALSE(blink->isChecked());
  EXPECT_FALSE(canvas->blinking());
  blink->click();
  EXPECT_TRUE(canvas->blinking());
  // zoomIn: min(z + 0.25, 2) · zoomOut: max(z − 0.25, 0.75) · zoomFit: 1
  auto* in = find<QPushButton>(p.get(), QStringLiteral("S17-01-zoom-in"));
  auto* out = find<QPushButton>(p.get(), QStringLiteral("S17-01-zoom-out"));
  in->click();
  EXPECT_DOUBLE_EQ(canvas->zoom(), 1.25);
  for (int i = 0; i < 6; ++i) in->click();
  EXPECT_DOUBLE_EQ(canvas->zoom(), 2.0);
  for (int i = 0; i < 8; ++i) out->click();
  EXPECT_DOUBLE_EQ(canvas->zoom(), 0.75);
  find<QPushButton>(p.get(), QStringLiteral("S17-01-zoom-fit"))->click();
  EXPECT_DOUBLE_EQ(canvas->zoom(), 1.0);
  // 휠도 같은 걸음
  QWheelEvent wheel(QPointF(50, 50), canvas->mapToGlobal(QPointF(50, 50)), {}, QPoint(0, 120), Qt::NoButton, {},
                    Qt::NoScrollPhase, false);
  QApplication::sendEvent(canvas, &wheel);
  EXPECT_DOUBLE_EQ(canvas->zoom(), 1.25);
  // c.pick → sel = n, closeSel(✕) → sel = ''
  click(canvas, *canvas->cameraCenter(QStringLiteral("c3")));
  ASSERT_EQ(p->previewCamera(), QStringLiteral("c3"));
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S17-04-status"))->text(), QStringLiteral("정상"));
  EXPECT_EQ(Status(find<QLabel>(p.get(), QStringLiteral("S17-04-status-icon"))->property("statusIcon").toInt()), Status::Ok);
  EXPECT_EQ(find<QLabel>(p.get(), QStringLiteral("S17-04-clock"))->text(),
            ui::kit::formatTime(kNow, ui::kit::TimeFormat::Time));
  find<QPushButton>(p.get(), QStringLiteral("S17-04-close"))->click();
  EXPECT_TRUE(p->previewCamera().isEmpty());
  EXPECT_FALSE(find(p.get(), QStringLiteral("S17-04"))->isVisible());
  // 별도 창으로 분리(캔버스 링크 → MultiMonitor) = 창 배치 의도 — 모니터 수와 관계없이 늘 같다
  auto* detach = find<QPushButton>(p.get(), QStringLiteral("S17-detach"));
  EXPECT_TRUE(detach->isEnabled());
  EXPECT_EQ(detach->accessibleName(), QStringLiteral("별도 창으로 분리"));
  EXPECT_EQ(detach->toolTip(), QStringLiteral("별도 창으로 분리"));
  EXPECT_FALSE(detach->icon().isNull());
  QSignalSpy intents(p.get(), &EmapPage::intentRequested);
  detach->click();
  ASSERT_EQ(intents.size(), 1);
  EXPECT_EQ(intents[0][0].toString(), QStringLiteral("monitors.arrange"));
  EXPECT_EQ(intents[0][1].toMap().value(QStringLiteral("window")).toString(), QStringLiteral("emap"));
}

// toggleEdit 을 [저장]으로 — 바꾼 것이 없으면 요청 없이 편집만 끝낸다(캔버스 [저장] onClick = toggleEdit)
TEST_F(EmapTest, SaveWithoutChangesJustEndsEdit) {
  auto p = f1Page();
  p->setEditing(true);
  ASSERT_TRUE(p->editing());
  auto* save_btn = find<QPushButton>(p.get(), QStringLiteral("S17-05-save"));
  ASSERT_TRUE(save_btn->isEnabled());
  save_btn->click();
  EXPECT_FALSE(p->editing());
  EXPECT_FALSE(find(p.get(), QStringLiteral("S17-05"))->isVisible());
  EXPECT_EQ(writes(), 0);
  EXPECT_EQ(p->findChild<ui::kit::Toast*>(), nullptr);  // 버린 것이 없으니 되돌리기 토스트도 없다
  // 바꾼 것이 있으면 툴팁이 건수를 말한다
  p->setEditing(true);
  p->placeCamera(QStringLiteral("c5"), QPointF(0.4, 0.4));
  EXPECT_EQ(save_btn->toolTip(), QStringLiteral("바꾼 내용 1건을 저장합니다"));
}

// S17-05 부채꼴 손잡이: 끝을 끌면 방향 · 거리, 양옆을 끌면 시야각 — 초안 · 편집 칸 숫자가 함께 바뀐다
TEST_F(EmapTest, ConeHandlesSetDirectionRangeAndFov) {
  auto p = f1Page();
  EmapCanvas* canvas = p->canvas();
  using H = EmapCanvas::ConeHandle;
  // 보기 모드에는 손잡이가 없다(끌면 그리드로 끌기)
  p->setEditing(true);
  click(canvas, *canvas->cameraCenter(QStringLiteral("c3")));  // 편집 중 원 클릭 = 고르기
  ASSERT_EQ(canvas->selected(), QStringLiteral("c3"));
  const QPointF c(*canvas->cameraCenter(QStringLiteral("c3")));
  const double side = std::max(canvas->planRect().width(), canvas->planRect().height());
  // 놓는 자리는 소수 좌표 그대로(정수로 반올림하면 각이 0.5° 씩 흔들린다)
  auto drag = [&](QPoint from, QPointF to) {
    QTest::mousePress(canvas, Qt::LeftButton, {}, from);
    QMouseEvent move(QEvent::MouseMove, to, canvas->mapToGlobal(to), Qt::NoButton, Qt::LeftButton, {});
    QApplication::sendEvent(canvas, &move);
    QMouseEvent release(QEvent::MouseButtonRelease, to, canvas->mapToGlobal(to), Qt::LeftButton, Qt::NoButton, {});
    QApplication::sendEvent(canvas, &release);
  };
  auto polar = [&](double deg, double r) {
    const double a = qDegreesToRadians(deg);
    return c + QPointF(std::cos(a), std::sin(a)) * r * side;
  };
  // 끝 손잡이 = 축 끝(c3: 0° · 거리 0.25)
  const auto tip = canvas->coneHandle(QStringLiteral("c3"), H::Tip);
  ASSERT_TRUE(tip.has_value());
  EXPECT_NEAR(tip->x(), c.x() + 0.25 * side, 2);
  EXPECT_NEAR(tip->y(), c.y(), 2);
  // 오른쪽 위(315°)로 0.15 — 방향 315 · 거리 0.15, 시야각은 그대로
  drag(*tip, polar(315, 0.15));
  ASSERT_TRUE(p->draft().cones.contains(QStringLiteral("c3")));
  EXPECT_DOUBLE_EQ(p->draft().cones[QStringLiteral("c3")].dir_deg, 315);
  EXPECT_DOUBLE_EQ(p->draft().cones[QStringLiteral("c3")].range, 0.15);
  EXPECT_DOUBLE_EQ(p->draft().cones[QStringLiteral("c3")].fov_deg, 90);
  EXPECT_EQ(find<QSpinBox>(p.get(), QStringLiteral("S17-05-dir"))->value(), 315);
  EXPECT_EQ(find<QSpinBox>(p.get(), QStringLiteral("S17-05-range"))->value(), 15);
  // 옆 손잡이(축 + 45°)를 축에서 30° 로 — 시야각 60
  const auto right = canvas->coneHandle(QStringLiteral("c3"), H::Right);
  ASSERT_TRUE(right.has_value());
  EXPECT_NEAR(QLineF(QPointF(*right), polar(0, 0.15 * std::sqrt(2.0))).length(), 0, 2);  // 삼각형 먼 변 끝
  drag(*right, polar(345, 0.15));
  EXPECT_DOUBLE_EQ(p->draft().cones[QStringLiteral("c3")].fov_deg, 60);
  EXPECT_DOUBLE_EQ(p->draft().cones[QStringLiteral("c3")].dir_deg, 315);
  EXPECT_EQ(find<QSpinBox>(p.get(), QStringLiteral("S17-05-fov"))->value(), 60);
  EXPECT_EQ(saveState(p.get()), QStringLiteral("dirty"));
  // 저장하면 지도 API 로 간다
  p->save();
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QLatin1String("saved"); }, kWaitMs));
  bool found = false;
  for (const json& cam : maps_["f1"]["cameras"])
    if (cam["camera"] == "c3") found = cam["dir_deg"].get<double>() == 315 && cam["fov_deg"].get<double>() == 60;
  EXPECT_TRUE(found);
}

// 손잡이는 편집 중 · 고른 카메라에만 — 다른 카메라를 고르면 c3 의 손잡이 자리를 끌어도 바뀌지 않는다
TEST_F(EmapTest, ConeHandlesOnlyForSelectedWhileEditing) {
  auto p = f1Page();
  EmapCanvas* canvas = p->canvas();
  const auto tip = canvas->coneHandle(QStringLiteral("c3"), EmapCanvas::ConeHandle::Tip);
  ASSERT_TRUE(tip.has_value());
  auto drag = [&](QPoint from, QPoint to) {
    QTest::mousePress(canvas, Qt::LeftButton, {}, from);
    QMouseEvent move(QEvent::MouseMove, QPointF(to), canvas->mapToGlobal(QPointF(to)), Qt::NoButton, Qt::LeftButton, {});
    QApplication::sendEvent(canvas, &move);
    QTest::mouseRelease(canvas, Qt::LeftButton, {}, to);
  };
  // 보기 모드: 고른 카메라라도 손잡이 없음
  p->selectCamera(QStringLiteral("c3"));
  drag(*tip, *tip + QPoint(0, 40));
  EXPECT_TRUE(p->draft().empty());
  // 편집 중 · c1 을 고름 → c3 손잡이 자리는 빈 판
  p->setEditing(true);
  click(canvas, *canvas->cameraCenter(QStringLiteral("c1")));
  ASSERT_EQ(canvas->selected(), QStringLiteral("c1"));
  drag(*tip, *tip + QPoint(0, 40));
  EXPECT_FALSE(p->draft().cones.contains(QStringLiteral("c3")));
}

TEST_F(EmapTest, BlinkStopsAfterTenSecondsRingStays) {
  auto p = page();
  qint64 clock = 1'000'000;
  p->canvas()->setClock([&] { return clock; });
  p->openMap(QStringLiteral("f1"));
  ASSERT_TRUE(waitUntil([&] {
    return states(p.get()).contains(QStringLiteral("c1=event")) && p->canvas()->hasPlanImage() &&
           mapState(p.get()) == MapStateView::State::Ready;
  }, kWaitMs));
  EXPECT_TRUE(p->canvas()->blinking());
  clock += EmapCanvas::kBlinkLimitMs - 1;
  EXPECT_TRUE(p->canvas()->blinking());
  clock += 2;
  EXPECT_FALSE(p->canvas()->blinking());  // 1Hz · 최대 10초(디자인 시스템 6절)
  // 깜박임이 끝나도 고리는 남는다
  const QImage img = p->canvas()->grab().toImage();
  const qreal dpr = img.devicePixelRatio();
  EXPECT_TRUE(ringHas(img, (QPointF(*p->canvas()->cameraCenter(QStringLiteral("c1"))) * dpr).toPoint(), int(18 * dpr),
                      ui::ThemeManager::instance().color(u"ev")));
}

TEST_F(EmapTest, EditToggleOffAndCancelDiscardWithUndoToast) {
  auto p = f1Page();
  auto* edit = find<QPushButton>(p.get(), QStringLiteral("S17-05-edit"));
  // toggleEdit: edit = !edit, 글 = 편집 ↔ 편집 중
  edit->click();
  ASSERT_TRUE(p->editing());
  EXPECT_EQ(edit->text(), QStringLiteral("편집 중"));
  EXPECT_TRUE(edit->isChecked());
  edit->click();
  EXPECT_FALSE(p->editing());
  EXPECT_EQ(edit->text(), QStringLiteral("편집"));
  EXPECT_EQ(p->findChild<ui::kit::Toast*>(), nullptr);  // 바꾼 것이 없으면 토스트 없음
  // 바꾼 것이 있으면 버리고 10초 되돌리기
  edit->click();
  p->placeCamera(QStringLiteral("c5"), QPointF(0.4, 0.4));
  ASSERT_EQ(p->draft().count(), 1);
  edit->click();
  EXPECT_FALSE(p->editing());
  EXPECT_TRUE(p->draft().empty());
  auto* toast = p->findChild<ui::kit::Toast*>();
  ASSERT_NE(toast, nullptr);
  toast->undo();
  EXPECT_TRUE(p->editing());
  ASSERT_EQ(p->draft().count(), 1);
  EXPECT_NEAR(p->draft().moved[QStringLiteral("c5")].x(), 0.4, 1e-9);
  // [취소]도 같은 규칙
  find<QPushButton>(p.get(), QStringLiteral("S17-05-cancel"))->click();
  EXPECT_FALSE(p->editing());
  EXPECT_TRUE(p->draft().empty());
  EXPECT_EQ(writes(), 0);
  // 평면도 없음 카드의 [평면도 올리기](startEdit) → 편집
  p->openMap(QStringLiteral("gate"));
  ASSERT_EQ(mapState(p.get()), MapStateView::State::Empty);
  find<QPushButton>(p.get(), QStringLiteral("S17-01-state-action"))->click();
  EXPECT_TRUE(p->editing());
  EXPECT_EQ(mapState(p.get()), MapStateView::State::Ready);  // 편집 중에는 판을 보인다
}

TEST_F(EmapTest, DrawHotspotForChildRegionAndSave) {
  maps_["f1"]["hotspots"] = json::array();
  auto p = f1Page();
  EXPECT_EQ(p->canvas()->property("hotspotCount").toInt(), 0);
  p->setEditing(true);
  auto* draw = find<QPushButton>(p.get(), QStringLiteral("S17-05-draw"));
  ASSERT_TRUE(draw->isEnabled());
  auto* region = find<QComboBox>(p.get(), QStringLiteral("S17-05-region"));
  ASSERT_EQ(region->count(), 1);
  EXPECT_EQ(region->currentData().toString(), QStringLiteral("gate"));
  draw->click();
  EXPECT_TRUE(p->canvas()->drawMode());
  // 판에서 영역 끌기
  EmapCanvas* canvas = p->canvas();
  const QPoint from = canvas->toWidget(QPointF(0.1, 0.6)).toPoint(), to = canvas->toWidget(QPointF(0.3, 0.8)).toPoint();
  QTest::mousePress(canvas, Qt::LeftButton, {}, from);
  QMouseEvent move(QEvent::MouseMove, QPointF(to), canvas->mapToGlobal(QPointF(to)), Qt::NoButton, Qt::LeftButton, {});
  QApplication::sendEvent(canvas, &move);
  QTest::mouseRelease(canvas, Qt::LeftButton, {}, to);
  EXPECT_FALSE(canvas->drawMode());  // 한 번 그리면 끈다
  ASSERT_TRUE(p->draft().hotspots.contains(QStringLiteral("gate")));
  const QRectF r = p->draft().hotspots[QStringLiteral("gate")];
  EXPECT_NEAR(r.x(), 0.1, 0.01);
  EXPECT_NEAR(r.bottom(), 0.8, 0.01);
  EXPECT_EQ(canvas->property("hotspotCount").toInt(), 1);
  p->save();
  ASSERT_TRUE(waitUntil([&] { return saveState(p.get()) == QLatin1String("saved"); }, kWaitMs));
  ASSERT_EQ(maps_["f1"]["hotspots"].size(), 1u);
  EXPECT_EQ(maps_["f1"]["hotspots"][0]["region_id"], "gate");
  EXPECT_NEAR(maps_["f1"]["hotspots"][0]["w"].get<double>(), 0.2, 0.01);
}

TEST(EmapInstall, RegistersIntentAndToolWindow) {
  test::tempDataDir();
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
  FakeHttpServer http;
  ASSERT_TRUE(http.listen());
  http.route("GET", "/api/v1/regions", [](const auto&) {
    return Response::json(200, json::array({{{"id", "r1"}, {"parent_id", nullptr}, {"name", "본관"}, {"sort", 0}},
                                            {{"id", "r2"}, {"parent_id", nullptr}, {"name", "별관"}, {"sort", 1}}}));
  });
  http.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::json(200, json::array({{{"id", "k1"}, {"name", "별관 카메라"}, {"region_id", "r2"},
                                             {"map_id", "r2"}, {"map_x", 0.5}, {"map_y", 0.5}}}));
  });
  net::SessionManager session;
  session.rest()->setBaseUrl(http.url());
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{&session, session.rest(), nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installEmap(ctx);
  ASSERT_TRUE(host.hasIntent(QStringLiteral("emap.open")));
  EXPECT_EQ(window.toolWindow(QStringLiteral("emap")), nullptr);  // 처음 열 때 만든다
  host.invoke(QStringLiteral("emap.open"), {{QStringLiteral("camera"), QStringLiteral("k1")}});
  QWidget* w = window.toolWindow(QStringLiteral("emap"));
  ASSERT_NE(w, nullptr);
  auto* page = w->findChild<EmapPage*>(QStringLiteral("S17"));
  ASSERT_NE(page, nullptr);
  ASSERT_TRUE(waitUntil([&] { return page->previewCamera() == QLatin1String("k1"); }, kWaitMs));
  EXPECT_EQ(page->currentMap(), QStringLiteral("r2"));
  host.invoke(QStringLiteral("emap.open"), {{QStringLiteral("map_id"), QStringLiteral("r1")}});
  EXPECT_EQ(window.toolWindow(QStringLiteral("emap")), w);  // 같은 창
  EXPECT_EQ(page->currentMap(), QStringLiteral("r1"));
}
