// src/app 종단 시험 — 가짜 노드 A · B(HTTP + Media)와 시험 영상(H.264 · H.265)으로
// 로그인 → 서버 레이아웃 → 라이브(tile_px) → 디코딩 · 표시 → Ctrl+4 저장 → 장애 조치 → 409 병합 → 단축키 저장.
// 다른 빌드 · 시험과 함께 돌 수 있으므로 모든 대기는 조건 대기 + 넉넉한 상한(kWaitMs)이다.
#include <set>

#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QLabel>
#include <QMenu>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTabBar>
#include <QTest>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "app/app_controller.h"
#include "app/app_live_source.h"
#include "app/login_dialog.h"
#include "common/clock.h"
#include "common/json_util.h"
#include "gridview/grid_view.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "net/session_manager.h"
#include "screens/screen_host.h"
#include "support/fake_http_server.h"
#include "support/fake_media_server.h"
#include "support/qt_test_util.h"
#include "support/sample_video.h"
#include "ui/app_bar.h"
#include "ui/main_window.h"
#include "video/latency_stats.h"

using namespace nvr::client;
using nvr::client::app::AppController;
using nvr::client::test::FakeHttpServer;
using nvr::client::test::FakeMediaServer;
using nvr::client::test::waitFor;
using nlohmann::json;
using Response = FakeHttpServer::Response;
using MsgType = nvr::media::MsgType;
using State = net::SessionManager::State;
using Conn = gridview::LiveStatus::Conn;

namespace {

const QString kPassword = QStringLiteral("비밀번호-1234");
constexpr int kWaitMs = 30000;

FakeMediaServer::Stream sampleStream(nvr::Codec codec) {
  FakeMediaServer::Stream s;
  s.codec = codec;
  s.width = 320;
  s.height = 240;
  s.profile = QStringLiteral("sub");
  s.fps = 30;
  for (const EncodedFrame& f : test::makeSampleStream(codec, 320, 240, 60, 30)) s.aus.push_back(*f.data);
  return s;
}

// 노드 A · B. 레이아웃 저장소(store)는 두 노드가 함께 본다(서버 쪽 복제 흉내).
struct AppTest : ::testing::Test {
  FakeHttpServer http_a, http_b;
  FakeMediaServer media_a, media_b;
  json store = json::parse(R"({
    "version": 1,
    "live": {"active_tab": "t1", "rotation": {"enabled": false, "pause_on_event": true},
             "tabs": [{"id": "t1", "name": "정문 감시", "dwell_s": 15, "in_rotation": true,
                       "grid": {"rows": 2, "cols": 2,
                                "cells": [{"r":0,"c":0,"camera":"cam1"}, {"r":0,"c":1,"camera":"cam2"}]}}]},
    "shortcuts": {"tab.new": "Ctrl+Alt+T"}
  })");

  void SetUp() override {
    test::tempDataDir();  // 시험마다 새 layout-cache.json · nodes.json · client.ini
    ASSERT_TRUE(http_a.listen());
    ASSERT_TRUE(http_b.listen());
    ASSERT_TRUE(media_a.listen());
    ASSERT_TRUE(media_b.listen());
    for (FakeMediaServer* m : {&media_a, &media_b}) {
      m->setStream(sampleStream(nvr::Codec::H264), QStringLiteral("cam1"));
      m->setStream(sampleStream(nvr::Codec::H265), QStringLiteral("cam2"));
      m->setAllowedTickets({QStringLiteral("tk-cam1"), QStringLiteral("tk-cam2"), QStringLiteral("tk-cam404")});
    }
    setup(http_a, media_a, "A");
    setup(http_b, media_b, "B");
  }

  json nodes(const QString& active) const {
    auto node = [&](const FakeHttpServer& s, const FakeMediaServer& m, const char* id) {
      return json{{"id", id}, {"url", ss(s.url().toString())}, {"media", ss(m.url())},
                  {"role", active == QLatin1String(id) ? "active" : "standby"}};
    };
    return json::array({node(http_a, media_a, "A"), node(http_b, media_b, "B")});
  }

  void setup(FakeHttpServer& s, FakeMediaServer& m, const char* id) {
    const QString name = QString::fromLatin1(id);
    s.route("POST", "/api/v1/auth/login", [this, name](const FakeHttpServer::Request& r) {
      if (r.json().value("password", "") != ss(kPassword))
        return Response::error(401, "unauthorized", QStringLiteral("사용자 이름 또는 비밀번호가 틀렸다"));
      return Response::json(200, {{"token", ss(QStringLiteral("tok-%1").arg(name))},
                                  {"user", {{"id", "u1"}, {"username", "admin"}}},
                                  {"permissions", json::array()},
                                  {"cluster", {{"nodes", nodes(name)}}}});
    });
    s.route("GET", "/api/v1/events/stream", [](const auto&) { return Response::sseStream(); });
    s.route("GET", "/api/v1/system/health", [](const auto&) {
      return Response::json(200, {{"cpu", 12.5}, {"memory", {{"percent", 40}}}});
    });
    s.route("GET", "/api/v1/cameras/", [&m, name](const FakeHttpServer::Request& r) {
      // /api/v1/cameras/<id>/media-endpoint
      const QString camera = r.path.section(QLatin1Char('/'), 4, 4);
      if (camera == QLatin1String("cam-forbidden"))
        return Response::error(403, "forbidden", QStringLiteral("이 카메라의 live 권한이 없다"));
      return Response::json(200, {{"endpoints", {{{"url", ss(m.url())}, {"node_id", ss(name)}}}},
                                  {"ticket", ss(QStringLiteral("tk-") + camera)}});
    }, true);
    s.route("GET", "/api/v1/cameras", [](const auto&) {
      return Response::json(200, json::array({{{"id", "cam1"}, {"name", "정문 카메라"}},
                                              {{"id", "cam2"}, {"name", "후문 카메라"}}}));
    });
    s.route("GET", "/api/v1/me/layout", [this](const auto&) { return Response::json(200, store); });
    s.route("PUT", "/api/v1/me/layout", [this](const FakeHttpServer::Request& r) {
      if (r.header("If-Match").toLongLong() != store.value("version", int64_t{0})) {
        Response res = Response::error(409, "conflict", QStringLiteral("레이아웃이 다른 곳에서 바뀌었다"));
        json body = json::parse(res.body.toStdString());
        body["layout"] = store;
        res.body = toBytes(body);
        return res;
      }
      const int64_t next = store.value("version", int64_t{0}) + 1;
      store = r.json();
      store["version"] = next;
      return Response::json(200, store);
    });
  }

  static gridview::TileWidget* tile(AppController& app, int r, int c) {
    return app.activeGrid() ? app.activeGrid()->tileAt(r, c) : nullptr;
  }
  static uint64_t displayed(AppController& app, int r, int c) {
    gridview::TileWidget* t = tile(app, r, c);
    return t && t->handle() ? t->handle()->pipeline()->latency().displayed : 0;
  }
  static Conn conn(AppController& app, int r, int c) {
    gridview::TileWidget* t = tile(app, r, c);
    return t && t->handle() ? t->handle()->status().conn : Conn::Idle;
  }
  static QList<FakeHttpServer::Request> puts(const FakeHttpServer& s) {
    return s.requests("PUT", QStringLiteral("/api/v1/me/layout"));
  }
};

}  // namespace

TEST_F(AppTest, EndToEndLiveLayoutAndFailover) {
  AppController::Options opt;
  opt.latency_overlay = true;  // --overlay
  AppController app(opt);
  QSignalSpy login_failed(&app, &AppController::loginFailed);
  QSignalSpy states(app.session(), &net::SessionManager::stateChanged);
  QSignalSpy merged(app.layoutSync(), &layout::LayoutSync::conflictMerged);
  app.start({http_a.url().toString(), http_b.url().toString()}, QStringLiteral("admin"), kPassword);

  // 1. 로그인 → 서버 레이아웃(2×2, 카메라 2개) · layout.shortcuts 반영
  ASSERT_TRUE(waitFor([&] {
    const layout::Tab* t = app.model()->tab(QStringLiteral("t1"));
    return t && t->grid.rows == 2 && app.activeGrid() && app.activeGrid()->tabId() == QLatin1String("t1");
  }, kWaitMs));
  EXPECT_EQ(app.session()->activeNodeId(), QStringLiteral("A"));
  EXPECT_EQ(app.actions()->key(QStringLiteral("tab.new")), QKeySequence(QStringLiteral("Ctrl+Alt+T")));
  EXPECT_EQ(app.tabBar()->count(), 1);
  EXPECT_EQ(app.tabBar()->tabText(0), QStringLiteral("정문 감시"));

  // 2. 두 타일에 라이브가 열리고 tile_px 가 OPEN_LIVE 에 실린다(티켓 HELLO)
  ASSERT_TRUE(waitFor([&] { return media_a.receivedOf(MsgType::OpenLive).size() >= 2; }, kWaitMs));
  std::set<std::string> opened, tickets;
  for (const auto& r : media_a.receivedOf(MsgType::OpenLive)) {
    opened.insert(r.json.value("camera", ""));
    EXPECT_EQ(r.json.value("stream", ""), "auto");
    ASSERT_TRUE(r.json.contains("tile_px")) << r.json.dump();
    EXPECT_GT(r.json["tile_px"].value("w", 0), 0);
    EXPECT_GT(r.json["tile_px"].value("h", 0), 0);
  }
  for (const auto& r : media_a.receivedOf(MsgType::Hello)) tickets.insert(r.json.value("ticket", ""));
  EXPECT_EQ(opened, (std::set<std::string>{"cam1", "cam2"}));
  EXPECT_EQ(tickets, (std::set<std::string>{"tk-cam1", "tk-cam2"}));
  const int first_h = media_a.receivedOf(MsgType::OpenLive)[0].json["tile_px"].value("h", 0);

  // 3. 디코딩 · 표시(왼쪽 H.264 · 오른쪽 H.265) · 지연 오버레이
  ASSERT_TRUE(waitFor([&] { return displayed(app, 0, 0) > 0 && displayed(app, 0, 1) > 0; }, kWaitMs));
  for (int c : {0, 1}) {
    gridview::TileWidget* t = tile(app, 0, c);
    ASSERT_TRUE(t && t->handle());
    EXPECT_EQ(t->handle()->status().conn, Conn::Live);
    EXPECT_EQ(t->handle()->status().video_size, QSize(320, 240));
    EXPECT_EQ(t->video()->overlayMode(), video::OverlayMode::Summary);  // --overlay = 요약
    const QString overlay = video::formatLatencyOverlay(t->handle()->pipeline()->latency());
    EXPECT_TRUE(overlay.contains(QStringLiteral("수신→표시  p50"))) << overlay.toStdString();
    EXPECT_TRUE(overlay.contains(QStringLiteral("서버 내부(tx−rx)  p50"))) << overlay.toStdString();
  }
  EXPECT_TRUE(waitFor([&] { return tile(app, 0, 0)->label().name == QStringLiteral("정문 카메라"); }, kWaitMs));

  // 4. SSE — 녹화 · 이벤트가 타일에(R12.4 형식)
  ASSERT_TRUE(waitFor([&] { return http_a.sseClientCount() > 0; }, kWaitMs));
  http_a.pushSse(QStringLiteral("recording_state"), {{"camera", "cam1"}, {"state", "recording"}}, QStringLiteral("1"));
  http_a.pushSse(QStringLiteral("event"),
                 {{"id", "e1"}, {"camera_id", "cam2"}, {"type", "motion"}, {"start_us", wallUs()}}, QStringLiteral("2"));
  EXPECT_TRUE(waitFor([&] {
    return tile(app, 0, 0)->states().count(gridview::TileState::T1Recording) &&
           tile(app, 0, 1)->states().count(gridview::TileState::T3Event);
  }, kWaitMs));
  // 녹화 상태를 받지 못한 카메라는 "녹화 안 됨" 이 아니라 중립(모름). 이 타일은 이벤트 중이라 배지는 이벤트 하나 —
  // 평상 "녹화 상태 모름" 은 그 자리를 내준다(docs/designs/fidelity/shared.md T3 · T3s, GridViewTest 의 T3 대조)
  EXPECT_EQ(tile(app, 0, 1)->recordingState(), gridview::RecordingState::Unknown);
  EXPECT_FALSE(tile(app, 0, 1)->badgeText().contains(QStringLiteral("녹화 안 됨"))) << tile(app, 0, 1)->badgeText().toStdString();
  EXPECT_TRUE(tile(app, 0, 1)->badgeText().startsWith(QStringLiteral("motion "))) << tile(app, 0, 1)->badgeText().toStdString();
  // 서버 리소스 폴링
  EXPECT_TRUE(waitFor([&] { return !http_a.requests("GET", QStringLiteral("/api/v1/system/health")).isEmpty(); },
                      kWaitMs));
  // 창 제목 = 제품 이름 — 사용자
  EXPECT_EQ(app.window()->windowTitle(), QStringLiteral("Open NVR — admin"));

  // 5. Ctrl+4(grid.layout.4x4) → 모델이 바뀌고 0.5초 디바운스 뒤 PUT(If-Match: 1)
  app.window()->activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(app.window()));
  QElapsedTimer since_key;
  since_key.start();
  QTest::keyClick(app.window(), Qt::Key_4, Qt::ControlModifier);
  EXPECT_EQ(app.model()->tab(QStringLiteral("t1"))->grid.rows, 4);
  EXPECT_TRUE(app.layoutSync()->dirty());
  EXPECT_TRUE(app.window()->findChild<QLabel*>(QStringLiteral("statusPending"))->isVisibleTo(app.window()));
  ASSERT_TRUE(waitFor([&] { return !puts(http_a).isEmpty(); }, kWaitMs));
  EXPECT_GE(since_key.elapsed(), 450);
  EXPECT_EQ(puts(http_a)[0].header("If-Match"), "1");
  EXPECT_EQ(puts(http_a)[0].json()["live"]["tabs"][0]["grid"].value("rows", 0), 4);
  ASSERT_TRUE(waitFor([&] { return store.value("version", 0) == 2 && !app.layoutSync()->dirty(); }, kWaitMs));
  EXPECT_FALSE(app.window()->findChild<QLabel*>(QStringLiteral("statusPending"))->isVisibleTo(app.window()));

  // 지연 오버레이 단축키(Ctrl+Shift+O): 요약 → 자세히 → 끔 → 요약
  for (auto want : {video::OverlayMode::Detail, video::OverlayMode::Off, video::OverlayMode::Summary}) {
    QTest::keyClick(app.window(), Qt::Key_O, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(app.overlayMode(), want);
    EXPECT_EQ(app.activeGrid()->overlayMode(), want);
  }

  // 타일이 작아졌다 — 같은 연결에서 CLOSE + 작은 tile_px 로 OPEN_LIVE, 새 단계 화면이 다시 나온다
  ASSERT_TRUE(waitFor([&] {
    return media_a.receivedOf(MsgType::Close).size() >= 2 && media_a.receivedOf(MsgType::OpenLive).size() >= 4;
  }, kWaitMs));
  EXPECT_EQ(media_a.receivedOf(MsgType::Hello).size(), 2u);  // 연결은 그대로
  EXPECT_LT(media_a.receivedOf(MsgType::OpenLive).back().json["tile_px"].value("h", 0), first_h);
  ASSERT_TRUE(waitFor([&] {
    return displayed(app, 0, 0) > 0 && displayed(app, 0, 1) > 0 && !tile(app, 0, 0)->handle()->status().switching &&
           !tile(app, 0, 1)->handle()->status().switching;
  }, kWaitMs));

  // 6. 노드 A 의 HTTP · Media 를 닫는다 → 노드 B 로 재로그인 · 알림 · 라이브 복원(로그인 대화 상자 없이)
  http_a.close();
  media_a.close();
  ASSERT_TRUE(waitFor([&] {
    return app.session()->state() == State::Online && app.session()->activeNodeId() == QLatin1String("B");
  }, kWaitMs));
  EXPECT_TRUE(waitFor([&] {
    return app.window()->statusBar()->currentMessage().contains(QStringLiteral("노드 B(Active) 로 전환됨"));
  }, kWaitMs)) << app.window()->statusBar()->currentMessage().toStdString();
  const uint64_t before_a = displayed(app, 0, 0), before_b = displayed(app, 0, 1);
  ASSERT_TRUE(waitFor([&] {
    return media_b.receivedOf(MsgType::OpenLive).size() >= 2 && conn(app, 0, 0) == Conn::Live &&
           conn(app, 0, 1) == Conn::Live && displayed(app, 0, 0) > before_a + 5 && displayed(app, 0, 1) > before_b + 5;
  }, kWaitMs));
  EXPECT_EQ(app.window()->findChild<QLabel*>(QStringLiteral("statusNode"))->text(), QStringLiteral("노드 B"));
  EXPECT_EQ(app.window()->findChild<QLabel*>(QStringLiteral("statusConnection"))->text(), QStringLiteral("연결됨"));
  EXPECT_EQ(login_failed.count(), 0);
  for (const auto& args : states) EXPECT_NE(args.at(0).value<State>(), State::LoggedOut);
  for (QWidget* w : QApplication::topLevelWidgets()) EXPECT_FALSE(qobject_cast<QDialog*>(w) && w->isVisible());

  // 7. 다른 PC 가 먼저 저장했다(서버 판 3, 탭 t2 추가) → 409 → 병합 후 서버 판으로 다시 저장
  store["version"] = 3;
  store["live"]["tabs"].push_back(json::parse(
      R"({"id":"t2","name":"다른 PC","dwell_s":15,"in_rotation":true,"grid":{"rows":1,"cols":1,"cells":[]}})"));
  app.actions()->action(QStringLiteral("grid.layout.3x3"))->trigger();
  ASSERT_TRUE(waitFor([&] { return store.value("version", 0) == 4 && !app.layoutSync()->dirty(); }, kWaitMs));
  const auto put_b = puts(http_b);
  ASSERT_GE(put_b.size(), 2);
  EXPECT_EQ(put_b[0].header("If-Match"), "2");  // 409
  EXPECT_EQ(put_b.back().header("If-Match"), "3");
  EXPECT_GE(merged.count(), 1);
  ASSERT_EQ(store["live"]["tabs"].size(), 2u);
  EXPECT_EQ(store["live"]["tabs"][0]["grid"].value("rows", 0), 3);
  EXPECT_EQ(store["live"]["tabs"][1].value("id", ""), "t2");
  EXPECT_EQ(app.tabBar()->count(), 2);

  // 8. 단축키 덮어쓰기 → layout.shortcuts 로 저장
  ASSERT_TRUE(app.actions()->setUserKey(QStringLiteral("grid.layout.2x2"), QKeySequence(QStringLiteral("Ctrl+Alt+2"))));
  ASSERT_TRUE(waitFor([&] {
    return store["shortcuts"].value("grid.layout.2x2", "") == "Ctrl+Alt+2" && !app.layoutSync()->dirty();
  }, kWaitMs)) << store.dump();
  EXPECT_EQ(store["shortcuts"].value("tab.new", ""), "Ctrl+Alt+T");
}

// 실패 상태: unauthorized → AuthFailed(재시도 멈춤) · 403 → Forbidden · 그 밖 → Error + 백오프 재시도
TEST_F(AppTest, LiveSourceFailureStates) {
  net::SessionManager session;
  session.login({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return session.state() == State::Online; }, kWaitMs));
  app::AppLiveSource source(&session);
  QObject owner;

  // 티켓이 거절되면 AuthFailed 로 멈춘다
  media_a.setAllowedTickets({QStringLiteral("other")});
  gridview::LiveHandle* denied = source.open(QStringLiteral("cam1"), QSize(320, 240), &owner);
  ASSERT_TRUE(waitFor([&] { return denied->status().conn == Conn::AuthFailed; }, kWaitMs));
  EXPECT_FALSE(denied->status().reason.isEmpty());
  QTest::qWait(2500);  // 백오프 첫 두 번(1 · 2초)이 지나도 다시 붙지 않는다
  EXPECT_EQ(media_a.receivedOf(MsgType::Hello).size(), 1u);
  EXPECT_EQ(denied->status().conn, Conn::AuthFailed);

  // media-endpoint 403 → Forbidden
  gridview::LiveHandle* forbidden = source.open(QStringLiteral("cam-forbidden"), QSize(320, 240), &owner);
  ASSERT_TRUE(waitFor([&] { return forbidden->status().conn == Conn::Forbidden; }, kWaitMs));

  // 모르는 카메라(Media ERROR not_found) → Error, 다음 시도 시각이 있고 1초 뒤 다시 시도한다
  media_a.setAllowedTickets({QStringLiteral("tk-cam404")});
  gridview::LiveHandle* missing = source.open(QStringLiteral("cam404"), QSize(320, 240), &owner);
  ASSERT_TRUE(waitFor([&] { return missing->status().conn == Conn::Error; }, kWaitMs));
  EXPECT_EQ(missing->status().attempt, 1);
  EXPECT_GT(missing->status().next_retry_us, monoUs());
  ASSERT_TRUE(waitFor([&] { return missing->status().attempt >= 2; }, kWaitMs));
  EXPECT_EQ(missing->status().conn, Conn::Error);

  EXPECT_EQ(source.liveCount(), 3);
  source.close(missing);
  delete missing;
  EXPECT_EQ(source.liveCount(), 2);
  delete denied;  // close 없이 지워도 정리된다
  EXPECT_EQ(source.liveCount(), 1);
}

// 로그인 뒤 화면 모듈을 한 번 설치하고, ScreenHost 에 쌓인 메뉴 항목으로 메뉴를 다시 만든다(기존 항목 유지)
TEST_F(AppTest, ScreensInstalledAfterLoginBuildMenu) {
  AppController app(AppController::Options{});
  ASSERT_NE(app.screenHost(), nullptr);
  EXPECT_FALSE(app.screensInstalled());
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.screensInstalled(); }, kWaitMs));
  EXPECT_TRUE(app.screenHost()->hasIntent(QStringLiteral("settings.open")));
  EXPECT_EQ(app.window()->findChild<QWidget*>(QStringLiteral("livePage")),
            app.tabBar()->parentWidget());  // 라이브 화면은 screens/live 의 LivePage

  QMenu* menu = app.window()->appBar()->mainMenu();
  auto names = [&] {
    QStringList out;
    for (QAction* a : menu->actions())
      if (!a->isSeparator()) out << (a->menu() ? a->menu()->objectName() : a->objectName());
    return out;
  };
  const QStringList before = names();
  EXPECT_TRUE(before.contains(QStringLiteral("workspace.live")));
  EXPECT_TRUE(before.contains(QStringLiteral("app.palette")));
  EXPECT_EQ(before.back(), QStringLiteral("app.quit"));

  app.screenHost()->addMenuAction(QStringLiteral("도구"), QStringLiteral("theme.toggle"));
  app.screenHost()->addMenuAction(QStringLiteral("파일"), QStringLiteral("app.fullscreen"));
  const QStringList after = names();
  for (const QString& n : before) EXPECT_TRUE(after.contains(n)) << n.toStdString();
  // 메뉴 순서(파일 → 도구)대로, 종료는 맨 끝
  const qsizetype file = after.indexOf(QStringLiteral("menu_파일")), tools = after.indexOf(QStringLiteral("menu_도구"));
  ASSERT_GE(file, 0);
  ASSERT_GE(tools, 0);
  EXPECT_LT(file, tools);
  EXPECT_EQ(after.back(), QStringLiteral("app.quit"));
  auto* sub = menu->findChild<QMenu*>(QStringLiteral("menu_도구"));
  ASSERT_NE(sub, nullptr);
  ASSERT_EQ(sub->actions().size(), 1);
  EXPECT_EQ(sub->actions()[0], app.actions()->action(QStringLiteral("theme.toggle")));
  EXPECT_EQ(menu->findChildren<QMenu*>(Qt::FindDirectChildrenOnly).size(), 2);  // 다시 만들어도 쌓이지 않는다
}

// 로그인하는 동안 S0 대화 상자를 '로그인 중'(입력 막음)으로 띄우고, 끝나면 닫는다. 실패하면 그 코드를 대화 상자가 기억해
// 다음 대화 상자가 실패 종류(비밀번호 틀림)로 보인다.
TEST_F(AppTest, LoginProgressDialogFollowsSession) {
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), QStringLiteral("틀린 비밀번호"));
  auto* progress = app.window()->findChild<app::LoginDialog*>(QStringLiteral("loginProgress"));
  ASSERT_NE(progress, nullptr);
  EXPECT_TRUE(progress->isVisible());
  EXPECT_EQ(progress->screen()->property("loginState").toString(), QStringLiteral("busy"));
  EXPECT_EQ(progress->user(), QStringLiteral("admin"));
  EXPECT_FALSE(progress->findChild<QWidget*>(QStringLiteral("loginPassword"))->isEnabled());
  QSignalSpy failed(&app, &AppController::loginFailed);
  ASSERT_TRUE(waitFor([&] { return failed.count() == 1; }, kWaitMs));
  ASSERT_TRUE(waitFor([&] { return !app.window()->findChild<app::LoginDialog*>(QStringLiteral("loginProgress")); }, kWaitMs));
  const auto error = failed.at(0).at(0).value<net::ApiError>();
  app::LoginDialog next;
  next.setError(QStringLiteral("로그인하지 못했다: %1").arg(error.message));
  EXPECT_EQ(next.screen()->property("loginState").toString(), QStringLiteral("bad_credentials"));

  // 다시 로그인 — 성공하면 닫힌다
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  EXPECT_NE(app.window()->findChild<app::LoginDialog*>(QStringLiteral("loginProgress")), nullptr);
  ASSERT_TRUE(waitFor([&] { return app.session()->state() == State::Online; }, kWaitMs));
  ASSERT_TRUE(waitFor([&] { return !app.window()->findChild<app::LoginDialog*>(QStringLiteral("loginProgress")); }, kWaitMs));
}
