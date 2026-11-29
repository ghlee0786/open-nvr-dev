// E-map(S17) 와이어프레임 대조 — 와이어프레임(docs/designs/wireframes/EMap.dc.html)과 같은 가짜 데이터
// (본관동 1층 평면도 · 카메라 5대 · 정문 구역 핫스팟 · 2층 평면도 없음 · 지하 B1 평면도 오류)로 화면을 1440×900 에 띄워
//   1) 캔버스와 같은 자리 · 글 · 상태 기호가 있는지 단언하고
//   2) NVR_TEST_GRAB_DIR=<폴더> 이면 상태마다 PNG 를 남긴다(scripts/e2e-compare.ps1 -Board EMap -Client <png> 로 나란히 본다).
// 도구 창(창 › E-map)에는 AppBar 가 없다 — 캔버스 위 72px(AppBar)는 빈 띠로 두어 아래 자리를 캔버스와 맞춘다.
#include <cmath>

#include <QApplication>
#include <QBuffer>
#include <QtMath>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFontDatabase>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QTest>
#include <QVBoxLayout>
#include <gtest/gtest.h>

#include "net/rest_client.h"
#include "screens/emap/emap_canvas.h"
#include "screens/emap/emap_page.h"
#include "screens/emap/emap_state_view.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::emap;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitUntil;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

constexpr int kWaitMs = 15000;
constexpr int kAppBar = 72;  // 캔버스의 AppBar(두 줄) 높이 — 도구 창에는 없다

qint64 todayAt(int h, int m, int s) {
  return QDateTime(QDate::currentDate(), QTime(h, m, s)).toMSecsSinceEpoch() * 1000;
}

// 오프스크린 플랫폼은 시스템 글꼴을 찾지 못한다 — 한글이 보이게 맑은 고딕 · Consolas 를 올린다(있으면)
void loadFonts() {
  static bool done = false;
  if (done) return;
  done = true;
  const QString dir = qEnvironmentVariable("WINDIR", QStringLiteral("C:/Windows")) + QStringLiteral("/Fonts/");
  for (const char* f : {"malgun.ttf", "malgunbd.ttf", "consola.ttf"})
    if (QFile::exists(dir + QLatin1String(f))) QFontDatabase::addApplicationFont(dir + QLatin1String(f));
}

// 와이어프레임의 평면도(방 · 복도 · 정문)를 그린 PNG — 지도 판(1112×740)과 같은 비율, 바깥은 투명
QByteArray planPng() {
  const QSize size(1112, 740);
  QImage img(size, QImage::Format_ARGB32_Premultiplied);
  img.fill(Qt::transparent);
  QPainter p(&img);
  auto& t = ui::ThemeManager::instance();
  auto rect = [&](double x, double y, double w, double h) {
    return QRectF(x * size.width(), y * size.height(), w * size.width(), h * size.height());
  };
  p.setPen(QPen(t.color(u"ln3"), 3));
  p.setBrush(t.color(u"tb"));
  p.drawRect(rect(0.05, 0.08, 0.90, 0.84));
  QFont font = ui::uiFont(ui::metrics::kTextSm);
  p.setFont(font);
  struct Room {
    double x, y, w, h;
    const char* name;
    int align;
  };
  for (const Room& r : {Room{0.05, 0.08, 0.30, 0.40, "101호", Qt::AlignLeft | Qt::AlignBottom},
                        Room{0.35, 0.08, 0.20, 0.40, "102호", Qt::AlignLeft | Qt::AlignBottom},
                        Room{0.55, 0.08, 0.40, 0.40, "1층 로비", Qt::AlignLeft | Qt::AlignBottom},
                        Room{0.05, 0.48, 0.90, 0.16, "복도", Qt::AlignLeft | Qt::AlignVCenter}}) {
    const QRectF box = rect(r.x, r.y, r.w, r.h);
    p.setPen(QPen(t.color(u"ln2"), 2));
    p.setBrush(Qt::NoBrush);
    p.drawRect(box);
    p.setPen(t.color(u"tx4"));
    p.drawText(box.adjusted(8, 8, -8, -8), r.align, QString::fromUtf8(r.name));
  }
  const QRectF gate = rect(0.30, 0.92, 0.16, 0.08);
  p.setPen(QPen(t.color(u"ln2"), 2, Qt::DashLine));
  p.drawLine(gate.topLeft(), gate.bottomLeft());
  p.drawLine(gate.topRight(), gate.bottomRight());
  p.drawLine(gate.bottomLeft(), gate.bottomRight());
  p.setPen(t.color(u"tx3"));
  p.drawText(gate, Qt::AlignCenter, QStringLiteral("정문 출입구"));
  p.end();
  QByteArray bytes;
  QBuffer buf(&bytes);
  buf.open(QIODevice::WriteOnly);
  img.save(&buf, "PNG");
  return bytes;
}

class EmapFidelity : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    loadFonts();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    const json regions = json::array({
        {{"id", "campus"}, {"parent_id", nullptr}, {"name", "캠퍼스"}, {"sort", 0}},
        {{"id", "main"}, {"parent_id", "campus"}, {"name", "본관동"}, {"sort", 0}},
        {{"id", "annex"}, {"parent_id", "campus"}, {"name", "별관동"}, {"sort", 1}},
        {{"id", "park"}, {"parent_id", "campus"}, {"name", "주차장"}, {"sort", 2}},
        {{"id", "f1"}, {"parent_id", "main"}, {"name", "1층"}, {"sort", 0}},
        {{"id", "f2"}, {"parent_id", "main"}, {"name", "2층"}, {"sort", 1}},
        {{"id", "b1"}, {"parent_id", "main"}, {"name", "지하 B1"}, {"sort", 2}},
        {{"id", "gate"}, {"parent_id", "f1"}, {"name", "정문 구역"}, {"sort", 0}},
    });
    auto cam = [](const char* id, const char* name, const char* region, json map = nullptr, double x = 0, double y = 0) {
      json c = {{"id", id}, {"name", name}, {"region_id", region}, {"map_id", map}};
      if (!map.is_null()) {
        c["map_x"] = x;
        c["map_y"] = y;
      }
      return c;
    };
    json cams = json::array({
        cam("c1", "로비 DomeCam1", "f1", "f1", 0.60, 0.42),
        cam("c2", "로비 DomeCam2", "f1", "f1", 0.90, 0.14),
        cam("c3", "BulletCam1", "f1", "f1", 0.08, 0.12),
        cam("c4", "DomeCam3", "f1", "f1", 0.52, 0.12),
        cam("c5", "복도 DomeCam4", "f1", "f1", 0.92, 0.56),
        cam("g1", "정문 PTZ-01", "gate"), cam("g2", "정문 BulletCam2", "gate"), cam("g3", "정문 BulletCam3", "gate"),
        cam("g4", "정문 DomeCam9", "gate"),
        cam("s1", "2층 DomeCam5", "f2"), cam("s2", "2층 복도 DomeCam6", "f2"), cam("s3", "회의실 DomeCam7", "f2"),
        cam("b1c", "지하 DomeCam8", "b1"), cam("a1", "별관 BulletCam5", "annex"), cam("p1", "주차장 PTZ-02", "park"),
    });
    cams[3]["conn_state"] = "offline";
    // 설치 자리(PRD cameras.description) — 캔버스 목록 오른쪽 "101호"(DomeCam3 은 끊김이 앞선다)
    cams[2]["description"] = "101호";
    cams[3]["description"] = "102호";
    // 부채꼴: 캔버스 SVG(길이 120 · 반각 18°)와 같은 방향 — CSS rotate 는 시계 방향
    auto cone = [](const char* id, double dir) {
      return json{{"camera", id}, {"dir_deg", dir}, {"fov_deg", 37}, {"range", 0.108}};
    };
    const json maps = json::array({
        {{"id", "f1"},
         {"image", {{"content_type", "image/png"}, {"bytes", 1}}},
         {"cameras", {cone("c1", 300), cone("c2", 140), cone("c3", 45), cone("c4", 120), cone("c5", 180)}},
         {"hotspots", {{{"region_id", "gate"}, {"x", 0.08}, {"y", 0.68}, {"w", 0.22}, {"h", 0.20}}}}},
        {{"id", "b1"}, {"image", {{"content_type", "image/png"}, {"bytes", 1}}}},
        {{"id", "park"}, {"image", {{"content_type", "image/png"}, {"bytes", 1}}}},  // 캔버스 주차장 "카메라 4"(평면도 있음)
    });
    plan_ = planPng();
    http_.route("GET", "/api/v1/regions", [regions](const auto&) { return Response::json(200, regions); });
    http_.route("GET", "/api/v1/cameras", [cams](const auto&) { return Response::json(200, cams); });
    http_.route("GET", "/api/v1/maps", [maps](const auto&) { return Response::json(200, maps); });
    http_.route("GET", "/api/v1/maps/", [this](const FakeHttpServer::Request& req) {
      if (req.path.contains(QStringLiteral("/b1/")))
        return Response::error(503, QStringLiteral("unavailable"), QStringLiteral("서버 응답 없음"));
      return Response::json(200, {{"content_type", "image/png"}, {"data_base64", plan_.toBase64().toStdString()}});
    }, true);
    const qint64 at = todayAt(14, 32, 7);
    http_.route("GET", "/api/v1/events", [at](const auto&) {
      // 서버 꼴(playback/routes.cpp listEvents): {events, next_cursor}(U-054 K2 ⑧)
      return Response::json(200, {{"events", json::array({{{"id", "e1"}, {"camera_id", "c1"}, {"type", "motion"}, {"start_us", at},
                                                          {"severity", 2}}})},
                                  {"next_cursor", nullptr}});
    });
    http_.route("GET", "/api/v1/alarms", [](const auto&) { return Response::json(200, json::array()); });
    rest_.setBaseUrl(http_.url());

    // 1440×900 창 = AppBar 자리(빈 띠) + E-map
    frame_ = std::make_unique<QWidget>();
    frame_->setObjectName(QStringLiteral("emap"));
    ui::kit::setThemedStyle(frame_.get(), QStringLiteral("QWidget#emapAppBarSlot { background: {{ch}}; }"));
    auto* col = new QVBoxLayout(frame_.get());
    col->setContentsMargins(0, 0, 0, 0);
    col->setSpacing(0);
    auto* slot = new QWidget(frame_.get());
    slot->setObjectName(QStringLiteral("emapAppBarSlot"));
    slot->setAttribute(Qt::WA_StyledBackground);
    slot->setFixedHeight(kAppBar);
    col->addWidget(slot);
    EmapPage::Deps d;
    d.rest = &rest_;
    d.now = [] { return todayAt(14, 32, 9); };
    d.reduced_motion = [] { return false; };
    page_ = new EmapPage(std::move(d), frame_.get());
    col->addWidget(page_, 1);
    frame_->resize(1440, 900);
    frame_->show();
    ASSERT_TRUE(waitUntil([&] { return page_->loaded(); }, kWaitMs));
  }

  void openF1() {
    page_->openMap(QStringLiteral("f1"));
    ASSERT_TRUE(waitUntil([&] { return page_->canvas()->hasPlanImage(); }, kWaitMs));
    ASSERT_TRUE(waitUntil([&] { return states().contains(QStringLiteral("c1=event")); }, kWaitMs));
  }
  QStringList states() const { return page_->canvas()->property("cameraStates").toStringList(); }
  ui::kit::ScreenState* mapState() const { return page_->findChild<ui::kit::ScreenState*>(QStringLiteral("S17-state")); }
  MapStateView::State plan() const { return page_->mapState()->state(); }
  template <class T = QWidget>
  T* find(const QString& name) const {
    T* w = page_->findChild<T*>(name);
    EXPECT_NE(w, nullptr) << name.toStdString();
    return w;
  }
  void grab(const QString& name) {
    const QString dir = qEnvironmentVariable("NVR_TEST_GRAB_DIR");
    if (dir.isEmpty()) return;
    QDir().mkpath(dir);
    QApplication::processEvents();
    EXPECT_TRUE(frame_->grab().save(dir + QStringLiteral("/emap-") + name + QStringLiteral(".png")));
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  QByteArray plan_;
  std::unique_ptr<QWidget> frame_;
  EmapPage* page_ = nullptr;
};

}  // namespace

// 캔버스 처음 상태: 본관동 1층 · 1번(로비 DomeCam1, 모션 이벤트) 미리보기 · 시야각 · 깜박임 켬
TEST_F(EmapFidelity, F1PlanWithPreview) {
  openF1();
  page_->selectCamera(QStringLiteral("c1"));
  // 도구줄(S17-01): 위치 경로 · 상위 지역 · 층 단추 · 켬 상태 토글
  EXPECT_EQ(find<QLabel>(QStringLiteral("S17-01-path"))->text(), QStringLiteral("캠퍼스 › 본관동 › 1층"));
  EXPECT_TRUE(find<QPushButton>(QStringLiteral("S17-01-up"))->isVisible());
  EXPECT_TRUE(find<QAbstractButton>(QStringLiteral("S17-01-floor-f1"))->isChecked());
  EXPECT_TRUE(find<QAbstractButton>(QStringLiteral("S17-01-floor-main"))->isVisible());
  EXPECT_TRUE(find<QPushButton>(QStringLiteral("S17-01-cones"))->isChecked());
  EXPECT_TRUE(find<QPushButton>(QStringLiteral("S17-01-blink"))->isChecked());
  EXPECT_EQ(find<QPushButton>(QStringLiteral("S17-05-edit"))->text(), QStringLiteral("편집"));
  EXPECT_TRUE(find(QStringLiteral("S17-01-floors"))->isVisible());
  // 별도 창으로 분리(캔버스 aria · title "별도 창으로 분리") — 30px 아이콘 고스트, 늘 켬
  auto* detach = find<QPushButton>(QStringLiteral("S17-detach"));
  EXPECT_TRUE(detach->isVisible());
  EXPECT_TRUE(detach->isEnabled());
  EXPECT_EQ(detach->accessibleName(), QStringLiteral("별도 창으로 분리"));
  EXPECT_EQ(detach->toolTip(), QStringLiteral("별도 창으로 분리"));
  EXPECT_EQ(detach->size(), QSize(30, 30));
  EXPECT_FALSE(detach->icon().isNull());
  // 상태(S17-02): 1 이벤트 · 4 끊김 · 나머지 정상
  QStringList st = states();
  st.sort();
  EXPECT_EQ(st, (QStringList{QStringLiteral("c1=event"), QStringLiteral("c2=ok"), QStringLiteral("c3=ok"),
                             QStringLiteral("c4=offline"), QStringLiteral("c5=ok")}));
  EXPECT_EQ(page_->canvas()->property("hotspotCount").toInt(), 1);  // 정문 구역(S17-03)
  // 미리보기(S17-04)
  EXPECT_TRUE(find(QStringLiteral("S17-04"))->isVisible());
  EXPECT_EQ(find<QLabel>(QStringLiteral("S17-04-name"))->text(), QStringLiteral("로비 DomeCam1"));
  EXPECT_EQ(find<QLabel>(QStringLiteral("S17-04-clock"))->text(), QStringLiteral("14:32:09"));
  // 캔버스 "! 모션 감지 14:32:07 · 미확인" — 기호는 아이콘(이벤트 flag, 범례 · 목록 · 원 배지와 같음), 글은 그 뒤
  EXPECT_EQ(find<QLabel>(QStringLiteral("S17-04-status"))->text(), QStringLiteral("모션 감지 14:32:07 · 미확인"));
  EXPECT_EQ(Status(find<QLabel>(QStringLiteral("S17-04-status-icon"))->property("statusIcon").toInt()), Status::Event);
  // 이름표(캔버스 "로비 DomeCam1 · ! 모션 14:32:07" · "DomeCam3 · ✕ 끊김") — 글 + 기호 아이콘
  for (const EmapCanvas::Pin& pin : page_->canvas()->pins()) {
    if (pin.id == QLatin1String("c1")) EXPECT_EQ(pin.note, QStringLiteral("모션 14:32:07"));
    if (pin.id == QLatin1String("c4")) EXPECT_EQ(pin.note, QStringLiteral("끊김"));
  }
  // 오른쪽 목록: 제목 · 수 · 하위 지도 칸은 핫스팟이 다 덮으면 숨긴다
  EXPECT_EQ(find<QLabel>(QStringLiteral("S17-02-count"))->text(), QStringLiteral("5"));
  EXPECT_FALSE(find(QStringLiteral("S17-03"))->isVisible());
  auto* list = find<QListWidget>(QStringLiteral("S17-02-list"));
  ASSERT_EQ(list->count(), 5);
  // 행 = 기호 · 이름 · 오른쪽 작은 글(캔버스: 로비 DomeCam1 … 모션, BulletCam1 … 101호, DomeCam3 … 끊김). 고른 행은 선택.
  QMap<QString, QListWidgetItem*> rows;
  for (int i = 0; i < list->count(); ++i) rows.insert(list->item(i)->data(Qt::UserRole).toString(), list->item(i));
  EXPECT_EQ(rows[QStringLiteral("c1")]->text(), QStringLiteral("로비 DomeCam1"));
  EXPECT_EQ(rows[QStringLiteral("c1")]->data(Qt::UserRole + 1).toString(), QStringLiteral("모션"));
  EXPECT_EQ(rows[QStringLiteral("c3")]->data(Qt::UserRole + 1).toString(), QStringLiteral("101호"));
  EXPECT_EQ(rows[QStringLiteral("c4")]->data(Qt::UserRole + 1).toString(), QStringLiteral("끊김"));
  EXPECT_TRUE(rows[QStringLiteral("c2")]->data(Qt::UserRole + 1).toString().isEmpty());
  EXPECT_TRUE(rows[QStringLiteral("c1")]->isSelected());
  // 범례(왼쪽 아래): 정상 · 이벤트 · 끊김 · 알람(기호 아이콘) · 시야각(acb 바탕 · ac 테두리 14×8 견본) + ?
  auto* legend = find(QStringLiteral("S17-legend"));
  EXPECT_TRUE(legend->isVisible());
  QStringList words;
  int icons = 0;
  for (QLabel* l : legend->findChildren<QLabel*>()) {
    if (l->property("statusIcon").isValid()) icons += l->pixmap().isNull() ? 0 : 1;
    else if (!l->text().isEmpty()) words << l->text();
  }
  EXPECT_EQ(icons, 4);
  EXPECT_EQ(words, (QStringList{QStringLiteral("정상"), QStringLiteral("이벤트"), QStringLiteral("끊김"), QStringLiteral("알람"),
                                QStringLiteral("시야각")}));
  auto* swatch = find(QStringLiteral("S17-legend-cone"));
  EXPECT_TRUE(swatch->isVisible());
  EXPECT_EQ(swatch->size(), QSize(14, 8));
  EXPECT_LT(legend->geometry().left(), 20);  // 왼쪽 아래
  EXPECT_GT(legend->geometry().bottom(), page_->canvas()->height() - 20);
  grab(QStringLiteral("f1"));
}

// 캠퍼스(평면도 없음 + 하위 지역) — 건물 상자 · 오른쪽은 하위 지도 목록
TEST_F(EmapFidelity, CampusBuildings) {
  page_->openMap(QStringLiteral("campus"));
  ASSERT_TRUE(waitUntil([&] { return states().isEmpty() && mapState()->state() == SState::Ready; }, kWaitMs));
  EXPECT_EQ(page_->canvas()->property("hotspotCount").toInt(), 3);
  EXPECT_TRUE(page_->canvas()->property("buildingView").toBool());
  EXPECT_TRUE(find(QStringLiteral("S17-03"))->isVisible());
  EXPECT_EQ(find<QListWidget>(QStringLiteral("S17-03-list"))->count(), 3);
  // 건물 상자 둘째 줄(캔버스 bd.meta): 본관동 = 카메라 n · 층 이름들, 별관동 = 카메라 n · 평면도 없음, 주차장 = 카메라 n
  QMap<QString, QString> details;
  for (const EmapCanvas::Spot& s : page_->canvas()->spots()) details.insert(s.hotspot.region, s.detail);
  EXPECT_EQ(details.value(QStringLiteral("main")), QStringLiteral("1층 · 2층 · 지하 B1"));
  EXPECT_EQ(details.value(QStringLiteral("annex")), QStringLiteral("평면도 없음"));
  EXPECT_EQ(details.value(QStringLiteral("park")), QString());
  // 캠퍼스에 바로 속한 카메라가 없으면 카메라 칸은 숨긴다
  EXPECT_FALSE(find(QStringLiteral("S17-02-head"))->isVisible());
  EXPECT_FALSE(find<QPushButton>(QStringLiteral("S17-01-up"))->isVisible());
  // 층 단추(캔버스 캠퍼스 보기에도 seg: 캠퍼스 켬 · 1층 · 2층 · 지하 B1) — 최상위 + 하위 지도, 캠퍼스 켬
  EXPECT_TRUE(find(QStringLiteral("S17-01-floors"))->isVisible());
  QStringList floors;
  for (auto* b : find(QStringLiteral("S17-01-floors"))->findChildren<QAbstractButton*>())
    if (b->isVisible()) floors << b->text() + (b->isChecked() ? QStringLiteral("*") : QString());
  EXPECT_EQ(floors, (QStringList{QStringLiteral("캠퍼스*"), QStringLiteral("본관동"), QStringLiteral("별관동"),
                                 QStringLiteral("주차장")}));
  grab(QStringLiteral("campus"));
}

// 2층 — 평면도 없음(빗금 + 카드: 지도 아이콘 · 제목 ? · 카메라 n대 · [평면도 올리기])
TEST_F(EmapFidelity, EmptyFloor) {
  page_->openMap(QStringLiteral("f2"));
  ASSERT_EQ(plan(), MapStateView::State::Empty);
  EXPECT_EQ(mapState()->state(), SState::Ready);  // 화면 전체 상태가 아니라 판 안 상태
  // 캔버스 "평면도 없음 · 본관동 2층" — 부모(본관동)가 평면도 없는 묶음이면 부모 이름을 앞에
  EXPECT_EQ(find<QLabel>(QStringLiteral("S17-01-state-title"))->text(), QStringLiteral("평면도 없음 · 본관동 2층"));
  auto* sub = find<QLabel>(QStringLiteral("S17-01-state-sub"));
  EXPECT_EQ(sub->text(), QStringLiteral("카메라 3대 · 목록에서 보기"));
  // 캔버스처럼 한 줄(줄바꿈 QLabel 이 좁게 접지 않는다)
  EXPECT_LT(sub->height(), 2 * sub->fontMetrics().lineSpacing());
  EXPECT_EQ(find<QPushButton>(QStringLiteral("S17-01-state-action"))->property("kind").toString(), QStringLiteral("primary"));
  EXPECT_EQ(find<QLabel>(QStringLiteral("S17-02-count"))->text(), QStringLiteral("3"));
  grab(QStringLiteral("empty"));
}

// 지하 B1 — 평면도 불러오는 중 → 오류(지도 · 원인 · 시도 n회) → 다시 시도(tries + 1)
TEST_F(EmapFidelity, LoadingThenErrorThenRetry) {
  page_->openMap(QStringLiteral("b1"));
  ASSERT_EQ(plan(), MapStateView::State::Loading);  // 요청은 아직 이벤트 루프에 있다
  grab(QStringLiteral("loading"));
  ASSERT_TRUE(waitUntil([&] { return plan() == MapStateView::State::Error; }, kWaitMs));
  EXPECT_EQ(find<QLabel>(QStringLiteral("S17-01-state-title"))->text(), QStringLiteral("평면도를 불러오지 못했습니다"));
  EXPECT_EQ(find<QLabel>(QStringLiteral("S17-01-state-sub"))->text(), QStringLiteral("지하 B1 · 서버 응답 없음 · 시도 1회"));
  grab(QStringLiteral("error"));
  find<QPushButton>(QStringLiteral("S17-01-state-retry"))->click();
  EXPECT_EQ(plan(), MapStateView::State::Loading);
  ASSERT_TRUE(waitUntil([&] { return plan() == MapStateView::State::Error; }, kWaitMs));
  EXPECT_EQ(find<QLabel>(QStringLiteral("S17-01-state-sub"))->text(), QStringLiteral("지하 B1 · 서버 응답 없음 · 시도 2회"));
}

// 원 둘레(반지름 13 ~ 15 = 2px 고리)를 72 방향으로 재어 그 색이 있는 방향의 수 — 실선이면 거의 다, 점선이면 틈만큼 적다
static int ringSamples(EmapCanvas* canvas, const QString& camera, const QColor& color) {
  const QImage img = canvas->grab().toImage();
  const qreal dpr = img.devicePixelRatio();
  const QPointF c(*canvas->cameraCenter(camera));
  int n = 0;
  for (int i = 0; i < 72; ++i) {
    const double a = qDegreesToRadians(i * 5.0);
    bool hit = false;
    for (double r = 12.5; r <= 15.5 && !hit; r += 0.5) {
      const QColor px = img.pixelColor(((c + QPointF(std::cos(a), std::sin(a)) * r) * dpr).toPoint());
      hit = std::abs(px.red() - color.red()) <= 40 && std::abs(px.green() - color.green()) <= 40 &&
            std::abs(px.blue() - color.blue()) <= 40;
    }
    n += hit ? 1 : 0;
  }
  return n;
}

// 편집(S17-05) — [편집 중] · 점선 원 · 편집 칸(주 버튼 [저장] 켬) · 고른 카메라의 부채꼴 손잡이
TEST_F(EmapFidelity, EditMode) {
  openF1();
  const QColor ok = ui::ThemeManager::instance().color(u"ok");
  const int solid = ringSamples(page_->canvas(), QStringLiteral("c2"), ok);
  EXPECT_GE(solid, 66) << "보기 모드 고리는 실선";
  find<QPushButton>(QStringLiteral("S17-05-edit"))->click();
  ASSERT_TRUE(page_->editing());
  EXPECT_EQ(find<QPushButton>(QStringLiteral("S17-05-edit"))->text(), QStringLiteral("편집 중"));
  EXPECT_TRUE(find(QStringLiteral("S17-05"))->isVisible());
  // 캔버스 편집 상태: 원 고리 = 점선(border 2px dashed)
  const int dashed = ringSamples(page_->canvas(), QStringLiteral("c2"), ok);
  EXPECT_LE(dashed, solid - 8) << "편집 중 고리가 점선이 아니다 (" << solid << " → " << dashed << ")";
  EXPECT_GE(dashed, 24);  // 고리는 그대로 있다(점선)
  // 편집 칸: 편집 ? · [평면도 바꾸기] [하위 지역 그리기] · 안내 · [취소] [저장](주 버튼, 켬)
  EXPECT_TRUE(find(QStringLiteral("S17-05-image"))->isVisible());
  EXPECT_TRUE(find(QStringLiteral("S17-05-draw"))->isVisible());
  auto* save = find<QPushButton>(QStringLiteral("S17-05-save"));
  EXPECT_TRUE(save->isVisible());
  EXPECT_TRUE(save->isEnabled());
  EXPECT_EQ(save->property("kind").toString(), QStringLiteral("primary"));
  auto* cancel = find<QPushButton>(QStringLiteral("S17-05-cancel"));
  EXPECT_TRUE(cancel->isEnabled());
  EXPECT_LT(cancel->geometry().right(), save->geometry().left());  // [취소] [저장] 순서 · 오른쪽 맞춤
  // 1번(로비 DomeCam1)을 골라 손잡이를 보인다(캔버스 편집 설명 "부채꼴 끝 · 양옆을 끌면")
  QTest::mouseClick(page_->canvas(), Qt::LeftButton, {}, *page_->canvas()->cameraCenter(QStringLiteral("c1")));
  ASSERT_EQ(page_->canvas()->selected(), QStringLiteral("c1"));
  EXPECT_TRUE(page_->canvas()->coneHandle(QStringLiteral("c1"), EmapCanvas::ConeHandle::Tip).has_value());
  grab(QStringLiteral("edit"));
}
