// 지역 · 그룹(S11) 와이어프레임 대조용 화면 찍기 — 캔버스(RegionGroup.dc.html)와 같은 가짜 데이터로 주 창(1440×900)에
// 설정 페이지를 띄워 grab 한다. 환경 변수 NVR_S11_SHOT_DIR 이 있으면 그 폴더에 PNG 를 남긴다:
//   s11-base.png(기본 · 정문 선택 · 미배치 카드를 Group1 로 끄는 중) · s11-move.png(이동 확인 창) · s11-delete.png(지역 삭제
//   확인 창) · s11-savefail.png(BulletCam1 → 별관동 저장 실패)
//   -wide 붙은 것은 같은 장면에서 공용 설정 목록 · 빈 도크를 숨긴 것(캔버스는 설정 목록 없이 화면 전체 — 요소끼리 대조용)
// 남긴 PNG 는 scripts/e2e-compare.ps1 -Board S11 -Client <png> -State '{"view":"…"}' 로 캔버스의 같은 상태와 나란히 놓아 본다.
// 변수가 없으면 찍기만 확인한다.
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QDockWidget>
#include <QFile>
#include <QFontDatabase>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "net/rest_client.h"
#include "screens/installers.h"
#include "screens/region_group/drop_tree.h"
#include "screens/region_group/region_group_page.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::region_group;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;

namespace {

json region(const char* id, const char* parent, const char* type, const char* name, int sort, const char* map = nullptr) {
  return {{"id", id},     {"parent_id", parent ? json(parent) : json(nullptr)}, {"type", type}, {"name", name},
          {"sort", sort}, {"map_name", map ? json(map) : json(nullptr)}};
}
json cam(const std::string& id, const std::string& name, const std::string& host, const char* region, const char* state = "streaming") {
  return {{"id", id}, {"name", name}, {"host", host}, {"region_id", region ? json(region) : json(nullptr)}, {"state", state}};
}

// 캔버스 S11 의 트리 · 그룹 · 미배치와 같은 모양의 데이터. 접힌(▸) 지역의 수는 캔버스와 같게 채운다:
// 101호 1 · 102호 1 · 1층 로비 2 · 2층 복도 3 · 별관동 6 · 지상 A구역 8 · 지하 B1 6 · 후문 2.
// 펼친(▾) 지역의 캔버스 수(캠퍼스 48 · 본관동 12 · 정문 4 · 외곽 4)는 보이는 하위의 합과 맞지 않아(캔버스 목업) 합으로 둔다:
// 정문 3 · 본관동 8 · 주차장 14 · 외곽 2 · 캠퍼스 30.
struct CanvasData {
  json regions = json::array({
      region("campus", nullptr, "site", "관제센터 A 캠퍼스", 0), region("main", "campus", "building", "본관동", 0),
      region("gate", "main", "zone", "정문", 0, "본관동_1F.png"), region("r101", "gate", "room", "101호", 0),
      region("r102", "gate", "room", "102호", 1), region("lobby", "main", "floor", "1층 로비", 1),
      region("f2", "main", "floor", "2층 복도", 2), region("annex", "campus", "building", "별관동", 1),
      region("park", "campus", "zone", "주차장", 2), region("parkA", "park", "floor", "지상 A구역", 0),
      region("parkB", "park", "floor", "지하 B1", 1), region("outer", "campus", "zone", "외곽", 3),
      region("back", "outer", "zone", "후문", 0),
  });
  json cameras = [] {
    // 미배치(서버 목록 순서 = 캔버스 카드 순서)가 먼저
    json a = json::array({cam("un1", "주차 XNO-8082R", "10.0.30.13", nullptr), cam("un2", "주차 XNO-8082R (2)", "10.0.30.14", nullptr)});
    json axis = cam("un3", "Axis P3268-LVE", "10.0.40.13", nullptr);
    axis["suggested_region_id"] = "back";
    a.push_back(axis);
    json hik = cam("un4", "Hikvision DS-2CD2387", "10.0.40.14", nullptr, "offline");
    hik["probe_state"] = "failed";
    a.push_back(hik);
    for (const json& c : {cam("ptz01", "정문 PTZ-01", "10.0.10.11", "gate"), cam("bc1", "BulletCam1", "10.0.10.12", "r101"),
                          cam("bc2", "BulletCam2", "10.0.10.13", "r102"), cam("bc5", "별관 BulletCam5", "10.0.20.15", "annex"),
                          cam("bc6", "주차 BulletCam6", "10.0.30.16", "parkA"), cam("bc7", "주차 BulletCam7", "10.0.30.17", "parkA"),
                          cam("dc8", "지하 DomeCam8", "10.0.30.18", "parkB"), cam("bk1", "후문 DomeCam1", "10.0.40.11", "back"),
                          cam("bk2", "후문 DomeCam2", "10.0.40.12", "back")})
      a.push_back(c);
    auto fill = [&a](const char* prefix, const char* name, const char* net, const char* rid, int n) {
      for (int i = 0; i < n; ++i)
        a.push_back(cam(std::string(prefix) + std::to_string(i), std::string(name) + std::to_string(i + 1),
                        std::string(net) + std::to_string(i + 1), rid));
    };
    fill("lb", "로비 Cam", "10.0.11.", "lobby", 2);
    fill("fl", "복도 Cam", "10.0.12.", "f2", 3);
    fill("ax", "별관 Cam", "10.0.21.", "annex", 5);  // + 별관 BulletCam5 = 6
    fill("pa", "지상 Cam", "10.0.31.", "parkA", 6);   // + BulletCam6 · 7 = 8
    fill("pb", "지하 Cam", "10.0.32.", "parkB", 5);   // + DomeCam8 = 6
    return a;
  }();
  json groups = json::array({
      {{"id", "g1"}, {"name", "Group1"}, {"description", "정문 감시"}, {"sort", 0}, {"members", {"ptz01", "bc1", "bc5"}}},
      {{"id", "g2"}, {"name", "Group2"}, {"description", "주차 관제"}, {"sort", 1}, {"members", {"bc6", "bc7", "dc8"}}},
      {{"id", "g3"}, {"name", "야간 순찰"}, {"sort", 2}, {"members", {"ptz01", "bc1", "bc2", "bc5", "bc6", "bc7", "dc8", "bk1"}}},
      {{"id", "g4"}, {"name", "VIP 동선"}, {"sort", 3}, {"members", {"ptz01", "bc1", "bc2", "lb0", "lb1"}}},
  });
  // 정문을 범위로 쓰는 규칙 3개(캔버스 "3개 · 보기" · "⚠ 3개 함께 삭제")
  json roles = json::array({{{"id", "op"}, {"camera_rules", {{{"scope", "region"}, {"target", "gate"}}, {{"scope", "region"}, {"target", "gate"}}}}},
                            {{"id", "night"}, {"camera_rules", {{{"scope", "region"}, {"target", "gate"}}}}}});
};

class RegionGroupFidelity : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    // offscreen 플랫폼은 시스템 글꼴을 찾지 않는다 — 한글이 네모로 나오지 않게 있는 글꼴을 싣는다(이 시험 프로세스에만)
    const QString fonts = qEnvironmentVariableIsEmpty("WINDIR") ? QString() : qEnvironmentVariable("WINDIR") + QStringLiteral("/Fonts/");
    for (const char* f : {"malgun.ttf", "malgunbd.ttf", "segoeui.ttf", "segoeuib.ttf", "consola.ttf", "seguisym.ttf"})
      if (!fonts.isEmpty() && QFile::exists(fonts + QLatin1String(f))) QFontDatabase::addApplicationFont(fonts + QLatin1String(f));
    // offscreen 은 글꼴 대체를 하지 않는다 — ✓ ✕ ⟳ 같은 기호를 Segoe UI Symbol 로 받게 대체 글꼴을 이어 둔다(실제 창은 시스템이 한다)
    for (const char* fam : {"Malgun Gothic", "Segoe UI", "맑은 고딕"})
      QFont::insertSubstitution(QString::fromUtf8(fam), QStringLiteral("Segoe UI Symbol"));
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(http_.listen());
    http_.route("GET", "/api/v1/regions", [this](const auto&) { return Response::json(200, data_.regions); });
    http_.route("GET", "/api/v1/groups", [this](const auto&) { return Response::json(200, data_.groups); });
    http_.route("GET", "/api/v1/cameras", [this](const auto&) { return Response::json(200, data_.cameras); });
    http_.route("GET", "/api/v1/roles", [this](const auto&) { return Response::json(200, data_.roles); });
    // 옮기기 전 볼 수 있는 사람 변화(캔버스의 BulletCam1 → 별관동)
    http_.route("GET", "/api/v1/cameras/", [](const FakeHttpServer::Request& req) {
      if (!req.path.endsWith(QStringLiteral("/access-preview"))) return Response::error(404, QStringLiteral("not_found"), QString());
      return Response::json(200, {{"lose", {{{"user", "이관제"}, {"role", "관제요원"}, {"rule", "본관동 규칙"}},
                                            {{"user", "박야간"}, {"role", "관제요원"}, {"rule", "본관동 규칙"}}}},
                                  {"gain", {{{"user", "최별관"}, {"role", "관제요원"}, {"rule", "별관동 규칙"}}}},
                                  {"same", 5},
                                  {"same_note", "관리자 · 감사자 · Group1 규칙"}});
    }, true);
    http_.route("GET", "/api/v1/regions/", [](const FakeHttpServer::Request& req) {
      if (!req.path.endsWith(QStringLiteral("/access-preview"))) return Response::error(404, QStringLiteral("not_found"), QString());
      return Response::json(200, {{"lose", json::array({{{"user", "이관제"}}, {{"user", "박야간"}}})}, {"gain", json::array()}, {"same", 6}});
    }, true);
    // 저장 실패 장면(캔버스 "NODE-A 응답 없음")
    http_.route("PUT", "/api/v1/cameras/", [](const auto&) {
      return Response::error(500, QStringLiteral("internal"), QStringLiteral("NODE-A 응답 없음"));
    }, true);
    rest_.setBaseUrl(http_.url());
  }

  static QString shotDir() { return qEnvironmentVariable("NVR_S11_SHOT_DIR"); }
  static void save(const QImage& img, const QString& name) {
    ASSERT_FALSE(img.isNull());
    if (shotDir().isEmpty()) return;
    QDir().mkpath(shotDir());
    // 드라이버 grab 과 같이 96 dpi(배율 1)로 적는다 — e2e-compare 가 해상도에서 배율을 읽는다
    QImage out = img;
    out.setDotsPerMeterX(3780);
    out.setDotsPerMeterY(3780);
    ASSERT_TRUE(out.save(QDir(shotDir()).filePath(name)));
  }
  // 공용 설정 목록 · 빈 도크를 숨기거나 되돌린다(캔버스는 설정 목록 없이 화면 전체 — 요소끼리 대조용 -wide 장면)
  static void setChrome(ui::MainWindow& window, bool visible) {
    for (const char* name : {"dockLeft", "dockRight"})
      if (auto* d = window.findChild<QDockWidget*>(QString::fromLatin1(name))) d->setVisible(visible);
    if (auto* nav = window.findChild<QWidget*>(QStringLiteral("settingsNav"))) nav->setVisible(visible);
    QApplication::processEvents();
  }
  static void saveBoth(ui::MainWindow& window, const QString& stem) {
    QApplication::processEvents();
    save(window.grab().toImage(), stem + QStringLiteral(".png"));
    setChrome(window, false);
    save(window.grab().toImage(), stem + QStringLiteral("-wide.png"));
    setChrome(window, true);
  }

  FakeHttpServer http_;
  net::RestClient rest_;
  CanvasData data_;
};

}  // namespace

TEST_F(RegionGroupFidelity, GrabsCanvasStates) {
  ui::MainWindow window;
  actions::ActionRegistry registry;
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx{nullptr, &rest_, nullptr, nullptr, &registry, &window, nullptr, nullptr, &host};
  screens::installRegionGroup(ctx);
  window.resize(1440, 900);
  window.show();
  // 캔버스는 카메라 추가 마법사 3/5 단계로 열린 모습이다
  host.invoke(QStringLiteral("region_group.wizard"));
  auto* page = qobject_cast<RegionGroupPage*>(window.settingsPage(QStringLiteral("region_group")));
  ASSERT_NE(page, nullptr);
  auto* state = page->findChild<ui::kit::ScreenState*>(QStringLiteral("S11-state"));
  ASSERT_TRUE(waitFor([&] { return state->state() == ui::kit::ScreenState::State::Ready; }));
  page->selectRegion(QStringLiteral("gate"));
  // 캔버스처럼 접힌 노드(▸)
  auto* tree = page->findChild<DropTree*>(QStringLiteral("S11-01-tree"));
  for (const char* id : {"r102", "lobby", "f2", "annex", "parkA", "parkB", "back"})
    if (QTreeWidgetItem* it = tree->findItem(QLatin1Char('r'), QString::fromLatin1(id))) it->setExpanded(false);
  auto* groups = page->findChild<DropTree*>(QStringLiteral("S11-02-tree"));
  for (const char* id : {"g3", "g4"})
    if (QTreeWidgetItem* it = groups->findItem(QLatin1Char('g'), QString::fromLatin1(id))) it->setExpanded(false);
  // 캔버스와 같은 수(접힌 지역 · 그룹 · 미배치)
  EXPECT_EQ(tree->findItem(QLatin1Char('r'), "annex")->text(1), QStringLiteral("6"));
  EXPECT_EQ(tree->findItem(QLatin1Char('r'), "park")->text(1), QStringLiteral("14"));
  EXPECT_EQ(tree->findItem(QLatin1Char('r'), "back")->text(1), QStringLiteral("2"));
  EXPECT_EQ(groups->findItem(QLatin1Char('g'), "g3")->text(1), QStringLiteral("8"));
  // 두 자리 수(캠퍼스 30)도 수 열에 다 들어간다(그리는 여백 왼쪽 4 · 오른쪽 12 포함)
  QTreeWidgetItem* campus = tree->findItem(QLatin1Char('r'), "campus");
  EXPECT_EQ(campus->text(1), QStringLiteral("30"));
  EXPECT_GE(tree->columnWidth(1), QFontMetrics(campus->font(1)).horizontalAdvance(campus->text(1)) + 16);
  // 그룹은 미리 고르지 않는다(캔버스 그룹 열에 강조 없음)
  EXPECT_TRUE(page->selectedGroup().isEmpty());
  EXPECT_EQ(page->findChild<QLabel*>(QStringLiteral("S11-03-count"))->text(), QStringLiteral("4"));
  EXPECT_EQ(page->findChild<QPushButton*>(QStringLiteral("S11-04-map-open"))->text(), QStringLiteral("본관동_1F.png"));
  // 캔버스 기본 모습은 끄는 도중이다 — 미배치 첫 카드(주차 XNO-8082R)를 Group1 위로 끄는 중.
  // 끄는 카드는 startDrag 가 두는 표시, 놓을 자리는 dragMoveEvent 와 같은 길(hoverAt) → Group1 맨 아래 자리표시 줄
  auto* unassigned = page->findChild<DropTree*>(QStringLiteral("S11-03-list"));
  ASSERT_EQ(unassigned->topLevelItem(0)->data(0, kIdRole).toString(), QStringLiteral("un1"));  // 서버 순서(캔버스 순서)
  unassigned->setDragSource(unassigned->topLevelItem(0));
  ASSERT_TRUE(groups->hoverAt({QLatin1Char('c'), QStringLiteral("un1")},
                              groups->visualItemRect(groups->findItem(QLatin1Char('g'), QStringLiteral("g1"))).center()));
  ASSERT_NE(groups->placeholderItem(), nullptr);
  EXPECT_EQ(groups->placeholderItem()->text(0), QStringLiteral("＋ 주차 XNO-8082R 놓는 중"));
  QApplication::processEvents();
  // 이 지역의 카메라 상태 점이 실제로 --ok 로 칠해졌다(투명 규칙에 덮이지 않음)
  QLabel* dot = nullptr;
  for (QLabel* l : page->findChild<QWidget*>(QStringLiteral("S11-04-cams"))->findChildren<QLabel*>())
    if (l->property("dot") == QStringLiteral("on")) dot = l;
  ASSERT_NE(dot, nullptr);
  ASSERT_TRUE(dot->isVisible());
  const QImage dimg = dot->grab().toImage();
  const QColor dc = dimg.pixelColor(dimg.width() / 2, dimg.height() / 2), ok = ui::ThemeManager::instance().color(QStringLiteral("ok"));
  EXPECT_LT(std::abs(dc.green() - ok.green()) + std::abs(dc.red() - ok.red()) + std::abs(dc.blue() - ok.blue()), 40) << dc.name().toStdString();
  // 저장 상태는 시각(캔버스 "✓ 저장됨 14:31")
  EXPECT_TRUE(page->findChild<QLabel*>(QStringLiteral("S11-status"))->text().startsWith(QStringLiteral("✓ 저장됨 ")));
  saveBoth(window, QStringLiteral("s11-base"));
  unassigned->setDragSource(nullptr);
  groups->clearDropHint();

  // 카메라 이동 확인 — 캔버스 detailCams[].move: [다른 지역으로] → 옮길 곳 별관동(굵은 이름) · − + = 상자
  QDialog* move = page->askMoveCamera(QStringLiteral("bc1"), QString(), true);
  ASSERT_NE(move, nullptr);
  EXPECT_EQ(move->findChild<QLabel*>(QStringLiteral("S11-04-target-name"))->text(), QStringLiteral("별관동"));
  ASSERT_TRUE(waitFor([&] { return !move->findChildren<QWidget*>(QStringLiteral("S11-04-lose")).isEmpty(); }));
  EXPECT_FALSE(move->findChild<QPushButton*>(QStringLiteral("S11-04-dialog-close"))->icon().isNull());  // ✕ 선 아이콘
  move->adjustSize();
  QApplication::processEvents();
  save(move->grab().toImage(), QStringLiteral("s11-move.png"));
  move->reject();

  // 지역 삭제 확인(정문)
  QDialog* del = page->askDeleteRegion();
  ASSERT_NE(del, nullptr);
  ASSERT_TRUE(waitFor([&] { return del->findChild<QLabel*>(QStringLiteral("S11-05-gain"))->isVisibleTo(del); }));
  EXPECT_EQ(del->findChild<QLabel*>(QStringLiteral("S11-05-lose"))->text(), QStringLiteral("− 2"));
  EXPECT_EQ(del->findChild<QLabel*>(QStringLiteral("S11-05-rules"))->text(), QStringLiteral("⚠ 3개 함께 삭제"));
  del->adjustSize();
  QApplication::processEvents();
  save(del->grab().toImage(), QStringLiteral("s11-delete.png"));
  del->reject();

  // 저장 실패(캔버스 view=savefail: "BulletCam1 → 별관동 · NODE-A 응답 없음") — PUT /cameras 가 500
  move = page->askMoveCamera(QStringLiteral("bc1"), QStringLiteral("annex"));
  ASSERT_NE(move, nullptr);
  move->accept();
  ASSERT_TRUE(waitFor([&] { return page->saveFailed() && !page->busy(); }));
  EXPECT_EQ(page->findChild<QLabel*>(QStringLiteral("S11-failed-what"))->text(), QStringLiteral("BulletCam1 → 별관동"));
  EXPECT_TRUE(page->findChild<QLabel*>(QStringLiteral("S11-failed-text"))->text().startsWith(QStringLiteral("NODE-A 응답 없음 · ")));
  // 캔버스 저장 실패 상태는 편집이 그대로 된다 · 변경 유지(별관동 6 → 7)
  EXPECT_TRUE(page->findChild<QPushButton*>(QStringLiteral("S11-01-add"))->isEnabled());
  EXPECT_EQ(tree->findItem(QLatin1Char('r'), "annex")->text(1), QStringLiteral("7"));
  page->selectRegion(QStringLiteral("gate"));
  for (const char* id : {"r102", "lobby", "f2", "annex", "parkA", "parkB", "back"})
    if (QTreeWidgetItem* it = tree->findItem(QLatin1Char('r'), QString::fromLatin1(id))) it->setExpanded(false);
  for (const char* id : {"g3", "g4"})
    if (QTreeWidgetItem* it = groups->findItem(QLatin1Char('g'), QString::fromLatin1(id))) it->setExpanded(false);
  saveBoth(window, QStringLiteral("s11-savefail"));
}
