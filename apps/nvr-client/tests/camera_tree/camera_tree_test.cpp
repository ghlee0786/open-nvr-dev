// 카메라 트리 시험 — 행 만들기(지역 · 그룹 · 전체 · 검색 · 상태 필터 · 접기) · 서버 응답별 상태(그룹 404 = 그 모드만 서버 준비 중)
// · SSE 상태 반영 · 끌기 MIME(폴더 = 여러 카메라) → 그리드 빈 칸부터 · 더블클릭 · 오른쪽 클릭 의도
#include <memory>

#include <QApplication>
#include <QDropEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QTest>
#include <QToolButton>
#include <gtest/gtest.h>

#include "gridview/grid_view.h"
#include "layout/grid_engine.h"
#include "layout/layout_model.h"
#include "layout/mime.h"
#include "net/rest_client.h"
#include "nvrcore/dto.h"
#include "screens/camera_tree/camera_tree.h"
#include "screens/camera_tree/tree_model.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/screen_state.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::camera_tree;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

constexpr uint32_t kAll = nvr::perm::ALL;

QStringList labels(const std::vector<Row>& rows) {
  QStringList out;
  for (const Row& r : rows) out << QString(r.depth, QLatin1Char(' ')) + r.label;
  return out;
}

// 본관동 ⊃ 정문(카메라 PTZ-01) ⊃ 101호(BulletCam1), 별관동(BulletCam5), 지역 없는 DomeCam3
struct Fixture {
  std::vector<Camera> cameras{
      {QStringLiteral("c1"), QStringLiteral("정문 PTZ-01"), QStringLiteral("10.0.0.1"), QStringLiteral("P3245"),
       QStringLiteral("gate"), kAll, true},
      {QStringLiteral("c2"), QStringLiteral("BulletCam1"), QStringLiteral("10.0.0.2"), QStringLiteral("M2026"),
       QStringLiteral("r101"), kAll, false},
      {QStringLiteral("c3"), QStringLiteral("DomeCam3"), QStringLiteral("10.0.1.3"), QStringLiteral("Q3538"), {}, kAll,
       false},
      {QStringLiteral("c5"), QStringLiteral("별관 BulletCam5"), QStringLiteral("10.0.2.5"), QStringLiteral("M2026"),
       QStringLiteral("annex"), kAll, false},
  };
  std::vector<Region> regions{
      {QStringLiteral("main"), {}, QStringLiteral("본관동"), 0},
      {QStringLiteral("gate"), QStringLiteral("main"), QStringLiteral("정문"), 0},
      {QStringLiteral("r101"), QStringLiteral("gate"), QStringLiteral("101호"), 0},
      {QStringLiteral("annex"), {}, QStringLiteral("별관동"), 1},
  };
  std::vector<Group> groups{
      {QStringLiteral("g1"), QStringLiteral("Group1 · 정문 감시"), 0, {QStringLiteral("c1"), QStringLiteral("c5")}},
  };
  std::map<QString, LiveState> states;
  std::set<QString> collapsed;

  std::vector<Row> build(Mode mode, const QString& query = {}, Filter filter = Filter::All) {
    BuildInput in;
    in.mode = mode;
    in.cameras = &cameras;
    in.regions = &regions;
    in.groups = &groups;
    in.states = &states;
    in.query = query;
    in.filter = filter;
    in.collapsed = &collapsed;
    return buildRows(in);
  }
};

}  // namespace

TEST(CameraTreeModel, RegionModeNestsCamerasBeforeSubRegions) {
  Fixture f;
  const auto rows = f.build(Mode::Region);
  EXPECT_EQ(labels(rows), (QStringList{QStringLiteral("본관동"), QStringLiteral(" 정문"), QStringLiteral("  정문 PTZ-01"),
                                       QStringLiteral("  101호"), QStringLiteral("   BulletCam1"), QStringLiteral("별관동"),
                                       QStringLiteral(" 별관 BulletCam5"), QStringLiteral("지역 없음"),
                                       QStringLiteral(" DomeCam3")}));
  // 폴더 = 그 아래(하위 포함) 카메라 수 · 표시 순서 그대로의 카메라 목록
  EXPECT_TRUE(rows[0].folder);
  EXPECT_EQ(rows[0].tag, QStringLiteral("2"));
  EXPECT_EQ(rows[0].cameras, (QStringList{QStringLiteral("c1"), QStringLiteral("c2")}));
  EXPECT_EQ(rows[2].tag, QStringLiteral("PTZ"));
  EXPECT_EQ(rows[7].key, QStringLiteral("r:"));
}

TEST(CameraTreeModel, GroupAndAllModes) {
  Fixture f;
  EXPECT_EQ(labels(f.build(Mode::Group)), (QStringList{QStringLiteral("Group1 · 정문 감시"),
                                                       QStringLiteral(" 별관 BulletCam5"), QStringLiteral(" 정문 PTZ-01")}));
  const auto all = f.build(Mode::All);
  ASSERT_EQ(all.size(), 4u);
  for (const Row& r : all) EXPECT_FALSE(r.folder);
}

TEST(CameraTreeModel, SearchByNameIpModelHidesEmptyFolders) {
  Fixture f;
  EXPECT_EQ(labels(f.build(Mode::Region, QStringLiteral("bulletcam1"))),
            (QStringList{QStringLiteral("본관동"), QStringLiteral(" 정문"), QStringLiteral("  101호"),
                         QStringLiteral("   BulletCam1")}));
  EXPECT_EQ(labels(f.build(Mode::All, QStringLiteral("10.0.1."))), QStringList{QStringLiteral("DomeCam3")});
  EXPECT_EQ(f.build(Mode::All, QStringLiteral("m2026")).size(), 2u);
  EXPECT_TRUE(f.build(Mode::Region, QStringLiteral("없는 이름")).empty());
}

TEST(CameraTreeModel, StatusFilterCountsAndTags) {
  Fixture f;
  f.states[QStringLiteral("c1")] = {QStringLiteral("online"), QStringLiteral("recording"), false};
  f.states[QStringLiteral("c2")] = {QStringLiteral("offline"), {}, false};
  f.states[QStringLiteral("c3")] = {QStringLiteral("online"), QStringLiteral("not_recording"), false};
  f.states[QStringLiteral("c5")] = {{}, QStringLiteral("recording"), true};

  EXPECT_EQ(statusOf(f.states[QStringLiteral("c1")]), Status::Ok);
  EXPECT_EQ(statusOf(f.states[QStringLiteral("c2")]), Status::Offline);
  EXPECT_EQ(statusOf(f.states[QStringLiteral("c3")]), Status::NotRecording);
  EXPECT_EQ(statusOf({}), Status::Unknown);

  const Counts n = countStates(f.cameras, f.states);
  EXPECT_EQ(n.total, 4);
  EXPECT_EQ(n.connected, 3);
  EXPECT_EQ(n.offline, 1);
  EXPECT_EQ(n.not_recording, 1);
  EXPECT_EQ(n.event, 1);

  const auto all = f.build(Mode::All);
  auto tagOf = [&](const QString& id) {
    for (const Row& r : all)
      if (r.key == id) return r.tag;
    return QString();
  };
  EXPECT_EQ(tagOf(QStringLiteral("c2")), QStringLiteral("끊김"));
  EXPECT_EQ(tagOf(QStringLiteral("c3")), QStringLiteral("녹화 안 됨"));
  EXPECT_EQ(tagOf(QStringLiteral("c5")), QStringLiteral("⚑"));

  EXPECT_EQ(labels(f.build(Mode::All, {}, Filter::Offline)), QStringList{QStringLiteral("BulletCam1")});
  EXPECT_EQ(labels(f.build(Mode::All, {}, Filter::NotRecording)), QStringList{QStringLiteral("DomeCam3")});
  EXPECT_EQ(labels(f.build(Mode::Region, {}, Filter::Event)),
            (QStringList{QStringLiteral("별관동"), QStringLiteral(" 별관 BulletCam5")}));
}

TEST(CameraTreeModel, CollapsedFolderKeepsItsCameras) {
  Fixture f;
  f.collapsed.insert(QStringLiteral("r:gate"));
  const auto rows = f.build(Mode::Region);
  EXPECT_EQ(labels(rows).mid(0, 3),
            (QStringList{QStringLiteral("본관동"), QStringLiteral(" 정문"), QStringLiteral("별관동")}));
  EXPECT_FALSE(rows[1].expanded);
  EXPECT_EQ(rows[1].cameras, (QStringList{QStringLiteral("c1"), QStringLiteral("c2")}));
}

TEST(CameraTreeModel, JsonParsingSkipsBrokenItems) {
  const json cams = json::parse(R"([
    {"id":"a","name":"A","host":"1.2.3.4","model":"X","region_id":"r","effective_perms":3,"capabilities":{"ptz":{}},
     "camera_state":"online","recording_state":"gap"},
    {"id":"b","name":5},
    {"name":"no id"}
  ])");
  const auto list = camerasFromJson(cams);
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].perms, 3u);
  EXPECT_TRUE(list[0].ptz);
  EXPECT_EQ(statusOf(liveStateFromJson(cams[0])), Status::NotRecording);
  EXPECT_EQ(regionsFromJson(json::parse(R"([{"id":"r","parent_id":"","name":"R","sort":2}])"))[0].sort, 2);
  EXPECT_EQ(groupsFromJson(json::parse(R"([{"id":"g","name":"G","members":["a"]}])"))[0].members,
            QStringList{QStringLiteral("a")});
}

// ---- 위젯 ----

class CameraTreeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(server.listen());
    rest.setBaseUrl(server.url());
    server.route("GET", "/api/v1/cameras", [](const FakeHttpServer::Request&) {
      return Response::json(200, json::parse(R"([
        {"id":"c1","name":"정문 PTZ-01","host":"10.0.0.1","model":"P3245","region_id":"gate","effective_perms":1023},
        {"id":"c2","name":"BulletCam1","host":"10.0.0.2","model":"M2026","region_id":"gate","effective_perms":1023,
         "recording_state":"recording"},
        {"id":"c3","name":"보기만","host":"10.0.0.3","model":"M2026","region_id":"gate","effective_perms":64}
      ])"));
    });
    server.route("GET", "/api/v1/regions", [](const FakeHttpServer::Request&) {
      return Response::json(200, json::parse(R"([{"id":"gate","name":"정문"}])"));
    });
    // 그룹 API 가 아직 없는 서버
    server.route("GET", "/api/v1/groups", [](const FakeHttpServer::Request&) {
      return Response::error(404, QStringLiteral("not_found"), QStringLiteral("없음"));
    });
  }

  std::unique_ptr<CameraTree> loaded() {
    auto t = std::make_unique<CameraTree>(&rest);
    t->setIntentHandler([this](const QString& id, const QVariantMap& args) {
      intents << id;
      last_args = args;
    });
    t->resize(280, 600);
    t->show();
    t->reload();
    EXPECT_TRUE(waitFor([&] { return t->body()->state() != SState::Loading; }));
    return t;
  }

  static int rowOf(const CameraTree& t, const QString& key) {
    for (size_t i = 0; i < t.rows().size(); ++i)
      if (t.rows()[i].key == key) return static_cast<int>(i);
    return -1;
  }

  FakeHttpServer server;
  net::RestClient rest;
  QStringList intents;
  QVariantMap last_args;
};

TEST_F(CameraTreeTest, LoadsAndGroupModeAloneIsServerPending) {
  auto t = loaded();
  EXPECT_EQ(t->objectName(), QStringLiteral("S1-08"));
  EXPECT_EQ(t->body()->state(), SState::Ready);
  ASSERT_EQ(t->rows().size(), 4u);  // 정문 + 카메라 3
  QWidget* folder = t->rowWidget(0);
  ASSERT_TRUE(folder);
  EXPECT_EQ(folder->objectName(), QStringLiteral("S1-08-row-0"));
  EXPECT_EQ(folder->property("kind").toString(), QStringLiteral("folder"));
  EXPECT_EQ(t->findChild<QLabel*>(QStringLiteral("S1-08-count"))->text(), QStringLiteral("1/3"));

  t->findChild<QPushButton*>(QStringLiteral("S1-08-mode-group"))->click();
  EXPECT_EQ(t->mode(), Mode::Group);
  EXPECT_EQ(t->body()->state(), SState::ServerPending);
  EXPECT_TRUE(t->rows().empty());

  t->findChild<QPushButton*>(QStringLiteral("S1-08-mode-all"))->click();
  EXPECT_EQ(t->body()->state(), SState::Ready);
  EXPECT_EQ(t->rows().size(), 3u);
}

TEST_F(CameraTreeTest, CameraListErrorsDecideWholeState) {
  server.route("GET", "/api/v1/cameras", [](const FakeHttpServer::Request&) {
    return Response::error(403, QStringLiteral("forbidden"), QStringLiteral("권한 없음"));
  });
  auto t = loaded();
  EXPECT_EQ(t->body()->state(), SState::NoPermission);

  server.route("GET", "/api/v1/cameras", [](const FakeHttpServer::Request&) {
    return Response::error(500, QStringLiteral("internal"), QStringLiteral("서버 오류"));
  });
  t->reload();
  EXPECT_TRUE(waitFor([&] { return t->body()->state() == SState::Error; }));
}

TEST_F(CameraTreeTest, SearchBoxAndSseStateDriveRowsAndChips) {
  auto t = loaded();
  auto* search = t->findChild<QLineEdit*>(QStringLiteral("S1-08-search"));
  ASSERT_TRUE(search);
  QTest::keyClicks(search, QStringLiteral("bullet"));
  EXPECT_EQ(labels(t->rows()), (QStringList{QStringLiteral("정문"), QStringLiteral(" BulletCam1")}));
  search->clear();
  EXPECT_EQ(t->rows().size(), 4u);

  t->handleSse({QStringLiteral("camera_state"), json{{"camera", "c1"}, {"state", "offline"}}, {}});
  t->handleSse({QStringLiteral("event"), json{{"camera_id", "c2"}, {"type", "motion"}}, {}});
  EXPECT_TRUE(waitFor([&] { return t->rowWidget(rowOf(*t, QStringLiteral("c1")))->property("status") == "offline"; }));
  auto* offline = t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-offline"));
  EXPECT_EQ(offline->text(), QStringLiteral("끊김 1"));
  EXPECT_EQ(t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-event"))->text(), QStringLiteral("이벤트 1"));
  EXPECT_EQ(t->rows()[rowOf(*t, QStringLiteral("c2"))].tag, QStringLiteral("⚑"));

  offline->click();
  EXPECT_EQ(t->filter(), Filter::Offline);
  EXPECT_EQ(labels(t->rows()), (QStringList{QStringLiteral("정문"), QStringLiteral(" 정문 PTZ-01")}));
  offline->click();  // 다시 누르면 전체
  EXPECT_EQ(t->filter(), Filter::All);

  t->setQuery(QStringLiteral("없는 카메라"));
  EXPECT_EQ(t->body()->state(), SState::Empty);
}

TEST_F(CameraTreeTest, FolderDragFillsGridFromEmptyCells) {
  auto t = loaded();
  // 폴더 = 그 아래 볼 수 있는 카메라(LIVE 없는 c3 는 빠진다)
  std::unique_ptr<QMimeData> mime(t->dragMime(0));
  ASSERT_TRUE(mime);
  EXPECT_EQ(layout::parseCameraMime(mime.get()), (QStringList{QStringLiteral("c2"), QStringLiteral("c1")}));
  EXPECT_EQ(t->dragMime(rowOf(*t, QStringLiteral("c3"))), nullptr);

  layout::LayoutModel model;
  const QString tab = model.addTab(QStringLiteral("A"));
  model.setGridSize(tab, 2, 2);
  model.setCellCamera(tab, 0, 0, QStringLiteral("x"));
  gridview::GridView grid(&model, tab, nullptr);
  grid.resize(402, 302);
  grid.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&grid));
  const QPoint pos = grid.tileAt(0, 1)->geometry().center();
  QDragEnterEvent enter(pos, Qt::CopyAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(&grid, &enter);
  QDropEvent drop(QPointF(pos), Qt::CopyAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(&grid, &drop);
  EXPECT_TRUE(drop.isAccepted());
  auto cam = [&](int r, int c) {
    const auto& g = model.tab(tab)->grid;
    return g.cells[static_cast<size_t>(layout::cellAt(g, r, c))].camera.value_or(std::string());
  };
  EXPECT_EQ(cam(0, 0), "x");
  EXPECT_EQ(cam(0, 1), "c2");
  EXPECT_EQ(cam(1, 0), "c1");
}

TEST_F(CameraTreeTest, DoubleClickAndContextMenuInvokeIntents) {
  auto t = loaded();
  const int c2 = rowOf(*t, QStringLiteral("c2"));
  QTest::mouseDClick(t->rowWidget(c2), Qt::LeftButton);
  ASSERT_EQ(intents, QStringList{QStringLiteral("live.focusCamera")});
  EXPECT_EQ(last_args.value(QStringLiteral("camera")).toString(), QStringLiteral("c2"));

  std::unique_ptr<QMenu> menu(t->contextMenu(c2, nullptr));
  auto act = [&](const char* name) { return menu->findChild<QAction*>(QString::fromLatin1(name)); };
  act("S1-08-menu-playback")->trigger();
  EXPECT_EQ(intents.last(), QStringLiteral("playback.open"));
  EXPECT_EQ(last_args.value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("c2")});
  EXPECT_GT(last_args.value(QStringLiteral("at_us")).toLongLong(), 0);
  act("S1-08-menu-download")->trigger();
  EXPECT_EQ(intents.last(), QStringLiteral("download.open"));
  EXPECT_LT(last_args.value(QStringLiteral("start_us")).toLongLong(), last_args.value(QStringLiteral("end_us")).toLongLong());
  act("S1-08-menu-diagnose")->trigger();
  EXPECT_EQ(intents.last(), QStringLiteral("camera.diagnose"));
  EXPECT_EQ(last_args.value(QStringLiteral("camera")).toString(), QStringLiteral("c2"));

  // 권한이 없는 동작 · 폴더의 진단은 꺼진다
  std::unique_ptr<QMenu> limited(t->contextMenu(rowOf(*t, QStringLiteral("c3")), nullptr));
  EXPECT_FALSE(limited->findChild<QAction*>(QStringLiteral("S1-08-menu-playback"))->isEnabled());
  std::unique_ptr<QMenu> folder(t->contextMenu(0, nullptr));
  EXPECT_FALSE(folder->findChild<QAction*>(QStringLiteral("S1-08-menu-diagnose"))->isEnabled());

  // 폴더 더블클릭 = 접기
  QTest::mouseDClick(t->rowWidget(0), Qt::LeftButton);
  EXPECT_EQ(t->rows().size(), 1u);
  EXPECT_FALSE(t->rows()[0].expanded);
}

TEST_F(CameraTreeTest, KeyboardMovesSelectionAndActivates) {
  auto t = loaded();
  t->setFocus();
  QTest::keyClick(t.get(), Qt::Key_Down);
  EXPECT_EQ(t->currentRow(), 0);
  QTest::keyClick(t.get(), Qt::Key_Down);
  EXPECT_EQ(t->currentRow(), 1);
  QTest::keyClick(t.get(), Qt::Key_Return);
  EXPECT_EQ(intents, QStringList{QStringLiteral("live.focusCamera")});
}
