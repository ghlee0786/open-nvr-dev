// 카메라 트리(S1-08) 시험 — 행 만들기(지역 · 그룹 · 전체 · 검색 · 상태 필터 · 접기 · 폴더 상태 · 찾아가기 경로) ·
// 서버 응답별 화면 상태 · 주기 갱신(진단 · 알람 이벤트) · SSE · 서버 전환 중 · 끌기 MIME(다중 선택 · 폴더)
// → 그리드 빈 칸부터 · 더블클릭 · 오른쪽 클릭 메뉴(권한 = 비활성 + 툴팁) · 의도 camera.locate · 설치.
// 서버는 가짜 REST(127.0.0.1 listen(0)), 비동기 결과는 모두 조건 대기(waitUntil)로 본다 — 고정 대기 없음.
#include <algorithm>
#include <memory>

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QDropEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPushButton>
#include <QTest>
#include <QToolButton>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "gridview/grid_view.h"
#include "layout/grid_engine.h"
#include "layout/layout_model.h"
#include "layout/mime.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "nvrcore/dto.h"
#include "screens/camera_tree/camera_tree.h"
#include "screens/camera_tree/tree_model.h"
#include "screens/installers.h"
#include "screens/login/lock_manager.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/qt_test_util.h"
#include "ui/kit/screen_state.h"
#include "ui/main_window.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::camera_tree;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::waitUntil;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using SState = ui::kit::ScreenState::State;

namespace {

constexpr uint32_t kAll = nvr::perm::ALL;
constexpr int kWait = 15000;  // 조건 대기 상한 — 맞으면 바로 돌아오므로 부하를 생각해 넉넉히

QStringList labels(const std::vector<Row>& rows) {
  QStringList out;
  for (const Row& r : rows) out << QString(r.depth, QLatin1Char(' ')) + r.label;
  return out;
}

// 본관동 ⊃ 정문(카메라 PTZ-01) ⊃ 101호(BulletCam1), 별관동(BulletCam5), 지역 없는 DomeCam3, 볼 권한 없는 c9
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
      {QStringLiteral("c9"), QStringLiteral("재생만"), QStringLiteral("10.0.9.9"), QStringLiteral("M2026"),
       QStringLiteral("annex"), nvr::perm::PLAYBACK, false},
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

  BuildInput input(Mode mode, const QString& query = {}, Filter filter = Filter::All) {
    BuildInput in;
    in.mode = mode;
    in.cameras = &cameras;
    in.regions = &regions;
    in.groups = &groups;
    in.states = &states;
    in.query = query;
    in.filter = filter;
    in.collapsed = &collapsed;
    return in;
  }
  std::vector<Row> build(Mode mode, const QString& query = {}, Filter filter = Filter::All) {
    return buildRows(input(mode, query, filter));
  }
};

const Row* find(const std::vector<Row>& rows, const QString& key) {
  for (const Row& r : rows)
    if (r.key == key) return &r;
  return nullptr;
}

}  // namespace

TEST(CameraTreeModel, RegionModeNestsCamerasBeforeSubRegionsWithBadges) {
  Fixture f;
  const auto rows = f.build(Mode::Region);
  EXPECT_EQ(labels(rows), (QStringList{QStringLiteral("본관동"), QStringLiteral(" 정문"), QStringLiteral("  정문 PTZ-01"),
                                       QStringLiteral("  101호"), QStringLiteral("   BulletCam1"), QStringLiteral("별관동"),
                                       QStringLiteral(" 별관 BulletCam5"), QStringLiteral(" 재생만"),
                                       QStringLiteral("지역 없음"), QStringLiteral(" DomeCam3")}));
  // 폴더 배지 = 그 아래(하위 포함) 카메라 수 · 표시 순서 그대로의 카메라 목록 · 경로
  EXPECT_TRUE(rows[0].folder);
  EXPECT_EQ(rows[0].count, 2);
  EXPECT_EQ(rows[0].cameras, (QStringList{QStringLiteral("c1"), QStringLiteral("c2")}));
  EXPECT_EQ(rows[3].path, QStringLiteral("본관동 › 정문 › 101호"));
  EXPECT_EQ(rows[4].path, QStringLiteral("본관동 › 정문 › 101호"));
  EXPECT_EQ(rows[2].tag, QStringLiteral("PTZ"));
  EXPECT_EQ(rows[8].key, QStringLiteral("r:"));
}

TEST(CameraTreeModel, GroupModeKeepsUngroupedAndAllModeIsFlat) {
  Fixture f;
  // 그룹 안 = 그룹 순서(members c1 · c5), 그룹 없음 = 이름순
  EXPECT_EQ(labels(f.build(Mode::Group)),
            (QStringList{QStringLiteral("Group1 · 정문 감시"), QStringLiteral(" 정문 PTZ-01"), QStringLiteral(" 별관 BulletCam5"),
                         QStringLiteral("그룹 없음"), QStringLiteral(" BulletCam1"), QStringLiteral(" DomeCam3"),
                         QStringLiteral(" 재생만")}));
  f.groups[0].members = {QStringLiteral("c5"), QStringLiteral("c1"), QStringLiteral("c5")};  // 순서를 바꾸면 따라간다(중복은 한 번)
  EXPECT_EQ(labels(f.build(Mode::Group)).mid(0, 3),
            (QStringList{QStringLiteral("Group1 · 정문 감시"), QStringLiteral(" 별관 BulletCam5"), QStringLiteral(" 정문 PTZ-01")}));
  EXPECT_EQ(f.build(Mode::Group)[0].cameras, (QStringList{QStringLiteral("c5"), QStringLiteral("c1")}));
  const auto all = f.build(Mode::All);
  ASSERT_EQ(all.size(), 5u);
  for (const Row& r : all) EXPECT_FALSE(r.folder);
}

TEST(CameraTreeModel, SearchByNameAddressModelAndPathHidesEmptyFolders) {
  Fixture f;
  EXPECT_EQ(labels(f.build(Mode::Region, QStringLiteral("bulletcam1"))),
            (QStringList{QStringLiteral("본관동"), QStringLiteral(" 정문"), QStringLiteral("  101호"),
                         QStringLiteral("   BulletCam1")}));
  EXPECT_EQ(labels(f.build(Mode::All, QStringLiteral("10.0.1."))), QStringList{QStringLiteral("DomeCam3")});
  EXPECT_EQ(f.build(Mode::All, QStringLiteral("m2026")).size(), 3u);
  // 경로: 지역 이름(상위 포함) · 그룹 이름
  EXPECT_EQ(labels(f.build(Mode::All, QStringLiteral("본관동"))),
            (QStringList{QStringLiteral("BulletCam1"), QStringLiteral("정문 PTZ-01")}));
  EXPECT_EQ(labels(f.build(Mode::All, QStringLiteral("정문 감시"))),
            (QStringList{QStringLiteral("별관 BulletCam5"), QStringLiteral("정문 PTZ-01")}));
  EXPECT_TRUE(f.build(Mode::Region, QStringLiteral("없는 이름")).empty());
}

TEST(CameraTreeModel, StatusFilterCountsTagsAndFolderStatus) {
  Fixture f;
  f.states[QStringLiteral("c1")] = {QStringLiteral("online"), QStringLiteral("recording"), false};
  f.states[QStringLiteral("c2")] = {QStringLiteral("offline"), {}, false};
  f.states[QStringLiteral("c3")] = {QStringLiteral("online"), QStringLiteral("not_recording"), false};
  f.states[QStringLiteral("c5")] = {{}, QStringLiteral("recording"), true};

  auto st = [&](const char* id) { return statusOf(*std::find_if(f.cameras.begin(), f.cameras.end(), [&](const Camera& c) {
                                                    return c.id == QLatin1String(id);
                                                  }),
                                                  f.states[QLatin1String(id)]); };
  EXPECT_EQ(st("c1"), Status::Recording);
  EXPECT_EQ(st("c2"), Status::Offline);
  EXPECT_EQ(st("c3"), Status::Online);
  EXPECT_EQ(st("c5"), Status::Alarm);
  EXPECT_EQ(st("c9"), Status::NoPermission);
  EXPECT_EQ(statusOf(f.cameras[0], {}), Status::Unknown);

  const Counts n = countStates(f.cameras, f.states);
  EXPECT_EQ(n.total, 5);
  EXPECT_EQ(n.online, 3);  // c1 · c3 · c5(녹화 중 = 연결됨)
  EXPECT_EQ(n.offline, 1);
  EXPECT_EQ(n.recording, 2);
  EXPECT_EQ(n.alarm, 1);
  EXPECT_EQ(n.no_permission, 1);
  EXPECT_EQ(n.not_recording, 1);  // c3 — 연결됐지만 녹화 안 됨(녹화 중 c1 · c5 는 아님)

  const auto all = f.build(Mode::All);
  EXPECT_EQ(find(all, QStringLiteral("c2"))->tag, QStringLiteral("끊김"));
  EXPECT_EQ(find(all, QStringLiteral("c3"))->tag, QStringLiteral("녹화 안 됨"));
  EXPECT_EQ(find(all, QStringLiteral("c5"))->tag, QStringLiteral("이벤트"));
  EXPECT_EQ(find(all, QStringLiteral("c9"))->tag, QStringLiteral("권한 없음"));
  EXPECT_EQ(find(all, QStringLiteral("c1"))->tag, QStringLiteral("PTZ"));

  EXPECT_EQ(labels(f.build(Mode::All, {}, Filter::Online)),
            (QStringList{QStringLiteral("DomeCam3"), QStringLiteral("별관 BulletCam5"), QStringLiteral("정문 PTZ-01")}));
  EXPECT_EQ(labels(f.build(Mode::All, {}, Filter::Offline)), QStringList{QStringLiteral("BulletCam1")});
  EXPECT_EQ(labels(f.build(Mode::All, {}, Filter::Recording)),
            (QStringList{QStringLiteral("별관 BulletCam5"), QStringLiteral("정문 PTZ-01")}));
  EXPECT_EQ(labels(f.build(Mode::Region, {}, Filter::Alarm)),
            (QStringList{QStringLiteral("별관동"), QStringLiteral(" 별관 BulletCam5")}));
  EXPECT_EQ(labels(f.build(Mode::All, {}, Filter::NoPermission)), QStringList{QStringLiteral("재생만")});
  EXPECT_EQ(labels(f.build(Mode::All, {}, Filter::NotRecording)), QStringList{QStringLiteral("DomeCam3")});

  // 폴더 상태 = 그 아래 가장 급한 것: 본관동(녹화 중 + 끊김) = 끊김, 별관동(알람 + 권한 없음) = 알람
  const auto region = f.build(Mode::Region);
  EXPECT_EQ(find(region, QStringLiteral("r:main"))->status, Status::Offline);
  EXPECT_EQ(find(region, QStringLiteral("r:annex"))->status, Status::Alarm);
  EXPECT_EQ(find(region, QStringLiteral("r:"))->status, Status::Online);
}

TEST(CameraTreeModel, CollapsedFolderKeepsItsCamerasAndLocatePathOpensIt) {
  Fixture f;
  f.collapsed.insert(QStringLiteral("r:gate"));
  const auto rows = f.build(Mode::Region);
  EXPECT_EQ(labels(rows).mid(0, 3), (QStringList{QStringLiteral("본관동"), QStringLiteral(" 정문"), QStringLiteral("별관동")}));
  EXPECT_FALSE(rows[1].expanded);
  EXPECT_EQ(rows[1].cameras, (QStringList{QStringLiteral("c1"), QStringLiteral("c2")}));

  // 찾아가기: 접힘 · 검색 · 필터와 상관없이 그 카메라까지의 폴더
  EXPECT_EQ(folderPathOf(f.input(Mode::Region, QStringLiteral("없음"), Filter::Offline), QStringLiteral("c2")),
            (QStringList{QStringLiteral("r:main"), QStringLiteral("r:gate"), QStringLiteral("r:r101")}));
  EXPECT_EQ(folderPathOf(f.input(Mode::Group), QStringLiteral("c5")), QStringList{QStringLiteral("g:g1")});
  EXPECT_EQ(folderPathOf(f.input(Mode::All), QStringLiteral("c3")), QStringList{});
  EXPECT_EQ(folderPathOf(f.input(Mode::All), QStringLiteral("nope")), std::nullopt);
}

TEST(CameraTreeModel, JsonAndDiagnosticsParsing) {
  const json cams = json::parse(R"([
    {"id":"a","name":"A","host":"1.2.3.4","model":"X","region_id":"r","effective_perms":3,"capabilities":{"ptz":{}}},
    {"id":"b","name":5},
    {"name":"no id"}
  ])");
  const auto list = camerasFromJson(cams);
  ASSERT_EQ(list.size(), 1u);
  EXPECT_EQ(list[0].perms, 3u);
  EXPECT_TRUE(list[0].ptz);
  EXPECT_EQ(regionsFromJson(json::parse(R"([{"id":"r","parent_id":"","name":"R","sort":2}])"))[0].sort, 2);
  EXPECT_EQ(groupsFromJson(json::parse(R"([{"id":"g","name":"G","members":["a"]}])"))[0].members,
            QStringList{QStringLiteral("a")});

  auto diag = [](const char* rec, const char* live) {
    return liveStateFromDiagnostics({{"camera_id", "a"}, {"channels", {{"record", {{"state", rec}}}, {"live", {{"state", live}}}}}});
  };
  EXPECT_EQ(diag("streaming", "idle").connection, QStringLiteral("online"));
  EXPECT_EQ(diag("streaming", "idle").recording, QStringLiteral("recording"));
  EXPECT_EQ(diag("idle", "streaming").recording, QStringLiteral("not_recording"));
  EXPECT_EQ(diag("backoff", "idle").connection, QStringLiteral("offline"));
  EXPECT_TRUE(diag("idle", "connecting").connection.isEmpty());  // 아무도 쓰지 않으면 모름
  EXPECT_TRUE(liveStateFromDiagnostics(json()).connection.isEmpty());
}

// ---- 위젯 ----

class CameraTreeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    test::tempDataDir();
    ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
    ASSERT_TRUE(server.listen());
    rest.setBaseUrl(server.url());
    server.route("GET", "/api/v1/cameras", [this](const FakeHttpServer::Request&) { return Response::json(200, cameras); });
    server.route("GET", "/api/v1/regions", [](const FakeHttpServer::Request&) {
      return Response::json(200, json::parse(R"([{"id":"gate","name":"정문"}])"));
    });
    // 그룹 API 가 아직 없는 서버
    server.route("GET", "/api/v1/groups", [](const FakeHttpServer::Request&) {
      return Response::error(404, QStringLiteral("not_found"), QStringLiteral("없음"));
    });
    // 진단: c1 은 녹화 중, c2 는 다시 붙는 중(끊김)
    server.route("GET", "/api/v1/cameras/", [](const FakeHttpServer::Request& req) {
      const std::string id = req.path.section(QLatin1Char('/'), -2, -2).toStdString();
      const char* rec = id == "c1" ? "streaming" : id == "c2" ? "backoff" : "idle";
      return Response::json(200, {{"camera_id", id}, {"channels", {{"record", {{"state", rec}}}, {"live", {{"state", "idle"}}}}}});
    }, true);
    server.route("GET", "/api/v1/events", [this](const FakeHttpServer::Request&) { return Response::json(200, {{"events", events}}); });
  }

  std::unique_ptr<CameraTree> loaded(net::SessionManager* session = nullptr) {
    auto t = std::make_unique<CameraTree>(CameraTree::Deps{&rest, session});
    t->setIntentHandler([this](const QString& id, const QVariantMap& args) {
      intents << id;
      last_args = args;
    });
    t->setRefreshInterval(0);  // 갱신은 시험이 reload 로 부른다(시간에 기대지 않게)
    t->resize(280, 600);
    t->show();
    t->reload();
    EXPECT_TRUE(waitUntil([&] { return t->body()->state() != SState::Loading; }, kWait));
    return t;
  }

  static QString statusOfRow(const CameraTree& t, const QString& key) {
    QWidget* w = t.rowWidget(t.rowOf(key));
    return w ? w->property("status").toString() : QString();
  }

  json cameras = json::parse(R"([
    {"id":"c1","name":"정문 PTZ-01","host":"10.0.0.1","model":"P3245","region_id":"gate","effective_perms":1023},
    {"id":"c2","name":"BulletCam1","host":"10.0.0.2","model":"M2026","region_id":"gate","effective_perms":1023},
    {"id":"c3","name":"보기만","host":"10.0.0.3","model":"M2026","region_id":"gate","effective_perms":64}
  ])");
  json events = json::array();
  FakeHttpServer server;
  net::RestClient rest;
  QStringList intents;
  QVariantMap last_args;
};

TEST_F(CameraTreeTest, LoadsStatesAndGroupModeAloneIsServerPending) {
  events = json::array({{{"id", "e1"}, {"camera_id", "c2"}, {"severity", 3}}});
  auto t = loaded();
  EXPECT_EQ(t->objectName(), QStringLiteral("cameraTree"));
  EXPECT_EQ(t->body()->state(), SState::Ready);
  EXPECT_EQ(t->property("treeState").toString(), QStringLiteral("ready"));
  ASSERT_EQ(t->rows().size(), 4u);  // 정문 + 카메라 3
  QWidget* folder = t->rowWidget(0);
  ASSERT_TRUE(folder);
  EXPECT_EQ(folder->objectName(), QStringLiteral("S1-08-row-0"));
  EXPECT_EQ(folder->property("kind").toString(), QStringLiteral("folder"));
  EXPECT_EQ(folder->property("count").toInt(), 3);

  // 주기 갱신과 같은 길: 진단(연결 · 녹화) · 확인 안 된 심각 이벤트(알람)
  ASSERT_TRUE(waitUntil([&] { return statusOfRow(*t, QStringLiteral("c1")) == QLatin1String("recording"); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return statusOfRow(*t, QStringLiteral("c2")) == QLatin1String("alarm"); }, kWait));
  EXPECT_EQ(statusOfRow(*t, QStringLiteral("c3")), QStringLiteral("no_permission"));
  EXPECT_EQ(t->findChild<QLabel*>(QStringLiteral("S1-08-count"))->text(), QStringLiteral("1/3"));
  ASSERT_TRUE(waitUntil([&] {
    return t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-offline"))->text() == QStringLiteral("끊김 1");
  }, kWait));
  EXPECT_EQ(t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-event"))->text(), QStringLiteral("이벤트 1"));
  EXPECT_EQ(t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-not_recording"))->text(), QStringLiteral("녹화 안 됨 0"));
  // 캔버스의 칩은 넷뿐(전체 · 끊김 · 녹화 안 됨 · 이벤트)
  EXPECT_EQ(t->findChild<QWidget*>(QStringLiteral("S1-08-filters"))->findChildren<QToolButton*>().size(), 4);
  // 행 위젯은 다시 그릴 때마다 새로 만든다 — 앞에서 잡은 포인터 대신 다시 찾는다
  EXPECT_EQ(t->rowWidget(0)->property("status").toString(), QStringLiteral("alarm"));
  // 진단 요청에 볼 권한 없는 c3 는 넣지 않는다
  EXPECT_TRUE(server.requests("GET", QStringLiteral("/api/v1/cameras/c3/diagnostics")).isEmpty());
  EXPECT_FALSE(server.requests("GET", QStringLiteral("/api/v1/events")).first().query.queryItemValue(QStringLiteral("acked")).isEmpty());

  // 알람이 확인되면 다음 갱신에서 풀린다
  events = json::array();
  t->reload();
  ASSERT_TRUE(waitUntil([&] { return statusOfRow(*t, QStringLiteral("c2")) == QLatin1String("offline"); }, kWait));

  t->findChild<QPushButton*>(QStringLiteral("S1-08-mode-group"))->click();
  EXPECT_EQ(t->mode(), Mode::Group);
  EXPECT_EQ(t->body()->state(), SState::ServerPending);
  EXPECT_TRUE(t->rows().empty());

  t->findChild<QPushButton*>(QStringLiteral("S1-08-mode-all"))->click();
  EXPECT_EQ(t->body()->state(), SState::Ready);
  EXPECT_EQ(t->rows().size(), 3u);
}

TEST_F(CameraTreeTest, CameraListErrorsEmptyAndTransientFailure) {
  server.route("GET", "/api/v1/cameras", [](const FakeHttpServer::Request&) {
    return Response::error(403, QStringLiteral("forbidden"), QStringLiteral("권한 없음"));
  });
  auto t = loaded();
  EXPECT_EQ(t->body()->state(), SState::NoPermission);
  EXPECT_EQ(t->property("treeState").toString(), QStringLiteral("no_permission"));

  server.route("GET", "/api/v1/cameras", [](const FakeHttpServer::Request&) {
    return Response::error(500, QStringLiteral("internal"), QStringLiteral("서버 오류"));
  });
  t->reload();
  ASSERT_TRUE(waitUntil([&] { return t->body()->state() == SState::Error; }, kWait));

  // 빈 목록 → 빈 상태 + [카메라 추가] = camera.add
  server.route("GET", "/api/v1/cameras", [](const FakeHttpServer::Request&) { return Response::json(200, json::array()); });
  t->reload();
  ASSERT_TRUE(waitUntil([&] { return t->body()->state() == SState::Empty; }, kWait));
  emit t->body()->actionRequested();
  EXPECT_EQ(intents, QStringList{QStringLiteral("camera.add")});

  // 한 번 받은 뒤의 일시 오류(주기 갱신 실패)는 트리를 지우지 않고 직전 값을 흐리게(꺼짐) 둔 채 띠에 원인 + [다시 시도]
  server.route("GET", "/api/v1/cameras", [this](const FakeHttpServer::Request&) { return Response::json(200, cameras); });
  t->reload();
  ASSERT_TRUE(waitUntil([&] { return t->body()->state() == SState::Ready; }, kWait));
  server.route("GET", "/api/v1/cameras", [](const FakeHttpServer::Request&) {
    return Response::error(503, QStringLiteral("unavailable"), QStringLiteral("잠시 안 됨"));
  });
  t->reload();
  ASSERT_TRUE(t->busy());
  ASSERT_TRUE(waitUntil([&] { return !t->busy(); }, kWait));
  EXPECT_EQ(t->body()->state(), SState::Error);
  EXPECT_EQ(t->property("treeState").toString(), QStringLiteral("error"));
  EXPECT_EQ(t->rows().size(), 4u);
  ASSERT_TRUE(t->rowWidget(0));
  EXPECT_TRUE(t->rowWidget(0)->isVisible());
  EXPECT_FALSE(t->rowWidget(0)->isEnabled());  // 흐리게(불투명도 45%) · 누를 수 없음
  auto* banner = t->findChild<QWidget*>(QStringLiteral("stateBanner"));
  ASSERT_TRUE(banner);
  EXPECT_TRUE(banner->isVisible());
  const QString cause = t->findChild<QLabel*>(QStringLiteral("stateBannerText"))->text();
  EXPECT_TRUE(cause.contains(QStringLiteral("카메라 목록을 새로 받지 못했습니다"))) << cause.toStdString();
  EXPECT_TRUE(cause.contains(QStringLiteral("잠시 안 됨"))) << cause.toStdString();
  // [다시 시도] = 다시 읽기 → 받으면 띠가 걷히고 목록이 다시 켜진다
  server.route("GET", "/api/v1/cameras", [this](const FakeHttpServer::Request&) { return Response::json(200, cameras); });
  t->findChild<QPushButton*>(QStringLiteral("stateBannerRetry"))->click();
  ASSERT_TRUE(waitUntil([&] { return t->body()->state() == SState::Ready && !t->busy(); }, kWait));
  EXPECT_FALSE(banner->isVisible());
  EXPECT_TRUE(t->rowWidget(0)->isEnabled());

  // 연결이 끊긴 서버(http 0)도 같은 길 — 원인은 '서버에 연결하지 못했습니다'
  server.close();
  t->reload();
  ASSERT_TRUE(waitUntil([&] { return !t->busy() && t->body()->state() == SState::Error; }, kWait));
  EXPECT_TRUE(t->findChild<QLabel*>(QStringLiteral("stateBannerText"))->text().contains(QStringLiteral("서버에 연결하지 못했습니다")));
  EXPECT_EQ(t->rows().size(), 4u);
}

// 이벤트 상태 · 진단을 새로 받지 못하면 옛 값을 사실처럼 두지 않는다: 이벤트 = 흐리게 + 띠, 진단 = 그 카메라 '모름'
TEST_F(CameraTreeTest, FailedStateRefreshIsShownNotSilentlyStale) {
  events = json::array({{{"id", "e1"}, {"camera_id", "c2"}, {"severity", 3}}});
  auto t = loaded();
  ASSERT_TRUE(waitUntil([&] { return !t->busy() && statusOfRow(*t, QStringLiteral("c1")) == QLatin1String("recording") &&
                                     statusOfRow(*t, QStringLiteral("c2")) == QLatin1String("alarm"); }, kWait));
  server.route("GET", "/api/v1/events", [](const FakeHttpServer::Request&) {
    return Response::error(500, QStringLiteral("internal"), QStringLiteral("이벤트 저장소 오류"));
  });
  server.route("GET", "/api/v1/cameras/", [](const FakeHttpServer::Request&) {
    return Response::error(502, QStringLiteral("bad_gateway"), QStringLiteral("노드 응답 없음"));
  }, true);
  t->reload();
  ASSERT_TRUE(waitUntil([&] { return !t->busy() && t->body()->state() == SState::Error; }, kWait));
  EXPECT_TRUE(t->findChild<QLabel*>(QStringLiteral("stateBannerText"))->text().contains(QStringLiteral("이벤트 상태를 새로 받지 못했습니다")));
  ASSERT_TRUE(waitUntil([&] { return statusOfRow(*t, QStringLiteral("c1")) == QLatin1String("unknown"); }, kWait));
  EXPECT_EQ(statusOfRow(*t, QStringLiteral("c2")), QStringLiteral("alarm"));  // 직전 ⚑ 는 흐리게 남는다
  EXPECT_FALSE(t->rowWidget(0)->isEnabled());

  events = json::array();
  server.route("GET", "/api/v1/events", [this](const FakeHttpServer::Request&) { return Response::json(200, {{"events", events}}); });
  t->reload();
  ASSERT_TRUE(waitUntil([&] { return !t->busy() && t->body()->state() == SState::Ready; }, kWait));
  ASSERT_TRUE(waitUntil([&] { return statusOfRow(*t, QStringLiteral("c2")) == QLatin1String("unknown"); }, kWait));
}

// 빈 상태의 [카메라 추가]: camera.manage 가 없으면 숨기지 않고 꺼 두고 툴팁에 이유(공통 규칙 '권한')
TEST_F(CameraTreeTest, EmptyStateAddCameraNeedsCameraManage) {
  cameras = json::array();
  net::SessionManager session;  // 로그인 전 = 전역 권한 없음
  auto t = loaded(&session);
  ASSERT_EQ(t->body()->state(), SState::Empty);
  auto* add = t->body()->findChild<QPushButton*>(QStringLiteral("stateAction"));
  ASSERT_TRUE(add);
  EXPECT_TRUE(add->isVisible());
  EXPECT_FALSE(add->isEnabled());
  EXPECT_EQ(add->toolTip(), QStringLiteral("권한: camera.manage 필요"));
  emit t->body()->actionRequested();
  EXPECT_TRUE(intents.isEmpty());
  // 권한을 보지 않는 트리(세션 없음)는 켜져 있다
  auto open = loaded();
  auto* add2 = open->body()->findChild<QPushButton*>(QStringLiteral("stateAction"));
  EXPECT_TRUE(add2->isEnabled());
  EXPECT_TRUE(add2->toolTip().isEmpty());
}

TEST_F(CameraTreeTest, SearchFilterChipsAndSse) {
  auto t = loaded();
  auto* search = t->findChild<QLineEdit*>(QStringLiteral("S1-08-search"));
  ASSERT_TRUE(search);
  QTest::keyClicks(search, QStringLiteral("bullet"));
  EXPECT_EQ(labels(t->rows()), (QStringList{QStringLiteral("정문"), QStringLiteral(" BulletCam1")}));
  search->clear();
  QTest::keyClicks(search, QStringLiteral("10.0.0.3"));  // 주소
  EXPECT_EQ(labels(t->rows()), (QStringList{QStringLiteral("정문"), QStringLiteral(" 보기만")}));
  search->clear();
  search->setText(QStringLiteral("정문"));  // 경로(지역 이름)로 찾으면 그 지역 카메라 전부(QTest::keyClicks 는 한글을 못 친다)
  EXPECT_EQ(t->rows().size(), 4u);
  search->clear();

  // 갱신 응답이 다 온 뒤에 SSE 를 보낸다(늦게 온 갱신 응답이 SSE 값을 덮지 않게)
  ASSERT_TRUE(waitUntil([&] { return !t->busy(); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return statusOfRow(*t, QStringLiteral("c2")) == QLatin1String("offline"); }, kWait));
  // SSE 가 다음 주기 갱신보다 먼저 바꾼다
  t->handleSse({QStringLiteral("camera_state"), json{{"camera", "c2"}, {"state", "online"}}, {}});
  t->handleSse({QStringLiteral("event"), json{{"camera_id", "c1"}, {"type", "intrusion"}, {"severity", 3}}, {}});
  t->handleSse({QStringLiteral("event"), json{{"camera_id", "c2"}, {"type", "motion"}, {"severity", 1}}, {}});  // 알람 아님
  ASSERT_TRUE(waitUntil([&] { return statusOfRow(*t, QStringLiteral("c1")) == QLatin1String("alarm"); }, kWait));
  EXPECT_EQ(statusOfRow(*t, QStringLiteral("c2")), QStringLiteral("online"));
  // c2 = 연결(online)만 · 녹화 모름 → 녹화 안 됨
  auto* norec = t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-not_recording"));
  EXPECT_EQ(norec->text(), QStringLiteral("녹화 안 됨 1"));

  t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-event"))->click();
  EXPECT_EQ(t->filter(), Filter::Alarm);
  EXPECT_TRUE(t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-event"))->isChecked());
  EXPECT_FALSE(t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-all"))->isChecked());
  EXPECT_EQ(labels(t->rows()), (QStringList{QStringLiteral("정문"), QStringLiteral(" 정문 PTZ-01")}));
  norec->click();
  EXPECT_EQ(t->filter(), Filter::NotRecording);
  EXPECT_EQ(labels(t->rows()), (QStringList{QStringLiteral("정문"), QStringLiteral(" BulletCam1")}));
  t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-offline"))->click();
  EXPECT_EQ(t->filter(), Filter::Offline);
  EXPECT_EQ(t->body()->state(), SState::Empty);  // 끊긴 카메라 없음 → 빈 상태(검색어 · 필터를 바꿔 보세요)
  t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-all"))->click();
  EXPECT_EQ(t->filter(), Filter::All);
  EXPECT_EQ(t->body()->state(), SState::Ready);
  norec->click();
  norec->click();  // 다시 누르면 전체
  EXPECT_EQ(t->filter(), Filter::All);
  EXPECT_TRUE(t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-all"))->isChecked());

  t->setQuery(QStringLiteral("없는 카메라"));
  EXPECT_EQ(t->body()->state(), SState::Empty);
}

TEST_F(CameraTreeTest, ServerSwitchingBandClearsStatesUntilReload) {
  auto t = loaded();
  ASSERT_TRUE(waitUntil([&] { return !t->busy() && statusOfRow(*t, QStringLiteral("c2")) == QLatin1String("offline"); }, kWait));
  auto chip = [&](const char* id) { return t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-") + QLatin1String(id)); };
  chip("offline")->click();  // 상태 필터를 건 채 전환이 시작되면
  ASSERT_EQ(t->filter(), Filter::Offline);
  t->setSwitching(true);
  EXPECT_EQ(t->property("treeState").toString(), QStringLiteral("switching"));
  EXPECT_TRUE(t->findChild<QWidget*>(QStringLiteral("S1-08-switching"))->isVisible());
  ASSERT_TRUE(waitUntil([&] { return statusOfRow(*t, QStringLiteral("c1")) == QLatin1String("unknown"); }, kWait));
  EXPECT_EQ(t->rows().size(), 4u);  // 목록은 남겨 둔다(끌어 놓기는 된다)
  EXPECT_EQ(t->findChild<QLabel*>(QStringLiteral("S1-08-count"))->text(), QStringLiteral("–/3"));  // 연결 수 모름
  // 칩 수도 모름(0 = 거짓 '없음'이 아니라 –) · 누를 수 없음 · 필터는 풀린다(거짓 빈 상태가 나오지 않게)
  EXPECT_EQ(t->filter(), Filter::All);
  EXPECT_EQ(chip("offline")->text(), QStringLiteral("끊김 –"));
  EXPECT_EQ(chip("not_recording")->text(), QStringLiteral("녹화 안 됨 –"));
  EXPECT_EQ(chip("event")->text(), QStringLiteral("이벤트 –"));
  for (const char* id : {"offline", "not_recording", "event"}) {
    EXPECT_FALSE(chip(id)->isEnabled()) << id;
    EXPECT_TRUE(chip(id)->toolTip().contains(QStringLiteral("서버 전환 중"))) << id;
  }
  EXPECT_TRUE(chip("all")->isEnabled());
  EXPECT_EQ(t->body()->state(), SState::Ready);

  t->setSwitching(false);
  t->reload();
  EXPECT_EQ(t->property("treeState").toString(), QStringLiteral("ready"));
  EXPECT_FALSE(t->findChild<QWidget*>(QStringLiteral("S1-08-switching"))->isVisible());
  ASSERT_TRUE(waitUntil([&] { return statusOfRow(*t, QStringLiteral("c1")) == QLatin1String("recording"); }, kWait));
  ASSERT_TRUE(waitUntil([&] { return chip("offline")->text() == QStringLiteral("끊김 1"); }, kWait));
  EXPECT_TRUE(chip("offline")->isEnabled());
  EXPECT_FALSE(chip("offline")->toolTip().contains(QStringLiteral("서버 전환 중")));
}

TEST_F(CameraTreeTest, MultiSelectAndFolderDragMimeFillGridFromEmptyCells) {
  auto t = loaded();
  const int c1 = t->rowOf(QStringLiteral("c1")), c2 = t->rowOf(QStringLiteral("c2")), c3 = t->rowOf(QStringLiteral("c3"));
  // 폴더 = 그 아래 볼 수 있는 카메라(LIVE 없는 c3 는 빠진다), 표시 순서
  std::unique_ptr<QMimeData> folder(t->dragMime(0));
  ASSERT_TRUE(folder);
  EXPECT_EQ(layout::parseCameraMime(folder.get()), (QStringList{QStringLiteral("c2"), QStringLiteral("c1")}));
  EXPECT_EQ(t->dragMime(c3), nullptr);

  // 클릭 하나 → Ctrl+클릭으로 더하기 → 고른 것 전부가 실린다
  QTest::mouseClick(t->rowWidget(c1), Qt::LeftButton);
  QTest::mouseClick(t->rowWidget(c2), Qt::LeftButton, Qt::ControlModifier);
  EXPECT_EQ(t->selectedKeys(), (QStringList{QStringLiteral("c2"), QStringLiteral("c1")}));
  EXPECT_TRUE(t->rowWidget(c2)->property("selected").toBool());
  std::unique_ptr<QMimeData> both(t->dragMime(c1));
  EXPECT_EQ(layout::parseCameraMime(both.get()), (QStringList{QStringLiteral("c2"), QStringLiteral("c1")}));
  // 고르지 않은 행을 끌면 그 행만
  std::unique_ptr<QMimeData> other(t->dragMime(0));
  EXPECT_EQ(layout::parseCameraMime(other.get()), (QStringList{QStringLiteral("c2"), QStringLiteral("c1")}));
  // Ctrl+클릭을 다시 하면 빠지고, Shift+클릭은 범위, Ctrl+A 는 전부
  QTest::mouseClick(t->rowWidget(c2), Qt::LeftButton, Qt::ControlModifier);
  EXPECT_EQ(t->selectedKeys(), QStringList{QStringLiteral("c1")});
  QTest::mouseClick(t->rowWidget(c2), Qt::LeftButton);
  QTest::mouseClick(t->rowWidget(c1), Qt::LeftButton, Qt::ShiftModifier);  // c2 ~ c1 = c2 · c3 · c1
  EXPECT_EQ(t->selectedCameras(), (QStringList{QStringLiteral("c2"), QStringLiteral("c3"), QStringLiteral("c1")}));
  EXPECT_EQ(t->rowOf(QStringLiteral("c3")), c3);
  t->setFocus();
  QTest::keyClick(t.get(), Qt::Key_A, Qt::ControlModifier);
  EXPECT_EQ(t->selectedKeys().size(), 4);

  layout::LayoutModel model;
  const QString tab = model.addTab(QStringLiteral("A"));
  model.setGridSize(tab, 2, 2);
  model.setCellCamera(tab, 0, 0, QStringLiteral("x"));
  gridview::GridView grid(&model, tab, nullptr);
  grid.resize(402, 302);
  grid.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&grid, kWait));  // 기본 5초는 부하에서 모자랄 수 있다
  const QPoint pos = grid.tileAt(0, 1)->geometry().center();
  QDragEnterEvent enter(pos, Qt::CopyAction, both.get(), Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(&grid, &enter);
  QDropEvent drop(QPointF(pos), Qt::CopyAction, both.get(), Qt::LeftButton, Qt::NoModifier);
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

TEST_F(CameraTreeTest, DoubleClickAndContextMenuIntentsWithPermissionTooltips) {
  auto t = loaded();
  const int c2 = t->rowOf(QStringLiteral("c2"));
  QTest::mouseDClick(t->rowWidget(c2), Qt::LeftButton);
  ASSERT_EQ(intents, QStringList{QStringLiteral("live.focusCamera")});
  EXPECT_EQ(last_args.value(QStringLiteral("camera")).toString(), QStringLiteral("c2"));

  std::unique_ptr<QMenu> menu(t->contextMenu(c2, nullptr));
  auto act = [&](QMenu* m, const char* name) { return m->findChild<QAction*>(QString::fromLatin1(name)); };
  act(menu.get(), "S1-08-menu-playback")->trigger();
  EXPECT_EQ(intents.last(), QStringLiteral("playback.open"));
  EXPECT_EQ(last_args.value(QStringLiteral("cameras")).toStringList(), QStringList{QStringLiteral("c2")});
  EXPECT_GT(last_args.value(QStringLiteral("at_us")).toLongLong(), 0);
  act(menu.get(), "S1-08-menu-download")->trigger();
  EXPECT_EQ(intents.last(), QStringLiteral("download.open"));
  EXPECT_LT(last_args.value(QStringLiteral("from_us")).toLongLong(), last_args.value(QStringLiteral("to_us")).toLongLong());
  act(menu.get(), "S1-08-menu-settings")->trigger();
  EXPECT_EQ(intents.last(), QStringLiteral("settings.open"));
  EXPECT_EQ(last_args.value(QStringLiteral("page")).toString(), QStringLiteral("camera"));
  EXPECT_EQ(last_args.value(QStringLiteral("camera")).toString(), QStringLiteral("c2"));
  act(menu.get(), "S1-08-menu-diagnose")->trigger();
  EXPECT_EQ(intents.last(), QStringLiteral("camera.diagnose"));
  EXPECT_EQ(last_args.value(QStringLiteral("camera")).toString(), QStringLiteral("c2"));
  act(menu.get(), "S1-08-menu-emap")->trigger();
  EXPECT_EQ(intents.last(), QStringLiteral("emap.open"));
  EXPECT_EQ(last_args.value(QStringLiteral("camera")).toString(), QStringLiteral("c2"));

  // 카메라 권한이 없으면 숨기지 않고 비활성 + 툴팁
  std::unique_ptr<QMenu> limited(t->contextMenu(t->rowOf(QStringLiteral("c3")), nullptr));
  QAction* play = act(limited.get(), "S1-08-menu-playback");
  EXPECT_TRUE(play->isVisible());
  EXPECT_FALSE(play->isEnabled());
  EXPECT_EQ(play->toolTip(), QStringLiteral("권한: PLAYBACK 필요"));
  EXPECT_FALSE(act(limited.get(), "S1-08-menu-emap")->isEnabled());
  EXPECT_TRUE(act(limited.get(), "S1-08-menu-settings")->isEnabled());
  // 폴더(카메라 여럿) = 한 대용 동작은 꺼지고 재생은 여럿
  std::unique_ptr<QMenu> folder(t->contextMenu(0, nullptr));
  EXPECT_FALSE(act(folder.get(), "S1-08-menu-diagnose")->isEnabled());
  EXPECT_FALSE(act(folder.get(), "S1-08-menu-diagnose")->toolTip().isEmpty());
  act(folder.get(), "S1-08-menu-playback")->trigger();
  EXPECT_EQ(last_args.value(QStringLiteral("cameras")).toStringList(), (QStringList{QStringLiteral("c2"), QStringLiteral("c1")}));

  // 오른쪽 클릭(합성 입력도) = 메뉴가 뜬다
  QTest::mouseClick(t->rowWidget(c2), Qt::RightButton);
  ASSERT_TRUE(waitUntil([&] {
    auto* m = t->findChild<QMenu*>(QStringLiteral("S1-08-menu"));
    return m && m->isVisible();
  }, kWait));
  t->findChild<QMenu*>(QStringLiteral("S1-08-menu"))->close();

  // 폴더 더블클릭 = 접기
  QTest::mouseDClick(t->rowWidget(0), Qt::LeftButton);
  EXPECT_EQ(t->rows().size(), 1u);
  EXPECT_FALSE(t->rows()[0].expanded);
}

TEST_F(CameraTreeTest, GlobalPermissionGatesSettingsAndDiagnostics) {
  net::SessionManager session;  // 로그인 전 = 전역 권한 없음
  auto t = loaded(&session);
  std::unique_ptr<QMenu> menu(t->contextMenu(t->rowOf(QStringLiteral("c1")), nullptr));
  QAction* settings = menu->findChild<QAction*>(QStringLiteral("S1-08-menu-settings"));
  EXPECT_FALSE(settings->isEnabled());
  EXPECT_EQ(settings->toolTip(), QStringLiteral("권한: camera.manage 필요"));
  EXPECT_FALSE(menu->findChild<QAction*>(QStringLiteral("S1-08-menu-diagnose"))->isEnabled());
  EXPECT_TRUE(menu->findChild<QAction*>(QStringLiteral("S1-08-menu-playback"))->isEnabled());
  // camera.manage 가 없으면 진단 API 를 부르지 않는다(상태는 SSE 로만)
  ASSERT_TRUE(waitUntil([&] { return !server.requests("GET", QStringLiteral("/api/v1/events")).isEmpty(); }, kWait));
  EXPECT_TRUE(server.requests("GET", QStringLiteral("/api/v1/cameras/c1/diagnostics")).isEmpty());
}

TEST_F(CameraTreeTest, KeyboardMovesExtendsAndActivates) {
  auto t = loaded();
  t->setFocus();
  QTest::keyClick(t.get(), Qt::Key_Down);
  EXPECT_EQ(t->currentRow(), 0);
  QTest::keyClick(t.get(), Qt::Key_Down);
  EXPECT_EQ(t->currentRow(), 1);
  QTest::keyClick(t.get(), Qt::Key_Down, Qt::ShiftModifier);
  EXPECT_EQ(t->selectedKeys().size(), 2);
  QTest::keyClick(t.get(), Qt::Key_Return);
  EXPECT_EQ(intents, QStringList{QStringLiteral("live.focusCamera")});
}

TEST_F(CameraTreeTest, LocateOpensFoldersAndClearsHidingFilters) {
  auto t = loaded();
  t->setExpanded(QStringLiteral("r:gate"), false);
  t->setFilter(Filter::NoPermission);
  ASSERT_EQ(t->rowOf(QStringLiteral("c2")), -1);
  ASSERT_TRUE(t->locate(QStringLiteral("c2")));
  EXPECT_EQ(t->filter(), Filter::All);
  EXPECT_EQ(t->selectedKeys(), QStringList{QStringLiteral("c2")});
  EXPECT_TRUE(t->rows()[0].expanded);

  t->setQuery(QStringLiteral("보기만"));
  ASSERT_TRUE(t->locate(QStringLiteral("c1")));
  EXPECT_TRUE(t->query().isEmpty());
  EXPECT_EQ(t->selectedKeys(), QStringList{QStringLiteral("c1")});
  // 그룹 모드인데 그룹 API 가 없으면 전체 모드로 가서 고른다
  t->setMode(Mode::Group);
  ASSERT_TRUE(t->locate(QStringLiteral("c1")));
  EXPECT_EQ(t->mode(), Mode::All);
  EXPECT_FALSE(t->locate(QStringLiteral("없는 카메라")));
}

TEST_F(CameraTreeTest, InstallAddsLeftDockAndLocateIntent) {
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx;
  ctx.rest = &rest;
  ctx.actions = &registry;
  ctx.window = &window;
  ctx.host = &host;
  screens::installCameraTree(ctx);

  auto* dock = window.findChild<QDockWidget*>(QStringLiteral("cameraTree"), Qt::FindDirectChildrenOnly);
  ASSERT_TRUE(dock);
  EXPECT_EQ(window.dockWidgetArea(dock), Qt::LeftDockWidgetArea);
  auto* tree = qobject_cast<CameraTree*>(dock->widget());
  ASSERT_TRUE(tree);
  ASSERT_TRUE(host.hasIntent(QStringLiteral("camera.locate")));
  ASSERT_TRUE(waitUntil([&] { return tree->body()->state() == SState::Ready; }, kWait));

  window.show();
  tree->setExpanded(QStringLiteral("r:gate"), false);
  host.invoke(QStringLiteral("camera.locate"), {{QStringLiteral("camera"), QStringLiteral("c2")}});
  EXPECT_TRUE(dock->isVisible());
  EXPECT_EQ(tree->selectedKeys(), QStringList{QStringLiteral("c2")});

  // tree.search(Ctrl+Shift+F) = 검색 칸(글자를 모두 골라 바로 바꿔 칠 수 있게)
  auto* search = tree->findChild<QLineEdit*>(QStringLiteral("S1-08-search"));
  search->setText(QStringLiteral("정문"));
  search->deselect();
  registry.action(QStringLiteral("tree.search"))->trigger();
  EXPECT_EQ(search->selectedText(), QStringLiteral("정문"));
}

TEST_F(CameraTreeTest, PeriodicRefreshPicksUpNewCamerasAndStates) {
  auto t = loaded();
  ASSERT_EQ(t->rowOf(QStringLiteral("c4")), -1);
  cameras.push_back({{"id", "c4"}, {"name", "새 카메라"}, {"host", "10.0.0.4"}, {"region_id", "gate"}, {"effective_perms", 1023}});
  events = json::array({{{"id", "e2"}, {"camera_id", "c4"}, {"severity", 3}}});
  t->setRefreshInterval(200);
  ASSERT_TRUE(waitUntil([&] { return statusOfRow(*t, QStringLiteral("c4")) == QLatin1String("alarm"); }, kWait));
  t->setRefreshInterval(0);
  EXPECT_EQ(t->rows()[0].count, 4);
}

// 캔버스 DCLogic 대조 — treeModes[].pick = setState({tree: id}): 누른 칸만 켜지고(.on) 행이 그 기준으로 바뀐다.
// 상태 필터 칩은 캔버스에 처리기가 없지만(장식) 화면 표(S1-08)의 동작대로 누르면 거르고 다시 누르면 전체.
TEST_F(CameraTreeTest, CanvasTreeModeHandlersSwitchSegmentAndRows) {
  server.route("GET", "/api/v1/groups", [](const FakeHttpServer::Request&) {
    return Response::json(200, json::parse(R"([{"id":"g1","name":"Group1 · 정문 감시","members":["c1"]}])"));
  });
  auto t = loaded();
  auto mode = [&](const char* id) { return t->findChild<QPushButton*>(QStringLiteral("S1-08-mode-") + QLatin1String(id)); };
  auto checked = [&] {
    QStringList on;
    for (const char* id : {"region", "group", "all"})
      if (mode(id)->isChecked()) on << QLatin1String(id);
    return on;
  };
  EXPECT_EQ(checked(), QStringList{QStringLiteral("region")});  // 처음 상태 tree: 'region'
  EXPECT_EQ(t->rows()[0].label, QStringLiteral("정문"));

  mode("group")->click();
  EXPECT_EQ(checked(), QStringList{QStringLiteral("group")});
  EXPECT_EQ(labels(t->rows()), (QStringList{QStringLiteral("Group1 · 정문 감시"), QStringLiteral(" 정문 PTZ-01"),
                                            QStringLiteral("그룹 없음"), QStringLiteral(" BulletCam1"), QStringLiteral(" 보기만")}));
  mode("all")->click();
  EXPECT_EQ(checked(), QStringList{QStringLiteral("all")});
  for (const Row& r : t->rows()) EXPECT_FALSE(r.folder);
  mode("region")->click();
  EXPECT_EQ(checked(), QStringList{QStringLiteral("region")});
  EXPECT_TRUE(t->rows()[0].folder);
  // API 로 바꿔도 세그먼트가 따라간다
  t->setMode(Mode::All);
  EXPECT_EQ(checked(), QStringList{QStringLiteral("all")});
}

TEST_F(CameraTreeTest, CanvasShapeHeaderSearchChipsWrapAndRowParts) {
  auto t = loaded();
  ASSERT_TRUE(waitUntil([&] { return !t->busy() && statusOfRow(*t, QStringLiteral("c2")) == QLatin1String("offline"); }, kWait));
  // 머리: "카메라" · 연결/전체 · ? — 아래 선은 S1-08-head
  ASSERT_TRUE(t->findChild<QWidget*>(QStringLiteral("S1-08-head")));
  EXPECT_EQ(t->findChild<QLineEdit*>(QStringLiteral("S1-08-search"))->placeholderText(), QStringLiteral("이름 · IP 검색"));
  // 칩 순서 · 줄 넘김(도크 폭 280 = 캔버스처럼 셋 + 하나)
  QStringList order;
  for (const char* id : {"all", "offline", "not_recording", "event"}) {
    auto* b = t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-") + QLatin1String(id));
    ASSERT_TRUE(b);
    EXPECT_LE(b->geometry().right(), t->width());
    order << b->text();
  }
  EXPECT_EQ(order, (QStringList{QStringLiteral("전체"), QStringLiteral("끊김 1"), QStringLiteral("녹화 안 됨 0"),
                                QStringLiteral("이벤트 0")}));
  auto* all = t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-all"));
  auto* event = t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-event"));
  EXPECT_GT(event->y(), all->y());  // 넷째 칩은 다음 줄
  EXPECT_FALSE(event->icon().isNull());
  // 행: 폴더는 개수 · 카메라는 상태 글자(끊김) — 툴팁에 상태 이름
  EXPECT_EQ(t->rowWidget(0)->property("count").toInt(), 3);
  QWidget* c2 = t->rowWidget(t->rowOf(QStringLiteral("c2")));
  EXPECT_EQ(c2->property("tag").toString(), QStringLiteral("끊김"));
  EXPECT_TRUE(c2->toolTip().contains(QStringLiteral("끊김")));
  EXPECT_TRUE(t->rowWidget(0)->toolTip().contains(QStringLiteral("끊김 있음")));  // 폴더에는 점 대신 툴팁
}

// 캔버스 치수(Main.dc.html .ph · .seg · .in · .chip · 목록 바탕) — 그림 대조에서 본 값을 시험으로 묶는다
TEST_F(CameraTreeTest, CanvasMetricsHeadCountSegmentSearchChipsAndListBackground) {
  for (ui::Theme theme : {ui::Theme::Dark, ui::Theme::Light}) {
    ui::ThemeManager::instance().setTheme(theme);
    auto t = loaded();
    ASSERT_TRUE(waitUntil([&] { return !t->busy() && statusOfRow(*t, QStringLiteral("c2")) == QLatin1String("offline"); }, kWait));
    QApplication::processEvents();
    // .ph: 제목 바로 뒤(간격 8) 개수, ? 는 오른쪽 끝
    auto* head = t->findChild<QWidget*>(QStringLiteral("S1-08-header"));
    auto* title = head->findChild<QLabel*>(QStringLiteral("sectionTitle"));
    auto* count = t->findChild<QLabel*>(QStringLiteral("S1-08-count"));
    ASSERT_TRUE(title && count);
    EXPECT_EQ(count->text(), QStringLiteral("1/3"));
    const int gap = count->geometry().left() - title->geometry().right() - 1;
    EXPECT_GE(gap, 6);
    EXPECT_LE(gap, 10);
    EXPECT_LT(count->geometry().right(), head->width() / 2);
    // .seg = 31(선 1 + 안쪽 2 + 단추 25) · .in = 31
    EXPECT_EQ(t->findChild<QWidget*>(QStringLiteral("S1-08-modes"))->height(), 31);
    EXPECT_EQ(t->findChild<QPushButton*>(QStringLiteral("S1-08-mode-region"))->height(), 25);
    EXPECT_EQ(t->findChild<QLineEdit*>(QStringLiteral("S1-08-search"))->height(), 31);
    // .chip = 21 높이 · 좌우 9 — '전체' 칩 폭은 캔버스 40 언저리(글꼴 차이만큼)
    for (const char* id : {"all", "offline", "not_recording", "event"})
      EXPECT_EQ(t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-") + QLatin1String(id))->height(), 21) << id;
    const int all_w = t->findChild<QToolButton*>(QStringLiteral("S1-08-filter-all"))->width();
    EXPECT_GE(all_w, 36);
    EXPECT_LE(all_w, 46);
    // 목록 바탕 = pn(행 아래 빈 곳 — 스크롤 영역 viewport · 행 묶음)
    auto* list = t->findChild<QWidget*>(QStringLiteral("S1-08-list"));
    const QImage img = t->grab().toImage();
    const QPoint below = list->mapTo(t.get(), QPoint(list->width() / 2, list->height() - 4));
    EXPECT_EQ(img.pixelColor(below).rgb(), ui::ThemeManager::instance().color(u"pn").rgb()) << ui::themeId(theme).toStdString();
  }
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}

// 키보드 초점 행 = 1px 강조(ac) 안쪽 테두리 — 선택 바탕(sel)과 따로, 트리에 초점이 있을 때만
TEST_F(CameraTreeTest, FocusedRowHasAccentRingOnlyWhileTreeHasFocus) {
  auto t = loaded();
  t->activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(t.get(), kWait));
  t->setFocus(Qt::TabFocusReason);
  ASSERT_TRUE(waitUntil([&] { return t->hasFocus(); }, kWait));
  const int c2 = t->rowOf(QStringLiteral("c2"));
  t->selectRow(c2);
  auto& tm = ui::ThemeManager::instance();
  auto edge = [&] {
    QWidget* w = t->rowWidget(c2);
    return w->grab().toImage().pixelColor(0, w->height() / 2).rgb();
  };
  EXPECT_EQ(edge(), tm.color(u"ac").rgb());
  t->clearFocus();
  ASSERT_TRUE(waitUntil([&] { return !t->hasFocus(); }, kWait));
  EXPECT_EQ(edge(), tm.color(u"sel").rgb());  // 초점이 없으면 선택 바탕만
}

// 조작 잠금(S1-18): 덮개가 주 창 위에 뜨면 트리를 흐리게(캔버스 dim 0.45), 덮개가 사라지면 되돌린다
TEST_F(CameraTreeTest, ControlLockCoverDimsTreeUntilRemoved) {
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx;
  ctx.rest = &rest;
  ctx.actions = &registry;
  ctx.window = &window;
  ctx.host = &host;
  screens::installCameraTree(ctx);
  auto* tree = qobject_cast<CameraTree*>(
      window.findChild<QDockWidget*>(QStringLiteral("cameraTree"), Qt::FindDirectChildrenOnly)->widget());
  ASSERT_TRUE(tree);
  window.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&window, kWait));
  EXPECT_FALSE(tree->controlLocked());

  ASSERT_TRUE(waitUntil([&] { return tree->body()->state() == SState::Ready && !tree->busy(); }, kWait));
  const int c2 = tree->rowOf(QStringLiteral("c2"));
  ASSERT_GE(c2, 0);

  // 이 시험의 덮개는 잠금 모듈 없이 이름만 같은 위젯 — 입력을 막는 것은 트리 자신이어야 한다
  auto* cover = new QWidget(host.overlayParent());
  cover->setObjectName(QStringLiteral("S1-18"));
  cover->show();
  ASSERT_TRUE(waitUntil([&] { return tree->controlLocked(); }, kWait));
  EXPECT_TRUE(tree->property("controlLocked").toBool());
  EXPECT_TRUE(tree->graphicsEffect());
  // 캔버스 pointer-events:none — 누름 · Ctrl+누름 · 더블클릭 · 오른쪽 클릭 · 키 · 끌기 · 칩 · 세그먼트 모두 아무 일도 없다
  QTest::mouseClick(tree->rowWidget(c2), Qt::LeftButton);
  QTest::mouseClick(tree->rowWidget(0), Qt::LeftButton, Qt::ControlModifier);
  EXPECT_TRUE(tree->selectedKeys().isEmpty());
  QTest::mouseDClick(tree->rowWidget(c2), Qt::LeftButton);
  QTest::mouseClick(tree->rowWidget(c2), Qt::RightButton);
  QTest::keyClick(tree, Qt::Key_Down);
  QTest::keyClick(tree, Qt::Key_A, Qt::ControlModifier);
  EXPECT_EQ(tree->currentRow(), -1);
  EXPECT_TRUE(tree->selectedKeys().isEmpty());
  EXPECT_TRUE(intents.isEmpty());
  EXPECT_FALSE(tree->findChild<QMenu*>(QStringLiteral("S1-08-menu")));
  QTest::mousePress(tree->rowWidget(c2), Qt::LeftButton, {}, QPoint(20, 10));
  QTest::mouseMove(tree->rowWidget(c2), QPoint(80, 14));
  QTest::mouseRelease(tree->rowWidget(c2), Qt::LeftButton, {}, QPoint(80, 14));
  EXPECT_TRUE(tree->selectedKeys().isEmpty());
  QTest::mouseClick(tree->findChild<QToolButton*>(QStringLiteral("S1-08-filter-offline")), Qt::LeftButton);
  QTest::mouseClick(tree->findChild<QPushButton*>(QStringLiteral("S1-08-mode-all")), Qt::LeftButton);
  EXPECT_EQ(tree->filter(), Filter::All);
  EXPECT_EQ(tree->mode(), Mode::Region);
  auto* search = tree->findChild<QLineEdit*>(QStringLiteral("S1-08-search"));
  QTest::keyClicks(search, QStringLiteral("bullet"));
  EXPECT_TRUE(search->text().isEmpty());

  // 다른 덮개(화면 잠금 · 토스트)는 상관없다
  auto* other = new QWidget(host.overlayParent());
  other->setObjectName(QStringLiteral("toast"));
  other->show();
  cover->deleteLater();
  ASSERT_TRUE(waitUntil([&] { return !tree->controlLocked(); }, kWait));
  EXPECT_FALSE(tree->graphicsEffect());
  delete other;
  // 풀리면 다시 된다
  QTest::mouseClick(tree->rowWidget(c2), Qt::LeftButton);
  EXPECT_EQ(tree->selectedKeys(), QStringList{QStringLiteral("c2")});
}

// 실제 잠금 모듈(LockManager)의 조작 잠금 + 떼어 낸(떠 있는) 도크 창: 덮개는 주 창에만 있지만 트리는 흐리고 막힌다
TEST_F(CameraTreeTest, RealControlLockBlocksFloatingDockTree) {
  ui::MainWindow window;
  actions::ActionRegistry registry;
  actions::registerDefaults(registry);
  screens::ScreenHost host(&window, &registry);
  screens::ScreenContext ctx;
  ctx.rest = &rest;
  ctx.actions = &registry;
  ctx.window = &window;
  ctx.host = &host;
  screens::installCameraTree(ctx);
  auto* dock = window.findChild<QDockWidget*>(QStringLiteral("cameraTree"), Qt::FindDirectChildrenOnly);
  auto* tree = qobject_cast<CameraTree*>(dock->widget());
  ASSERT_TRUE(tree);
  window.resize(1200, 800);
  window.show();
  ASSERT_TRUE(QTest::qWaitForWindowExposed(&window, kWait));
  dock->setFloating(true);
  ASSERT_TRUE(QTest::qWaitForWindowExposed(dock, kWait));
  ASSERT_TRUE(waitUntil([&] { return tree->body()->state() == SState::Ready && !tree->busy(); }, kWait));
  ASSERT_NE(tree->window(), &window);  // 따로 뜬 창

  auto locks = std::make_unique<screens::login::LockManager>(ctx);
  locks->setIdleIntervalMs(0);
  locks->setControlLock(true);
  ASSERT_EQ(locks->kind(), screens::login::LockManager::Kind::Control);
  ASSERT_TRUE(waitUntil([&] { return tree->controlLocked(); }, kWait));
  const int c2 = tree->rowOf(QStringLiteral("c2"));
  QTest::mouseClick(tree->rowWidget(c2), Qt::LeftButton);
  QTest::keyClick(tree, Qt::Key_Down);
  EXPECT_TRUE(tree->selectedKeys().isEmpty());
  EXPECT_EQ(tree->currentRow(), -1);

  locks.reset();  // 잠금이 끝나면(덮개가 지워지면) 되돌린다
  ASSERT_TRUE(waitUntil([&] { return !tree->controlLocked(); }, kWait));
  QTest::mouseClick(tree->rowWidget(c2), Qt::LeftButton);
  EXPECT_EQ(tree->selectedKeys(), QStringList{QStringLiteral("c2")});
}
