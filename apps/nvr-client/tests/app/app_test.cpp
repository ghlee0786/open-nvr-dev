// src/app 종단 시험 — 가짜 노드 A · B(HTTP + Media)와 시험 영상(H.264 · H.265)으로
// 로그인 → 서버 레이아웃 → 라이브(tile_px) → 디코딩 · 표시 → Ctrl+4 저장 → 장애 조치 → 409 병합 → 단축키 저장.
// 다른 빌드 · 시험과 함께 돌 수 있으므로 모든 대기는 조건 대기 + 넉넉한 상한(kWaitMs)이다.
#include <functional>
#include <set>

#include <QFile>
#include <kcrypto/kcrypto.h>
#include <QRegularExpression>
#include <QFileInfo>
#include <QApplication>
#include <QInputDialog>
#include <QTimer>
#include <QDialog>
#include <QElapsedTimer>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QAction>
#include <QSignalSpy>
#include <QStatusBar>
#include <QTabBar>
#include <QTest>
#include <QToolButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <gtest/gtest.h>

#include "actions/action_registry.h"
#include "actions/command_palette.h"
#include "app/app_controller.h"
#include "app/app_live_source.h"
#include "app/login_dialog.h"
#include "app/menu_catalog.h"
#include "common/clock.h"
#include "common/json_util.h"
#include "gridview/grid_view.h"
#include "monitors/window_manager.h"
#include "common/paths.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "net/session_manager.h"
#include "net/tls_trust.h"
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
                                  {"resume_secret", "sec"},
                                  {"user", {{"id", "u1"}, {"username", "admin"}}},
                                  {"permissions", json::array()},
                                  {"cluster", {{"nodes", nodes(name)}}}});
    });
    // 세션 재개(PRD R7.7, U-046 카드 2a) — 장애 조치는 비밀번호 로그인이 아니라 토큰 + resume_secret. 응답은 로그인과 같은 모양
    s.route("POST", "/api/v1/auth/resume", [this, name](const FakeHttpServer::Request& r) {
      if (r.json().value("resume_secret", "") != "sec" || r.json().value("token", "").empty())
        return Response::json(401, {{"error", {{"code", "reauth_required"}, {"message", "세션을 모른다"}}}});
      return Response::json(200, {{"token", ss(QStringLiteral("tok-%1").arg(name))},
                                  {"resume_secret", "sec"},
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

  // 지연 오버레이 단축키(Ctrl+Shift+I): 요약 → 자세히 → 끔 → 요약
  for (auto want : {video::OverlayMode::Detail, video::OverlayMode::Off, video::OverlayMode::Summary}) {
    QTest::keyClick(app.window(), Qt::Key_I, Qt::ControlModifier | Qt::ShiftModifier);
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
  // 배너 ⑤(U-046 카드 3 · PRD R7.7) — 새 Active 의 SSE cluster: 전환 순간은 max_gap_ms null, 다 잰 뒤 같은 event · epoch 로 값
  {
    auto* banner_text = app.window()->findChild<QLabel*>(QStringLiteral("S1-17-text"));
    ASSERT_NE(banner_text, nullptr);
    ASSERT_TRUE(waitFor([&] { return http_b.sseClientCount() >= 1; }, kWaitMs));
    http_b.pushSse(QStringLiteral("cluster"), {{"state", "active"}, {"active_node", "B"}, {"event", "failover"}, {"epoch", 8}, {"max_gap_ms", nullptr}});
    http_b.pushSse(QStringLiteral("cluster"), {{"state", "active"}, {"active_node", "B"}, {"event", "peer_down"}, {"epoch", 8}, {"max_gap_ms", 99000}});  // 전환 이벤트만
    QTest::qWait(300);
    EXPECT_FALSE(banner_text->text().contains(QStringLiteral("녹화 공백"))) << banner_text->text().toStdString();
    http_b.pushSse(QStringLiteral("cluster"), {{"state", "active"}, {"active_node", "B"}, {"event", "failover"}, {"epoch", 8}, {"max_gap_ms", 8200}});
    EXPECT_TRUE(waitFor([&] { return banner_text->text().endsWith(QStringLiteral(" · 녹화 공백 최대 9초")); }, kWaitMs))
        << banner_text->text().toStdString();
  }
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

// 미리 연결 — OPEN_LIVE{prefetch:true} 하나로 열어 두고 open 이 이어받아 play. 안 쓴 것은 버린다
TEST_F(AppTest, LiveSourcePrefetchIsAdoptedByOpen) {
  net::SessionManager session;
  session.login({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return session.state() == State::Online; }, kWaitMs));
  app::AppLiveSource source(&session);
  QObject owner;

  source.prefetch({{QStringLiteral("cam1"), QSize(320, 240)}, {QStringLiteral("cam2"), QSize(320, 240)}});
  EXPECT_EQ(source.liveCount(), 2);
  ASSERT_TRUE(waitFor([&] { return media_a.receivedOf(MsgType::OpenLive).size() == 2; }, kWaitMs));
  for (const auto& r : media_a.receivedOf(MsgType::OpenLive)) EXPECT_EQ(r.json.value("prefetch", false), true) << r.json.dump();
  EXPECT_TRUE(media_a.receivedOf(MsgType::Control).empty());

  // 같은 카메라의 open 이 이어받는다 — 새 OPEN_LIVE 없이 play
  gridview::LiveHandle* h = source.open(QStringLiteral("cam1"), QSize(320, 240), &owner);
  ASSERT_NE(h, nullptr);
  EXPECT_EQ(h->parent(), &owner);
  ASSERT_TRUE(waitFor([&] { return media_a.receivedOf(MsgType::Control).size() == 1; }, kWaitMs));
  EXPECT_EQ(media_a.receivedOf(MsgType::Control)[0].json.value("op", ""), "play");
  EXPECT_EQ(media_a.receivedOf(MsgType::OpenLive).size(), 2u);
  ASSERT_TRUE(waitFor([&] { return h->status().conn == Conn::Live && h->pipeline()->latency().decoded > 0; }, kWaitMs));

  // 이어받지 않은 cam2 만 버린다
  source.cancelPrefetch();
  EXPECT_EQ(source.liveCount(), 1);
  ASSERT_TRUE(waitFor([&] { return media_a.connectionCount() == 1; }, kWaitMs));
  EXPECT_EQ(h->status().conn, Conn::Live);

  // 크기가 많이 다르면 같은 연결에서 새 단계로 다시 연다(prefetch 아님)
  media_a.clearReceived();
  source.prefetch({{QStringLiteral("cam2"), QSize(160, 120)}});
  ASSERT_TRUE(waitFor([&] { return media_a.receivedOf(MsgType::OpenLive).size() == 1; }, kWaitMs));
  ASSERT_NE(source.open(QStringLiteral("cam2"), QSize(640, 480), &owner), nullptr);
  ASSERT_TRUE(waitFor([&] { return media_a.receivedOf(MsgType::OpenLive).size() == 2; }, kWaitMs));
  EXPECT_FALSE(media_a.receivedOf(MsgType::OpenLive)[1].json.contains("prefetch"));
  EXPECT_EQ(media_a.receivedOf(MsgType::Hello).size(), 1u);
}

// SB8 — 순환이 넘기기 2초 전에 다음 탭을 미리 연결하고, 넘어가면 그 연결을 이어받는다(조립 종단)
TEST_F(AppTest, RotationPrefetchesNextTabAndAdopts) {
  store["live"]["rotation"]["enabled"] = true;
  store["live"]["tabs"] = json::parse(R"([
    {"id": "t1", "name": "A", "dwell_s": 4, "in_rotation": true, "grid": {"rows": 1, "cols": 1, "cells": [{"r":0,"c":0,"camera":"cam1"}]}},
    {"id": "t2", "name": "B", "dwell_s": 60, "in_rotation": true, "grid": {"rows": 1, "cols": 1, "cells": [{"r":0,"c":0,"camera":"cam2"}]}}])");
  AppController app{AppController::Options{}};
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  const auto opens = [&](const char* camera) {
    std::vector<json> out;
    for (const auto& r : media_a.receivedOf(MsgType::OpenLive))
      if (r.json.value("camera", "") == camera) out.push_back(r.json);
    return out;
  };
  ASSERT_TRUE(waitFor([&] { return !opens("cam1").empty(); }, kWaitMs));
  EXPECT_FALSE(opens("cam1")[0].contains("prefetch"));
  ASSERT_TRUE(waitFor([&] { return !opens("cam2").empty(); }, kWaitMs));
  EXPECT_EQ(app.model()->layout().active_tab, "t1");  // 아직 넘어가지 않았다
  EXPECT_EQ(opens("cam2")[0].value("prefetch", false), true) << opens("cam2")[0].dump();
  EXPECT_TRUE(media_a.receivedOf(MsgType::Control).empty());

  ASSERT_TRUE(waitFor([&] { return app.model()->layout().active_tab == "t2"; }, kWaitMs));
  ASSERT_TRUE(waitFor([&] { return displayed(app, 0, 0) > 0; }, kWaitMs));
  // 가짜 서버는 미리 연결 중에도 프레임을 보내 표시가 먼저 참이 될 수 있다 — play 가 닿을 때까지 기다린다(TLS 라 조금 늦다)
  ASSERT_TRUE(waitFor([&] { return !media_a.receivedOf(MsgType::Control).empty(); }, kWaitMs));
  ASSERT_EQ(media_a.receivedOf(MsgType::Control).size(), 1u);
  EXPECT_EQ(media_a.receivedOf(MsgType::Control)[0].json.value("op", ""), "play");
  QTest::qWait(1500);  // 크기 재조정(디바운스)과 미리 연결 정리가 지나도
  EXPECT_EQ(opens("cam2").size(), 1u);  // 다시 열지 않는다
  EXPECT_EQ(app.liveSource()->liveCount(), 1);
  EXPECT_EQ(conn(app, 0, 0), Conn::Live);
}

namespace {

// 아랫줄 메뉴를 펼친 모양(aboutToShow) — 구분선은 빼고, 하위 메뉴는 그 안 항목까지
QList<QAction*> shownItems(ui::AppBar* bar, const QString& name) {
  QMenu* menu = bar->findChild<QToolButton*>(QStringLiteral("menuBar_") + name)->menu();
  emit menu->aboutToShow();
  QList<QAction*> out;
  std::function<void(QMenu*)> walk = [&](QMenu* m) {
    for (QAction* a : m->actions()) {
      if (a->isSeparator()) continue;
      if (a->menu())
        walk(a->menu());
      else
        out << a;
    }
  };
  walk(menu);
  return out;
}

QAction* shownItem(ui::AppBar* bar, const QString& name, const QString& id) {
  for (QAction* a : shownItems(bar, name))
    if (a->objectName() == id) return a;
  return nullptr;
}

QStringList shownIds(ui::AppBar* bar, const QString& name) {
  QStringList out;
  for (QAction* a : shownItems(bar, name)) out << a->objectName();
  return out;
}

// 메뉴 한 줄의 단축키 칸(글자의 탭 뒤)
QString keyText(const QAction* a) {
  const qsizetype tab = a->text().indexOf(QLatin1Char('\t'));
  return tab < 0 ? QString() : a->text().mid(tab + 1);
}

}  // namespace

// 로그인 뒤 화면 모듈을 한 번 설치하고, 구성표(app/menu_catalog) + ScreenHost 에 쌓인 항목으로 메뉴 9개를 채운다.
// 하위 메뉴 9개는 다시 만들어도 같은 객체다(알람 창 AppBar 가 mainMenu() 의 항목을 복사해 둔다).
TEST_F(AppTest, ScreensInstalledAfterLoginBuildMenu) {
  AppController app(AppController::Options{});
  ASSERT_NE(app.screenHost(), nullptr);
  EXPECT_FALSE(app.screensInstalled());
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.screensInstalled(); }, kWaitMs));
  EXPECT_TRUE(app.screenHost()->hasIntent(QStringLiteral("settings.open")));
  EXPECT_EQ(app.window()->findChild<QWidget*>(QStringLiteral("livePage")),
            app.tabBar()->parentWidget());  // 라이브 화면은 screens/live 의 LivePage

  ui::AppBar* bar = app.window()->appBar();
  QMenu* menu = bar->mainMenu();
  auto subs = [&] {
    QList<QMenu*> out;
    for (QAction* a : menu->actions()) {
      EXPECT_NE(a->menu(), nullptr) << a->objectName().toStdString();  // 하위 메뉴 밖 항목은 없다
      if (a->menu()) out << a->menu();
    }
    return out;
  };
  const QList<QMenu*> before = subs();
  ASSERT_EQ(before.size(), 9);
  for (int i = 0; i < 9; ++i) {
    const QString name = screens::ScreenHost::menuNames()[i];
    EXPECT_EQ(before[i]->title(), name);
    EXPECT_EQ(before[i]->objectName(), QStringLiteral("menu_") + name);
    // 묶음 사이에만 구분선 — 맨 앞 · 맨 뒤 · 연달아 두 개는 없다
    const QList<QAction*> items = before[i]->actions();
    ASSERT_FALSE(items.isEmpty()) << name.toStdString();
    EXPECT_FALSE(items.front()->isSeparator()) << name.toStdString();
    EXPECT_FALSE(items.back()->isSeparator()) << name.toStdString();
    for (qsizetype k = 1; k < items.size(); ++k)
      EXPECT_FALSE(items[k - 1]->isSeparator() && items[k]->isSeparator()) << name.toStdString();
    // 아랫줄 메뉴 9개 모두 항목이 1개 이상('항목 없음' 이 아니다)
    const QList<QAction*> shown = shownItems(bar, name);
    ASSERT_FALSE(shown.isEmpty()) << name.toStdString();
    EXPECT_FALSE(shown.front()->objectName().isEmpty()) << name.toStdString();
  }

  // 구성표의 자리 + 화면 모듈이 넣은 것
  const QStringList file = shownIds(bar, QStringLiteral("파일"));
  EXPECT_EQ(file.mid(0, 3), (QStringList{QStringLiteral("export.open"), QStringLiteral("download.open"),
                                         QStringLiteral("export.requests")}));
  EXPECT_EQ(file.count(QStringLiteral("app.lock")), 1);  // 화면 모듈도 넣었지만 표의 자리 하나에만
  EXPECT_EQ(file.back(), QStringLiteral("app.quit"));
  EXPECT_TRUE(shownIds(bar, QStringLiteral("보기")).contains(QStringLiteral("live.events.toggle")));
  EXPECT_TRUE(shownIds(bar, QStringLiteral("보기")).contains(QStringLiteral("grid.layout.8x8")));  // 하위 메뉴 "그리드"
  EXPECT_TRUE(shownIds(bar, QStringLiteral("카메라")).contains(QStringLiteral("camera.add")));
  EXPECT_TRUE(shownIds(bar, QStringLiteral("카메라")).contains(QStringLiteral("ptz.preset.9")));  // 하위 메뉴 "PTZ"
  EXPECT_TRUE(shownIds(bar, QStringLiteral("재생")).contains(QStringLiteral("playback.export")));
  EXPECT_TRUE(shownIds(bar, QStringLiteral("이벤트")).contains(QStringLiteral("alarm.done")));
  EXPECT_TRUE(shownIds(bar, QStringLiteral("도구")).contains(QStringLiteral("settings.page.shortcuts")));
  const QStringList windows = shownIds(bar, QStringLiteral("창"));
  for (const char* id : {"window.detach.new", "window.send.1", "window.send.fullscreen", "monitors.arrange",
                         "window.tool.alarm", "window.tool.emap", "window.tool.health"})
    EXPECT_TRUE(windows.contains(QLatin1StringView(id))) << id;
  EXPECT_EQ(shownIds(bar, QStringLiteral("도움말")),
            (QStringList{QStringLiteral("help.shortcuts"), QStringLiteral("help.about")}));
  // 관리 = MainWindow 에 등록된 설정 페이지마다 "<페이지 이름>…"
  const QStringList admin = shownIds(bar, QStringLiteral("관리"));
  for (const QString& page : app.window()->settingsPageIds())
    EXPECT_TRUE(admin.contains(screens::ScreenHost::settingsPageActionId(page))) << page.toStdString();
  EXPECT_EQ(admin.size(), app.window()->settingsPageIds().size());
  QAction* roles = shownItem(bar, QStringLiteral("관리"), QStringLiteral("settings.page.roles"));
  ASSERT_NE(roles, nullptr);
  EXPECT_EQ(roles->text(), QStringLiteral("사용자 · 권한…"));
  roles->trigger();
  EXPECT_EQ(app.window()->workspace(), Workspace::Settings);
  EXPECT_EQ(app.window()->currentSettingsPage(), QStringLiteral("roles"));

  // 화면 모듈이 더 넣으면 다시 만든다 — 표에 없는 것은 그 메뉴의 화면 모듈 자리에, 끝내기는 맨 끝 그대로
  app.screenHost()->addMenuAction(QStringLiteral("도구"), QStringLiteral("theme.toggle"));
  app.screenHost()->addMenuAction(QStringLiteral("파일"), QStringLiteral("app.fullscreen"));
  EXPECT_EQ(shownIds(bar, QStringLiteral("도구")).back(), QStringLiteral("theme.toggle"));
  EXPECT_TRUE(shownIds(bar, QStringLiteral("파일")).contains(QStringLiteral("app.fullscreen")));
  EXPECT_EQ(shownIds(bar, QStringLiteral("파일")).back(), QStringLiteral("app.quit"));
  EXPECT_EQ(subs(), before);  // 하위 메뉴는 그대로(쌓이지 않는다)
  // 메뉴 항목을 누르면 그 동작이 실행된다
  QSignalSpy fullscreen(app.actions()->action(QStringLiteral("app.fullscreen")), &QAction::triggered);
  shownItem(bar, QStringLiteral("파일"), QStringLiteral("app.fullscreen"))->trigger();
  EXPECT_EQ(fullscreen.count(), 1);
}

// V2 · R12.4: SSE security_alert(계정 잠김 즉시 통보)는 상태 표시줄에 남긴다 — 모달 없이, 심각도 · 사용자 · IP 를 보인다
TEST_F(AppTest, SecurityAlertShowsInStatusBar) {
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.screensInstalled(); }, kWaitMs));
  auto* label = app.window()->findChild<QLabel*>(QStringLiteral("statusSecurity"));
  ASSERT_NE(label, nullptr);
  EXPECT_TRUE(label->isHidden());
  ASSERT_TRUE(waitFor([&] { return http_a.sseClientCount() > 0; }, kWaitMs));
  http_a.pushSse(QStringLiteral("security_alert"),
                 {{"kind", "account_locked"}, {"user", "kim.op"}, {"ip", "10.0.0.5"}, {"ts_us", wallUs()}, {"severity", "warning"}},
                 QStringLiteral("1"));
  ASSERT_TRUE(waitFor([&] { return !label->isHidden(); }, kWaitMs));
  EXPECT_TRUE(label->text().contains(QStringLiteral("계정 잠김"))) << label->text().toStdString();
  EXPECT_TRUE(label->text().contains(QStringLiteral("kim.op"))) << label->text().toStdString();
  EXPECT_TRUE(label->toolTip().contains(QStringLiteral("10.0.0.5"))) << label->toolTip().toStdString();
  EXPECT_EQ(label->property("severity").toString(), QStringLiteral("warning"));
  EXPECT_EQ(QApplication::activeModalWidget(), nullptr);
  // 관리 권한 계정이 잠기면 critical — 두 건째는 건수가 늘고 심각도는 높은 쪽
  http_a.pushSse(QStringLiteral("security_alert"),
                 {{"kind", "account_locked"}, {"user", "sec.admin"}, {"ip", "10.0.0.9"}, {"ts_us", wallUs()}, {"severity", "critical"}},
                 QStringLiteral("2"));
  ASSERT_TRUE(waitFor([&] { return label->text().contains(QStringLiteral("sec.admin")); }, kWaitMs));
  EXPECT_TRUE(label->text().contains(QStringLiteral("2건"))) << label->text().toStdString();
  EXPECT_EQ(label->property("severity").toString(), QStringLiteral("critical"));
  EXPECT_TRUE(label->toolTip().contains(QStringLiteral("10.0.0.5")) && label->toolTip().contains(QStringLiteral("10.0.0.9")));
  // 리뷰 MINOR 1: 계정 이름은 로그인 시도자가 정한 값 — 서식으로 해석하지 않고 글자 그대로(라벨 PlainText · 툴팁 이스케이프)
  http_a.pushSse(QStringLiteral("security_alert"),
                 {{"kind", "account_locked"}, {"user", "<b>x</b>"}, {"ip", "10.0.0.7"}, {"ts_us", wallUs()}, {"severity", "warning"}},
                 QStringLiteral("3"));
  ASSERT_TRUE(waitFor([&] { return label->text().contains(QStringLiteral("3건")); }, kWaitMs));
  EXPECT_EQ(label->textFormat(), Qt::PlainText);
  EXPECT_TRUE(label->text().endsWith(QStringLiteral("<b>x</b>"))) << label->text().toStdString();
  EXPECT_TRUE(label->toolTip().contains(QStringLiteral("&lt;b&gt;x&lt;/b&gt;"))) << label->toolTip().toStdString();
  EXPECT_FALSE(label->toolTip().contains(QStringLiteral("<b>x</b>"))) << label->toolTip().toStdString();

  // 리뷰 F1: 관리 세션이 끝나면 통보를 남기지 않는다 — 로그아웃하면 숨김 · 글 · 툴팁 · 심각도가 비고,
  // 다른 사용자로 다시 로그인한 뒤에도 앞 세션의 계정 · IP 가 보이지 않는다
  app.session()->logout();
  EXPECT_TRUE(label->isHidden());
  EXPECT_TRUE(label->text().isEmpty()) << label->text().toStdString();
  EXPECT_TRUE(label->toolTip().isEmpty()) << label->toolTip().toStdString();
  EXPECT_FALSE(label->property("severity").isValid());
  app.session()->login({http_a.url().toString()}, QStringLiteral("operator1"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.session()->state() == net::SessionManager::State::Online; }, kWaitMs));
  EXPECT_TRUE(label->isHidden());
  for (const char* old : {"kim.op", "sec.admin", "10.0.0.5", "10.0.0.9"}) {
    EXPECT_FALSE(label->text().contains(QLatin1String(old))) << old;
    EXPECT_FALSE(label->toolTip().contains(QLatin1String(old))) << old;
  }
}

// S1-01: 주 창 AppBar 에 로그인한 사용자 "admin ▾" — 메뉴는 세션 잠금 · 로그아웃(키맵 동작 그대로). 로그아웃하면 숨는다.
TEST_F(AppTest, AppBarShowsLoggedInUser) {
  AppController app(AppController::Options{});
  auto* user = app.window()->appBar()->findChild<QToolButton*>(QStringLiteral("userMenuButton"));
  ASSERT_NE(user, nullptr);
  EXPECT_TRUE(user->isHidden());  // 로그인 전에는 없다
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.screensInstalled(); }, kWaitMs));
  EXPECT_FALSE(user->isHidden());
  EXPECT_EQ(user->text(), QStringLiteral("admin"));
  const QList<QAction*> items = app.window()->appBar()->userMenu()->actions();
  ASSERT_NE(app.actions()->action(QStringLiteral("app.lock")), nullptr);
  ASSERT_NE(app.actions()->action(QStringLiteral("alarm.logout")), nullptr);
  EXPECT_EQ(items, (QList<QAction*>{app.actions()->action(QStringLiteral("app.lock")),
                                    app.actions()->action(QStringLiteral("alarm.logout"))}));

  app.session()->logout();
  EXPECT_TRUE(user->isHidden());
}

// spare 28: AppBar 위치 표시(crumb)는 로그인 응답의 site.name(PRD R12 · R14 — 비면 이름 자리를 비운다). 로그아웃하면 숨는다.
TEST_F(AppTest, AppBarCrumbShowsSiteNameFromLogin) {
  http_a.route("POST", "/api/v1/auth/login", [this](const FakeHttpServer::Request&) {
    return Response::json(200, {{"token", "tok-a"},
                                {"user", {{"id", "u1"}, {"username", "admin"}}},
                                {"permissions", json::array()},
                                {"cluster", {{"nodes", nodes(QStringLiteral("A"))}}},
                                {"site", {{"name", "<b>관제센터</b> A"}}}});  // 태그가 든 이름 — 글자 그대로(PlainText 정책)
  });
  AppController app(AppController::Options{});
  auto* crumb = app.window()->appBar()->findChild<QLabel*>(QStringLiteral("appCrumb"));
  ASSERT_NE(crumb, nullptr);
  EXPECT_TRUE(crumb->isHidden());
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.screensInstalled(); }, kWaitMs));
  EXPECT_EQ(crumb->text(), QStringLiteral("<b>관제센터</b> A"));
  EXPECT_EQ(crumb->textFormat(), Qt::PlainText);
  EXPECT_FALSE(crumb->isHidden());
  app.session()->logout();
  EXPECT_TRUE(crumb->isHidden());
}

// spare 26 MINOR: 로그아웃하면 작업 공간은 첫 탭(라이브)으로, 라이브 「자동 저장됨」 시각은 비운다 — 다음 사용자에게 앞 사용자가
// 머문 작업 공간 · 저장 시각을 보이지 않는다
TEST_F(AppTest, LogoutResetsWorkspaceAndLiveSaveTime) {
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.screensInstalled(); }, kWaitMs));
  auto* status = app.window()->findChild<QLabel*>(QStringLiteral("S1-09-status"));
  ASSERT_NE(status, nullptr);
  ASSERT_TRUE(waitFor([&] { return status->text().startsWith(QStringLiteral("자동 저장됨")); }, kWaitMs)) << status->text().toStdString();
  app.window()->setWorkspace(Workspace::Settings);
  app.session()->logout();
  EXPECT_EQ(app.window()->workspace(), Workspace::Live);
  EXPECT_TRUE(status->text().isEmpty()) << status->text().toStdString();
}

// U-046 시연 결함 2: 2×2(cam1 · cam2) → 1분할 → 2×2 로 돌아오면 cam2 칸이 비던 것 — 넘친 카메라는 숨김으로 남기고 알린 뒤
// 분할을 늘리면 되돌린다(디자인 S1-03)
TEST_F(AppTest, GridShrinkThenGrowRestoresHiddenCameras) {
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.model()->tab(QStringLiteral("t1")) != nullptr && app.screensInstalled(); }, kWaitMs));
  app.actions()->action(QStringLiteral("grid.layout.1x1"))->trigger();
  EXPECT_EQ(app.model()->tab(QStringLiteral("t1"))->grid.cells.size(), 1u);
  const QString notice = app.window()->statusBar()->currentMessage();
  EXPECT_TRUE(notice.contains(QStringLiteral("1대")) && notice.contains(QStringLiteral("숨김"))) << notice.toStdString();
  app.actions()->action(QStringLiteral("grid.layout.2x2"))->trigger();
  QStringList shown;
  for (const auto& c : app.model()->tab(QStringLiteral("t1"))->grid.cells)
    if (c.camera) shown << QString::fromStdString(*c.camera);
  EXPECT_EQ(shown, (QStringList{QStringLiteral("cam1"), QStringLiteral("cam2")}));
}

// spare 19: 같은 창에서 A 로그아웃 → B 로그인 — A 의 탭 · 카메라가 남지 않고, A 가 아직 올리지 못한 변경(디바운스 전)이
// 로그아웃 뒤에도 · B 계정으로도 PUT 되지 않는다(B 의 서버 레이아웃을 덮어쓰지 않음). B 의 서버 판을 받아 보인다.
TEST_F(AppTest, LogoutThenOtherUserLoginLoadsOwnLayoutWithoutUploadingPrevious) {
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.model()->tab(QStringLiteral("t1")) != nullptr && !app.layoutSync()->dirty(); }, kWaitMs));
  app.actions()->action(QStringLiteral("grid.layout.3x3"))->trigger();  // 0.5초 디바운스 전에 로그아웃
  ASSERT_TRUE(app.layoutSync()->dirty());
  app.session()->logout();
  EXPECT_EQ(app.model()->tab(QStringLiteral("t1")), nullptr);  // 로그아웃하면 A 의 탭이 사라진다

  // B 계정 — 다른 사용자 id 와 B 의 서버 레이아웃
  store = json::parse(R"({"version": 7, "live": {"active_tab": "tb",
      "tabs": [{"id": "tb", "name": "B 탭", "grid": {"rows": 1, "cols": 1, "cells": []}}]}})");
  const json b_store = store;
  http_a.route("POST", "/api/v1/auth/login", [this](const FakeHttpServer::Request&) {
    return Response::json(200, {{"token", "tok-bob"},
                                {"user", {{"id", "u2"}, {"username", "bob"}}},
                                {"permissions", json::array()},
                                {"cluster", {{"nodes", nodes(QStringLiteral("A"))}}}});
  });
  const auto before = puts(http_a).size();
  QTest::qWait(800);  // A 의 디바운스가 지나도 올리지 않는다
  EXPECT_EQ(puts(http_a).size(), before);

  app.session()->login({http_a.url().toString()}, QStringLiteral("bob"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.model()->tab(QStringLiteral("tb")) != nullptr; }, kWaitMs));
  EXPECT_EQ(app.model()->tab(QStringLiteral("t1")), nullptr);
  QTest::qWait(800);
  EXPECT_EQ(puts(http_a).size(), before);  // A 판을 B 계정으로 올리지 않는다
  EXPECT_EQ(store, b_store);
  EXPECT_FALSE(app.layoutSync()->dirty());
}

// 리뷰 MINOR ②: 캐시 파일 이름은 사용자 id 를 그대로 쓰지 않고 SHA-256 앞 16자(kcrypto). 빈 id 면 캐시를 쓰지 않는다.
TEST_F(AppTest, LayoutCacheNameIsHashedAndEmptyIdHasNoCache) {
  ASSERT_EQ(kc_init(), KC_OK);
  const QString p = AppController::layoutCachePath("u1/../x");
  ASSERT_FALSE(p.isEmpty());
  const QString name = QFileInfo(p).fileName();
  EXPECT_TRUE(QRegularExpression(QStringLiteral("^layout-cache-[0-9a-f]{16}\\.json$")).match(name).hasMatch()) << name.toStdString();
  EXPECT_FALSE(name.contains(QStringLiteral("u1")));
  EXPECT_EQ(QFileInfo(p).absolutePath(), QFileInfo(appDataDir() + QStringLiteral("/x")).absolutePath());  // 폴더를 벗어나지 않음
  EXPECT_NE(AppController::layoutCachePath("u2"), p);
  EXPECT_TRUE(AppController::layoutCachePath("").isEmpty());
}

// spare 19: 옛 판의 PC 공용 캐시(layout-cache.json — 앞 사용자 배치)는 앱이 시작할 때 지운다. 사용자별 캐시는 둔다.
TEST_F(AppTest, StartupRemovesLegacySharedLayoutCache) {
  const QString legacy = appDataDir() + QStringLiteral("/layout-cache.json");
  const QString mine = appDataDir() + QStringLiteral("/layout-cache-u1.json");
  for (const QString& p : {legacy, mine}) {
    QFile f(p);
    ASSERT_TRUE(f.open(QIODevice::WriteOnly));
    f.write("{}");
  }
  AppController app(AppController::Options{});
  EXPECT_FALSE(QFile::exists(legacy));
  EXPECT_TRUE(QFile::exists(mine));
}

// 펼친 메뉴의 단축키 칸 = 레지스트리의 지금 키(사용자 키 · S15 에서 바꾼 키 포함), 범위 밖 동작은 흐리게 · 키는 그대로,
// 같은 키를 두 범위가 써서 단축키가 떼어져도 키 글자는 남는다. 아이콘을 정한 항목은 아이콘이 있다.
TEST_F(AppTest, MenuBarShowsRegistryKeysAndIcons) {
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.screensInstalled(); }, kWaitMs));
  actions::ActionRegistry* reg = app.actions();
  ui::AppBar* bar = app.window()->appBar();
  const auto native = [](const QKeySequence& k) { return k.toString(QKeySequence::NativeText); };

  int checked = 0, with_icon = 0;
  for (const QString& name : screens::ScreenHost::menuNames())
    for (QAction* a : shownItems(bar, name)) {
      const QString id = a->objectName();
      if (reg->action(id)) {
        EXPECT_EQ(keyText(a), native(reg->key(id))) << id.toStdString();
        EXPECT_EQ(a->isEnabled(), reg->action(id)->isEnabled()) << id.toStdString();
        ++checked;
      }
      if (!app::menuIcon(id).isEmpty()) {
        EXPECT_FALSE(a->icon().isNull()) << id.toStdString();
        ++with_icon;
      }
    }
  EXPECT_GT(checked, 100);
  EXPECT_GT(with_icon, 50);
  EXPECT_EQ(keyText(shownItem(bar, QStringLiteral("파일"), QStringLiteral("download.open"))),
            native(QKeySequence(QStringLiteral("Ctrl+Shift+X"))));
  EXPECT_EQ(keyText(shownItem(bar, QStringLiteral("이벤트"), QStringLiteral("alarm.done"))), QStringLiteral("F9"));

  // 서버 레이아웃의 사용자 키(tab.new = Ctrl+Alt+T)
  ASSERT_TRUE(waitFor([&] { return reg->key(QStringLiteral("tab.new")) == QKeySequence(QStringLiteral("Ctrl+Alt+T")); }, kWaitMs));
  EXPECT_EQ(keyText(shownItem(bar, QStringLiteral("보기"), QStringLiteral("tab.new"))),
            native(QKeySequence(QStringLiteral("Ctrl+Alt+T"))));
  // S15 에서 키를 바꾸면(setUserKey → keysChanged) 다음에 펼칠 때 바로 그 키
  const QKeySequence theme_key(QStringLiteral("Ctrl+Alt+Y"));
  ASSERT_TRUE(reg->setUserKey(QStringLiteral("theme.toggle"), theme_key));
  EXPECT_EQ(keyText(shownItem(bar, QStringLiteral("보기"), QStringLiteral("theme.toggle"))), native(theme_key));
  reg->resetUserKey(QStringLiteral("theme.toggle"));
  EXPECT_EQ(keyText(shownItem(bar, QStringLiteral("보기"), QStringLiteral("theme.toggle"))), QString());

  // 라이브 작업 공간: 재생 동작은 범위 밖 — 흐리게, 키 글자는 남는다
  QAction* play = shownItem(bar, QStringLiteral("재생"), QStringLiteral("playback.toggle"));
  ASSERT_NE(play, nullptr);
  EXPECT_FALSE(play->isEnabled());
  EXPECT_EQ(keyText(play), native(QKeySequence(Qt::Key_Space)));
  // PTZ 프리셋 기본 키 = P 다음 숫자
  EXPECT_EQ(keyText(shownItem(bar, QStringLiteral("카메라"), QStringLiteral("ptz.preset.1"))), native(QKeySequence(Qt::Key_P, Qt::Key_1)));
  // 사용자가 프리셋을 Ctrl+1 로 바꾸고 PTZ 범위를 함께 켜면 Ctrl+1 은 PTZ 프리셋이 갖고 그리드 1×1 의 단축키는 떼어진다 — 메뉴에는 둘 다 Ctrl+1
  ASSERT_TRUE(reg->setUserKey(QStringLiteral("ptz.preset.1"), QKeySequence(Qt::CTRL | Qt::Key_1)));
  reg->setActiveScopes({actions::Scope::Grid, actions::Scope::Live, actions::Scope::Ptz});
  ASSERT_TRUE(reg->action(QStringLiteral("grid.layout.1x1"))->shortcut().isEmpty());
  const QString ctrl1 = native(QKeySequence(Qt::CTRL | Qt::Key_1));
  EXPECT_EQ(keyText(shownItem(bar, QStringLiteral("보기"), QStringLiteral("grid.layout.1x1"))), ctrl1);
  EXPECT_EQ(keyText(shownItem(bar, QStringLiteral("카메라"), QStringLiteral("ptz.preset.1"))), ctrl1);
}

// 저장된 키맵(서버 레이아웃 JSON)이 기본 키가 바뀐 판으로 올라와도 사용자 키가 남는다 — 받기 → 적용 → 다른 키 저장(PUT) → 다시 로그인.
// 물러난 옛 기본 키는 저장하지 않는 파생 상태다(결정 K) — 겹친 사용자 키를 서버에서 지운 판으로 다시 로그인하면 새 기본 키로 돌아온다.
TEST_F(AppTest, SavedShortcutsSurviveChangedDefaultsThroughServerLayout) {
  store["shortcuts"] = {{"tree.search", "Ctrl+Shift+I"}, {"app.palette", "P, 3"}};
  const auto key = [](AppController& app, const char* id) { return app.actions()->key(QLatin1StringView(id)).toString(QKeySequence::PortableText); };
  {
    AppController app(AppController::Options{});
    app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
    ASSERT_TRUE(waitFor([&] { return key(app, "tree.search") == "Ctrl+Shift+I"; }, kWaitMs));
    EXPECT_EQ(key(app, "app.palette"), "P, 3");
    EXPECT_EQ(key(app, "live.latency_overlay"), "Ctrl+Shift+O");
    EXPECT_EQ(key(app, "ptz.preset.3"), "");
    EXPECT_EQ(store["shortcuts"].size(), 2u);  // 읽기만으로는 서버 판을 바꾸지 않는다
    ASSERT_TRUE(app.actions()->setUserKey(QStringLiteral("theme.toggle"), QKeySequence(QStringLiteral("Ctrl+Alt+Y"))));
    ASSERT_TRUE(waitFor([&] { return store["shortcuts"].value("theme.toggle", "") == "Ctrl+Alt+Y" && !app.layoutSync()->dirty(); }, kWaitMs));
    EXPECT_EQ(store["shortcuts"].value("tree.search", ""), "Ctrl+Shift+I");
    EXPECT_EQ(store["shortcuts"].value("app.palette", ""), "P, 3");
    EXPECT_FALSE(store["shortcuts"].contains("live.latency_overlay"));  // 물러난 키는 사용자 키가 아니다
    EXPECT_FALSE(store["shortcuts"].contains("ptz.preset.3"));
    EXPECT_EQ(store["shortcuts"].size(), 3u);
  }
  // 다른 PC 에서 tree.search 만 되돌린 판
  store["shortcuts"].erase("tree.search");
  store["version"] = store.value("version", 0) + 1;
  test::tempDataDir();
  AppController again(AppController::Options{});
  again.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return key(again, "theme.toggle") == "Ctrl+Alt+Y"; }, kWaitMs));
  EXPECT_EQ(key(again, "tree.search"), "Ctrl+Shift+F");
  EXPECT_EQ(key(again, "app.palette"), "P, 3");
  EXPECT_EQ(key(again, "live.latency_overlay"), "Ctrl+Shift+I");  // 새 기본 키로 돌아왔다
}

// E2E-KEY-07 · SB7 「포커스 창에만」(U-046 C4 · t17v 헤디드 c4-main-key07): 분리 창이 활성이면 그리드 키(Return = tile.maximize)가 그 창
// 격자에만, 주 창이 활성이면 주 창 격자에만 든다 — 예전엔 그리드 동작(WindowShortcut)이 주 창에만 붙고 처리기가 주 창 격자를 써서
// 분리 창의 Return 이 아무 데도 안 갔다.
TEST_F(AppTest, GridKeysActOnFocusedDetachedWindow) {
  store["live"]["tabs"] = json::parse(R"([
    {"id": "t1", "name": "A", "dwell_s": 15, "in_rotation": false, "grid": {"rows": 1, "cols": 2, "cells": [{"r":0,"c":0,"camera":"cam1"},{"r":0,"c":1,"camera":"cam2"}]}},
    {"id": "t2", "name": "B", "dwell_s": 15, "in_rotation": false, "grid": {"rows": 1, "cols": 2, "cells": [{"r":0,"c":0,"camera":"cam1"},{"r":0,"c":1,"camera":"cam2"}]}}])");
  store["live"]["active_tab"] = "t1";
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.activeGrid() && app.activeGrid()->tabId() == QLatin1String("t1"); }, kWaitMs));
  gridview::GridView* main_grid = app.activeGrid();
  app.windows()->detachTab(QStringLiteral("t2"));
  QWidget* detached = nullptr;
  ASSERT_TRUE(waitFor([&] { return (detached = app.windows()->windowForTab(QStringLiteral("t2"))) && detached->isVisible(); }, kWaitMs));
  auto* other = detached->findChild<gridview::GridView*>();
  ASSERT_NE(other, nullptr);
  ASSERT_NE(other, main_grid);

  // 분리 창 포커스 — 타일을 고르고 Return
  detached->activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(detached));
  other->selectCell(0, 1, false);
  QTest::keyClick(detached, Qt::Key_Return);
  EXPECT_TRUE(other->maximizedCell().has_value()) << "분리 창의 Return 이 그 창 격자를 최대화해야 한다";
  EXPECT_FALSE(main_grid->maximizedCell().has_value()) << "주 창 격자는 그대로";
  EXPECT_EQ(app.activeGrid(), other);  // 활성 창의 격자

  // 주 창 포커스 — 같은 키는 주 창 격자에만
  app.window()->activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(app.window()));
  main_grid->selectCell(0, 0, false);
  QTest::keyClick(app.window(), Qt::Key_Return);
  EXPECT_TRUE(main_grid->maximizedCell().has_value());
  EXPECT_EQ(app.activeGrid(), main_grid);
}

// KEY-07 실제 길(총괄 02:01 · t17v 헤디드 3회 같은 실패): 헤디드 도구처럼 분리 창 타일을 마우스로 클릭(→ 격자 선택 · 포커스) →
// 타일 위젯에 포커스(UIA SetFocus 흉내) → Return. 위 시험은 selectCell 을 직접 불러 클릭으로 칸이 골라지는지를 거치지 않았다.
TEST_F(AppTest, DetachedTileClickThenReturnMaximizesThatWindow) {
  store["live"]["tabs"] = json::parse(R"([
    {"id": "t1", "name": "A", "dwell_s": 15, "in_rotation": false, "grid": {"rows": 2, "cols": 2, "cells": [{"r":0,"c":0,"camera":"cam1"},{"r":0,"c":1,"camera":"cam2"}]}},
    {"id": "t2", "name": "B", "dwell_s": 15, "in_rotation": false, "grid": {"rows": 2, "cols": 2, "cells": [{"r":0,"c":0,"camera":"cam1"},{"r":0,"c":1,"camera":"cam2"}]}}])");
  store["live"]["active_tab"] = "t1";
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.activeGrid() && app.activeGrid()->tabId() == QLatin1String("t1"); }, kWaitMs));
  gridview::GridView* main_grid = app.activeGrid();
  app.windows()->detachTab(QStringLiteral("t2"));
  QWidget* detached = nullptr;
  ASSERT_TRUE(waitFor([&] { return (detached = app.windows()->windowForTab(QStringLiteral("t2"))) && detached->isVisible(); }, kWaitMs));
  auto* other = detached->findChild<gridview::GridView*>();
  ASSERT_NE(other, nullptr);
  QWidget* tile = nullptr;
  ASSERT_TRUE(waitFor([&] { return (tile = other->findChild<QWidget*>(QStringLiteral("S1-10-0-0"))) && tile->isVisible(); }, kWaitMs));
  const QRect before = tile->geometry();

  detached->activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(detached));
  QTest::mouseClick(tile, Qt::LeftButton, {}, tile->rect().center());  // 실제 마우스 클릭(타일 위)
  EXPECT_TRUE(other->currentCell().has_value()) << "클릭으로 분리 창 격자의 칸이 골라져야 한다";
  tile->setFocus(Qt::OtherFocusReason);  // 도구의 UIA SetFocus
  QTest::keyClick(QApplication::focusWidget() ? QApplication::focusWidget() : detached, Qt::Key_Return);
  ASSERT_TRUE(waitFor([&] { return other->maximizedCell().has_value(); }, 2000)) << "분리 창의 Return 이 그 창 타일을 키워야 한다";
  EXPECT_GT(tile->geometry().width() * tile->geometry().height(), before.width() * before.height());
  EXPECT_FALSE(main_grid->maximizedCell().has_value());
}

// t183 MAJOR(8e16) · 총괄 (나): 분리 창에 붙인 탭 · 분할 동작도 포커스 창의 탭에 — 스토리보드 SB7 5 「Ctrl+4 → 분리 창만」. 분리 창 활성
// 중 Ctrl+4 → 그 탭만 4×4, Ctrl+W → 그 탭만 닫힘, 주 창 탭 · 활성 탭은 그대로(예전엔 activeTab() = 주 창 탭이라 주 창이 바뀌었다).
TEST_F(AppTest, TabAndLayoutKeysActOnFocusedDetachedTab) {
  store["live"]["tabs"] = json::parse(R"([
    {"id": "t1", "name": "A", "dwell_s": 15, "in_rotation": false, "grid": {"rows": 1, "cols": 2, "cells": [{"r":0,"c":0,"camera":"cam1"},{"r":0,"c":1,"camera":"cam2"}]}},
    {"id": "t2", "name": "B", "dwell_s": 15, "in_rotation": false, "grid": {"rows": 1, "cols": 2, "cells": [{"r":0,"c":0,"camera":"cam1"},{"r":0,"c":1,"camera":"cam2"}]}}])");
  store["live"]["active_tab"] = "t1";
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.activeGrid() && app.activeGrid()->tabId() == QLatin1String("t1"); }, kWaitMs));
  app.windows()->detachTab(QStringLiteral("t2"));
  QWidget* detached = nullptr;
  ASSERT_TRUE(waitFor([&] { return (detached = app.windows()->windowForTab(QStringLiteral("t2"))) && detached->isVisible(); }, kWaitMs));
  const auto rows = [&](const char* id) { const layout::Tab* t = app.model()->tab(QString::fromLatin1(id)); return t ? t->grid.rows : -1; };

  detached->activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(detached));
  QTest::keyClick(detached, Qt::Key_4, Qt::ControlModifier);
  EXPECT_EQ(rows("t2"), 4) << "분리 창의 Ctrl+4 는 그 탭을 4×4 로";
  EXPECT_EQ(rows("t1"), 1) << "주 창 탭은 그대로";

  QTest::keyClick(detached, Qt::Key_W, Qt::ControlModifier);
  EXPECT_EQ(app.model()->tab(QStringLiteral("t2")), nullptr) << "분리 창의 Ctrl+W 는 그 탭을 닫는다";
  ASSERT_NE(app.model()->tab(QStringLiteral("t1")), nullptr) << "주 창 탭은 남는다";
  EXPECT_EQ(app.model()->layout().active_tab, "t1");
}

// t183 재확인 MAJOR 둘 · 총괄 22:17 MINOR 판정: 분리 창 포커스에서 ① F2(tab.rename) — 대화 상자가 뜬 뒤에도 처음 잡은 그 창 탭 이름을
// 바꾼다(대화 상자 뒤 activeTab() 을 다시 부르면 활성 창이 대화 상자 · 주 창이라 주 창 탭이 바뀌었다) ② Ctrl+Shift+N(window.detach.new)
// 은 그 창 탭 기준 — 주 창 탭을 빼지 않는다 ③ Alt+N · Ctrl+Tab · Ctrl+T 는 주 창 탭을 바꾸지 않는다(분리 창은 탭 하나만 보인다 — 디자인 SB7).
TEST_F(AppTest, DetachedWindowTabKeysLeaveMainWindowTabs) {
  store["live"]["tabs"] = json::parse(R"([
    {"id": "t1", "name": "A", "dwell_s": 15, "in_rotation": false, "grid": {"rows": 1, "cols": 1, "cells": [{"r":0,"c":0,"camera":"cam1"}]}},
    {"id": "t2", "name": "B", "dwell_s": 15, "in_rotation": false, "grid": {"rows": 1, "cols": 1, "cells": [{"r":0,"c":0,"camera":"cam2"}]}},
    {"id": "t3", "name": "C", "dwell_s": 15, "in_rotation": false, "grid": {"rows": 1, "cols": 1, "cells": []}}])");
  store["live"]["active_tab"] = "t1";
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.activeGrid() && app.activeGrid()->tabId() == QLatin1String("t1"); }, kWaitMs));
  app.windows()->detachTab(QStringLiteral("t2"));
  QWidget* detached = nullptr;
  ASSERT_TRUE(waitFor([&] { return (detached = app.windows()->windowForTab(QStringLiteral("t2"))) && detached->isVisible(); }, kWaitMs));
  const auto focusDetached = [&] {
    detached->activateWindow();
    return QTest::qWaitForWindowActive(detached);
  };
  const auto name = [&](const char* id) { const layout::Tab* t = app.model()->tab(QString::fromLatin1(id)); return t ? QString::fromStdString(t->name) : QString(); };

  // ① F2 — 뜬 대화 상자에 새 이름을 넣고 확인
  ASSERT_TRUE(focusDetached());
  QTimer::singleShot(200, [] {
    if (auto* d = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
      d->setTextValue(QStringLiteral("분리 B"));
      d->accept();
    }
  });
  QTest::keyClick(detached, Qt::Key_F2);
  ASSERT_TRUE(waitFor([&] { return name("t2") == QStringLiteral("분리 B"); }, kWaitMs)) << name("t2").toStdString();
  EXPECT_EQ(name("t1"), QStringLiteral("A")) << "주 창 탭 이름은 그대로";

  // ③ Alt+N · Ctrl+Tab · Ctrl+T — 주 창 활성 탭 · 탭 수 그대로. 키가 동작에 닿았는지도 본다(triggered 수) — 닿지 않으면 시험이 뜻이 없다
  ASSERT_TRUE(focusDetached());
  const size_t tabs = app.model()->layout().tabs.size();
  QSignalSpy go3(app.actions()->action(QStringLiteral("tab.goto.3")), &QAction::triggered);
  QSignalSpy next(app.actions()->action(QStringLiteral("tab.next")), &QAction::triggered);
  QSignalSpy add(app.actions()->action(QStringLiteral("tab.new")), &QAction::triggered);
  // 키는 그 동작의 지금 단축키로 보낸다(이 시험 설정은 tab.new 를 Ctrl+Alt+T 로 바꿔 둔 판 — 하드코딩한 Ctrl+T 는 닿지 않았다)
  QTest::keySequence(detached, app.actions()->action(QStringLiteral("tab.new"))->shortcut());
  ASSERT_TRUE(focusDetached());
  QTest::keySequence(detached, app.actions()->action(QStringLiteral("tab.goto.3"))->shortcut());
  ASSERT_TRUE(focusDetached());
  QTest::keySequence(detached, app.actions()->action(QStringLiteral("tab.next"))->shortcut());
  EXPECT_EQ(go3.size(), 1);
  EXPECT_EQ(next.size(), 1);
  EXPECT_EQ(add.size(), 1);
  EXPECT_EQ(app.model()->layout().active_tab, "t1");
  EXPECT_EQ(app.model()->layout().tabs.size(), tabs);

  // ② Ctrl+Shift+N — 주 창 탭 t1 은 분리되지 않는다
  ASSERT_TRUE(focusDetached());
  QTest::keyClick(detached, Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
  QTest::qWait(300);
  EXPECT_EQ(app.windows()->windowForTab(QStringLiteral("t1")), nullptr) << "주 창 탭을 빼지 않는다";
}

// Esc 는 한 단계씩(S15-03) — 타일 최대화를 먼저 되돌리고, 없으면 전체 화면을 푼다
TEST_F(AppTest, EscRestoresTileThenLeavesFullScreen) {
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.activeGrid() && app.activeGrid()->tabId() == QLatin1String("t1") && tile(app, 0, 1); }, kWaitMs));
  ui::MainWindow* w = app.window();
  app.actions()->action(QStringLiteral("app.fullscreen"))->trigger();
  ASSERT_TRUE(waitFor([&] { return w->isFullScreen(); }, kWaitMs));
  w->activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(w));
  app.activeGrid()->selectCell(0, 0, false);
  app.activeGrid()->maximizeSelected();
  ASSERT_TRUE(app.activeGrid()->maximizedCell().has_value());

  QTest::keyClick(w, Qt::Key_Escape);
  EXPECT_FALSE(app.activeGrid()->maximizedCell().has_value());
  EXPECT_TRUE(w->isFullScreen());
  QTest::keyClick(w, Qt::Key_Escape);
  EXPECT_FALSE(w->isFullScreen());
  EXPECT_TRUE(w->isVisible());
  QTest::keyClick(w, Qt::Key_Escape);  // 더 풀 것이 없으면 아무 일도 없다
  EXPECT_FALSE(w->isFullScreen());
  EXPECT_TRUE(w->isVisible());
}

// S15-03 앱 전체 Esc — 라이브가 아닌 작업 공간(재생 · 설정)에서도 한 단계씩. 보이지 않는 라이브 타일은 건드리지 않고 전체 화면을 푼다.
// 설정에서는 목록(settingsNav)에 포커스가 있어도 받지 않은 Esc 가 주 창까지 올라와 처리된다.
TEST_F(AppTest, EscStepsBackInEveryWorkspace) {
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.activeGrid() && app.activeGrid()->tabId() == QLatin1String("t1") && tile(app, 0, 1); }, kWaitMs));
  ui::MainWindow* w = app.window();
  w->activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(w));
  app.activeGrid()->selectCell(0, 0, false);
  app.activeGrid()->maximizeSelected();
  const auto fullScreen = [&] {
    app.actions()->action(QStringLiteral("app.fullscreen"))->trigger();
    return waitFor([&] { return w->isFullScreen(); }, kWaitMs);
  };
  ASSERT_TRUE(fullScreen());

  w->setWorkspace(Workspace::Playback);
  QTest::keyClick(w, Qt::Key_Escape);
  EXPECT_FALSE(w->isFullScreen());
  EXPECT_TRUE(app.activeGrid()->maximizedCell().has_value());  // 숨은 라이브 타일은 그대로

  w->setWorkspace(Workspace::Live);
  ASSERT_TRUE(fullScreen());
  QTest::keyClick(w, Qt::Key_Escape);
  EXPECT_FALSE(app.activeGrid()->maximizedCell().has_value());
  EXPECT_TRUE(w->isFullScreen());

  w->addSettingsPage(QStringLiteral("fake"), QStringLiteral("가짜"), QStringLiteral("시험"), [] { return new QWidget; });
  ASSERT_TRUE(w->openSettingsPage(QStringLiteral("fake")));
  QWidget* nav = w->findChild<QWidget*>(QStringLiteral("settingsNav"));
  ASSERT_NE(nav, nullptr);
  nav->setFocus();
  QTest::keyClick(nav, Qt::Key_Escape);
  EXPECT_FALSE(w->isFullScreen());
}

// 설정 저장(Ctrl+S, 설정 범위) — 포커스가 페이지 밖(목록)이어도 지금 페이지의 저장 단추(objectName …-save)를 누른다.
// 꺼진 단추는 누르지 않고, 설정 작업 공간이 아니면 아무 일도 없다.
TEST_F(AppTest, CtrlSSavesOpenSettingsPage) {
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.activeGrid() != nullptr; }, kWaitMs));
  ui::MainWindow* w = app.window();
  w->activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(w));
  QPushButton* save = nullptr;
  w->addSettingsPage(QStringLiteral("fake"), QStringLiteral("가짜"), QStringLiteral("시험"), [&save] {
    auto* page = new QWidget;
    save = new QPushButton(QStringLiteral("저장"), page);
    save->setObjectName(QStringLiteral("S99-save"));
    return page;
  });
  ASSERT_TRUE(w->openSettingsPage(QStringLiteral("fake")));
  ASSERT_NE(save, nullptr);
  QSignalSpy clicked(save, &QPushButton::clicked);
  QWidget* nav = w->findChild<QWidget*>(QStringLiteral("settingsNav"));
  ASSERT_NE(nav, nullptr);
  nav->setFocus();
  QTest::keyClick(nav, Qt::Key_S, Qt::ControlModifier);
  EXPECT_EQ(clicked.count(), 1);
  save->setEnabled(false);
  QTest::keyClick(nav, Qt::Key_S, Qt::ControlModifier);
  EXPECT_EQ(clicked.count(), 1);
  save->setEnabled(true);
  w->setWorkspace(Workspace::Live);
  QTest::keyClick(w, Qt::Key_S, Qt::ControlModifier);
  EXPECT_EQ(clicked.count(), 1);
}

// 지키기: 열린 팔레트의 Esc 는 팔레트만 닫는다(전체 화면은 다음 Esc)
TEST_F(AppTest, EscClosesPaletteBeforeFullScreen) {
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.activeGrid() != nullptr; }, kWaitMs));
  ui::MainWindow* w = app.window();
  app.actions()->action(QStringLiteral("app.fullscreen"))->trigger();
  ASSERT_TRUE(waitFor([&] { return w->isFullScreen(); }, kWaitMs));
  w->activateWindow();
  ASSERT_TRUE(QTest::qWaitForWindowActive(w));
  app.actions()->action(QStringLiteral("app.palette"))->trigger();
  auto* palette = w->findChild<actions::CommandPalette*>();
  ASSERT_NE(palette, nullptr);
  ASSERT_TRUE(waitFor([&] { return palette->isVisible(); }, kWaitMs));
  QWidget* target = QApplication::focusWidget() ? QApplication::focusWidget() : palette;
  QTest::keyClick(target, Qt::Key_Escape);
  EXPECT_FALSE(palette->isVisible());
  EXPECT_TRUE(w->isFullScreen());
}

// 세션이 잠겨도(PRD R8.6 · R13.6) 열린 라이브 연결은 그대로다 — 끊고 다시 붙으면 HELLO 가 거절되어 해제 때까지 꺼진다.
// 조작 잠금은 영상이 계속 나오고, 화면 잠금은 FRAME 만 멈췄다가 해제되면 같은 연결에서 바로 이어진다.
TEST_F(AppTest, SessionLockKeepsOpenLive) {
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return displayed(app, 0, 0) > 0 && displayed(app, 0, 1) > 0; }, kWaitMs));
  const auto hellos = [&] { return media_a.receivedOf(MsgType::Hello).size(); };
  const auto opens = [&] { return media_a.receivedOf(MsgType::OpenLive).size(); };
  const auto h = hellos(), o = opens();

  QSignalSpy hint(app.session(), &net::SessionManager::lockHinted);
  media_a.setSessionLock(QStringLiteral("operation"));
  EXPECT_TRUE(waitFor([&] { return hint.count() >= 1; }, kWaitMs));  // 잠금 덮개를 띄울지 확인하게
  QTest::qWait(1500);  // 끊고 다시 붙는다면 첫 백오프(1초)까지
  for (int c : {0, 1}) EXPECT_EQ(conn(app, 0, c), Conn::Live) << c;
  uint64_t shown = displayed(app, 0, 0);
  EXPECT_TRUE(waitFor([&] { return displayed(app, 0, 0) > shown + 5; }, kWaitMs));
  media_a.setSessionLock({});

  media_a.setSessionLock(QStringLiteral("screen"));
  QTest::qWait(1500);
  for (int c : {0, 1}) EXPECT_EQ(conn(app, 0, c), Conn::Live) << c;
  shown = displayed(app, 0, 0);
  QTest::qWait(500);
  EXPECT_LE(displayed(app, 0, 0), shown + 1);  // 서버가 보내지 않는다
  media_a.setSessionLock({});
  EXPECT_TRUE(waitFor([&] { return displayed(app, 0, 0) > shown + 5; }, 3000));

  EXPECT_EQ(hellos(), h);
  EXPECT_EQ(opens(), o);
  EXPECT_EQ(app.session()->state(), State::Online);
  EXPECT_EQ(http_a.requests("POST", QStringLiteral("/api/v1/auth/login")).size(), 1);
}

// 잠긴 동안 새로 열거나(HELLO 거절 · REST 423) 크기가 바뀐(OPEN 거절) 라이브는 '잠김' 으로 기다리다가 해제되면 바로 이어진다 —
// 백오프 차례(5초)를 기다리지 않고, 장애 조치 · 다시 로그인도 하지 않는다.
TEST_F(AppTest, LiveRefusedByLockResumesOnUnlock) {
  net::SessionManager session;
  session.login({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return session.state() == State::Online; }, kWaitMs));
  app::AppLiveSource source(&session);
  QObject owner;
  gridview::LiveHandle* resized = source.open(QStringLiteral("cam2"), QSize(320, 240), &owner);
  ASSERT_TRUE(waitFor([&] { return resized->status().conn == Conn::Live; }, kWaitMs));

  bool rest_locked = false;
  http_a.route("GET", "/api/v1/cameras/cam1/media-endpoint", [&](const auto&) {
    if (rest_locked) return Response::error(423, "session_locked", QStringLiteral("세션이 잠겼다. 잠금을 풀어야 한다"));
    return Response::json(200, {{"endpoints", {{{"url", ss(media_a.url())}, {"node_id", "A"}}}}, {"ticket", "tk-cam1"}});
  });
  for (const char* mode : {"operation", "screen", "rest"}) {
    rest_locked = QLatin1String(mode) == QLatin1String("rest");
    media_a.setSessionLock(rest_locked ? QStringLiteral("screen") : QString::fromLatin1(mode));
    gridview::LiveHandle* h = source.open(QStringLiteral("cam1"), QSize(320, 240), &owner);
    if (!media_a.receivedOf(MsgType::OpenLive).empty() && QLatin1String(mode) == QLatin1String("screen"))
      source.resize(resized, QSize(1280, 720));
    ASSERT_TRUE(waitFor([&] { return h->status().reason.contains(QStringLiteral("잠")); }, kWaitMs)) << mode;
    EXPECT_EQ(h->status().conn, Conn::Reconnecting) << mode;
    QTest::qWait(3600);  // 1 · 2초 다시 시도가 지나 다음은 5초 뒤
    EXPECT_NE(h->status().conn, Conn::Live) << mode;
    if (QLatin1String(mode) == QLatin1String("screen")) EXPECT_NE(resized->status().conn, Conn::Live);
    rest_locked = false;
    media_a.setSessionLock({});
    session.notifyUnlocked();
    EXPECT_TRUE(waitFor([&] { return h->status().conn == Conn::Live && resized->status().conn == Conn::Live; }, 1200)) << mode;
    source.close(h);
    delete h;
  }
  EXPECT_EQ(session.state(), State::Online);
  EXPECT_EQ(http_a.requests("POST", QStringLiteral("/api/v1/auth/login")).size(), 1);
}

// 클라이언트가 해제를 모르는 잠금(서버만 잠갔다 푼 경우)도 다시 시도로 이어진다
TEST_F(AppTest, LiveRefusedByLockRetriesWithoutUnlockSignal) {
  net::SessionManager session;
  session.login({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return session.state() == State::Online; }, kWaitMs));
  app::AppLiveSource source(&session);
  QObject owner;
  media_a.setSessionLock(QStringLiteral("screen"));
  gridview::LiveHandle* h = source.open(QStringLiteral("cam1"), QSize(320, 240), &owner);
  ASSERT_TRUE(waitFor([&] { return h->status().reason.contains(QStringLiteral("잠")); }, kWaitMs));
  media_a.setSessionLock({});
  EXPECT_TRUE(waitFor([&] { return h->status().conn == Conn::Live; }, 8000));
}

// Media 서버의 인증서를 믿지 못하거나 평문 주소를 알리면 타일에 알리고 멈춘다 — 다시 로그인 · 다시 연결하지 않는다(PRD R17.4).
// 재시도로 풀리지 않는데 로그인을 되풀이하면 감사 · 세션 행만 쌓인다.
TEST_F(AppTest, MediaTrustFailureStopsWithoutRelogin) {
  net::TlsTrust::instance().trust(net::TlsTrust::hostPort(QStringLiteral("127.0.0.1"), media_a.port()),
                                  QString(QStringLiteral("00:")).repeated(31) + QStringLiteral("00"));
  AppController app(AppController::Options{});
  QSignalSpy states(app.session(), &net::SessionManager::stateChanged);
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return conn(app, 0, 0) == Conn::Error && conn(app, 0, 1) == Conn::Error; }, kWaitMs));
  EXPECT_TRUE(tile(app, 0, 0)->handle()->status().reason.contains(QStringLiteral("인증서")));
  const auto endpoints = [&] {
    int n = 0;
    for (const auto& r : http_a.requests()) n += r.path.endsWith(QLatin1String("/media-endpoint")) ? 1 : 0;
    return n;
  };
  const int before = endpoints();
  QTest::qWait(3500);  // 재시도 · 장애 조치가 있다면 나타날 시간(백오프 1 · 2초)
  EXPECT_EQ(conn(app, 0, 0), Conn::Error);
  EXPECT_EQ(http_a.requests("POST", QStringLiteral("/api/v1/auth/login")).size(), 1);
  EXPECT_EQ(endpoints(), before);
  EXPECT_EQ(app.session()->state(), State::Online);
  EXPECT_EQ(states.count(), 2);  // LoggingIn → Online
  EXPECT_TRUE(media_a.receivedOf(MsgType::Hello).empty());
}

// Media 가 인증서 전에 끊거나(포트 차단 · 미인증 상한) 거부하면 다시 로그인하지 않고 백오프로만 다시 붙는다 — 이유는 인증서 문제와
// 구별해 적는다.
TEST_F(AppTest, MediaClosedBeforeTlsRetriesWithoutRelogin) {
  QTcpServer closing;
  int connections = 0;
  QObject::connect(&closing, &QTcpServer::newConnection, &closing, [&] {
    while (QTcpSocket* s = closing.nextPendingConnection()) {
      ++connections;
      QObject::connect(s, &QTcpSocket::readyRead, s, [s] { s->abort(); });
      QObject::connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
    }
  });
  ASSERT_TRUE(test::listenLocal(closing));
  http_a.route("GET", "/api/v1/cameras/", [&](const auto&) {
    return Response::json(200, {{"endpoints", {{{"url", "tls://127.0.0.1:" + std::to_string(closing.serverPort())}}}}, {"ticket", "tk-cam1"}});
  }, true);
  AppController app(AppController::Options{});
  QSignalSpy states(app.session(), &net::SessionManager::stateChanged);
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return connections >= 2; }, kWaitMs));
  QTest::qWait(4000);  // 1 · 2초 백오프
  EXPECT_EQ(http_a.requests("POST", QStringLiteral("/api/v1/auth/login")).size(), 1);
  EXPECT_EQ(states.count(), 2);  // LoggingIn → Online
  EXPECT_GE(connections, 4);     // 타일 둘이 다시 붙어 본다
  EXPECT_LE(connections, 8);
  closing.close();
  ASSERT_TRUE(waitFor([&] { return conn(app, 0, 0) == Conn::Reconnecting && !tile(app, 0, 0)->handle()->status().reason.isEmpty(); }, kWaitMs));
  const QString reason = tile(app, 0, 0)->handle()->status().reason;
  EXPECT_FALSE(reason.contains(QStringLiteral("믿을 수 없다"))) << reason.toStdString();
}

// 장애 조치에서 건너뛴 노드의 경고는 상태 줄에 남는다
TEST_F(AppTest, TrustWarningStaysInStatusBar) {
  net::TlsTrust::instance().trust(net::TlsTrust::hostPort(QStringLiteral("127.0.0.1"), http_b.port()),
                                  QString(QStringLiteral("00:")).repeated(31) + QStringLiteral("00"));
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return app.session()->state() == State::Online; }, kWaitMs));
  auto* label = app.window()->findChild<QLabel*>(QStringLiteral("statusTrust"));
  ASSERT_NE(label, nullptr);
  EXPECT_TRUE(label->isHidden());
  http_a.close();
  ASSERT_TRUE(waitFor([&] { return !label->isHidden(); }, kWaitMs));
  ASSERT_TRUE(http_a.restart());
  ASSERT_TRUE(waitFor([&] { return app.session()->state() == State::Online; }, kWaitMs));
  EXPECT_FALSE(label->isHidden());
  EXPECT_TRUE(label->toolTip().contains(QStringLiteral("127.0.0.1:%1").arg(http_b.port()))) << label->toolTip().toStdString();
  EXPECT_EQ(http_b.requests("POST", QStringLiteral("/api/v1/auth/login")).size(), 0);
}

TEST_F(AppTest, PlainMediaAddressStopsWithReason) {
  http_a.route("GET", "/api/v1/cameras/", [this](const auto&) {
    return Response::json(200, {{"endpoints", {{{"url", "tcp://127.0.0.1:" + std::to_string(media_a.port())}}}}, {"ticket", "tk-cam1"}});
  }, true);
  AppController app(AppController::Options{});
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return conn(app, 0, 0) == Conn::Error && conn(app, 0, 1) == Conn::Error; }, kWaitMs));
  EXPECT_TRUE(tile(app, 0, 0)->handle()->status().reason.contains(QStringLiteral("평문")));
  const auto before = http_a.requests().size();
  EXPECT_EQ(tile(app, 0, 0)->handle()->status().next_retry_us, 0);
  QTest::qWait(2500);
  int again = 0;
  for (const auto& r : http_a.requests().mid(before)) again += r.path.endsWith(QLatin1String("/media-endpoint")) ? 1 : 0;
  EXPECT_EQ(again, 0);
  EXPECT_EQ(media_a.connectionCount(), 0);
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

// STREAM_INFO profile 은 사다리가 고른 프로파일 토큰(PRD 1847 — 실 카메라는 Profile_1 같은 이름)이다. 타일 MAIN/SUB 는 "main" 글자가
// 아니라 그 카메라의 record_profile 토큰과 같은지로 — 앱이 이미 받는 GET /cameras 목록(dto record_profile)에서, 카메라마다 따로
// 묻지 않는다(64대면 64번). 모르면 지금처럼 "main" 과 비교(U-054 S6 · 총괄).
TEST_F(AppTest, LiveSourceMainStreamFollowsRecordProfile) {
  http_a.route("GET", "/api/v1/cameras", [](const auto&) {
    return Response::json(200, json::array({{{"id", "cam1"}, {"name", "정문 카메라"}, {"record_profile", "Profile_1"}},
                                            {{"id", "cam2"}, {"name", "후문 카메라"}}}));
  });
  FakeMediaServer::Stream main = sampleStream(nvr::Codec::H264);
  main.profile = QStringLiteral("Profile_1");
  media_a.setStream(main, QStringLiteral("cam1"));
  AppController app{AppController::Options{}};
  app.start({http_a.url().toString()}, QStringLiteral("admin"), kPassword);
  ASSERT_TRUE(waitFor([&] { return !http_a.requests("GET", "/api/v1/cameras").isEmpty(); }, kWaitMs));
  app::AppLiveSource& source = *app.liveSource();
  QObject owner;
  gridview::LiveHandle* rec = source.open(QStringLiteral("cam1"), QSize(320, 240), &owner);
  ASSERT_TRUE(waitFor([&] { return rec->status().conn == Conn::Live && rec->status().main_stream; }, kWaitMs))
      << rec->status().profile.toStdString();
  EXPECT_EQ(rec->status().profile, QStringLiteral("Profile_1"));
  // record_profile 을 모르는 카메라(이 가짜는 cam2 에 record_profile 이 없다) · 다른 토큰은 SUB
  gridview::LiveHandle* other = source.open(QStringLiteral("cam2"), QSize(320, 240), &owner);
  ASSERT_TRUE(waitFor([&] { return other->status().conn == Conn::Live; }, kWaitMs));
  EXPECT_FALSE(other->status().main_stream);
  EXPECT_TRUE(http_a.requests("GET", "/api/v1/cameras/cam1").isEmpty());  // 카메라마다 묻지 않는다
  EXPECT_TRUE(http_a.requests("GET", "/api/v1/cameras/cam2").isEmpty());
}
