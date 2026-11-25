// 실서버 종단 시험 — 가짜 서버가 아니라 실제 nvr-server 프로세스(서버 통합 시험의 ServerProcess)와 시험 카메라
// (mediamtx + ffmpeg, H.264 · H.265)에 AppController 를 붙인다: 로그인 → 서버에 저장한 레이아웃 → 라이브(티켓 · tile_px
// → 스트림 사다리) → 디코딩 · 표시 · 지연 오버레이. 가짜 서버 시험이 계약을 잘못 흉내 내면 여기서 드러난다.
#include "server_env.h"

#include <QSslCertificate>
#include <QTest>
#include <gtest/gtest.h>

#include "app/app_controller.h"
#include "common/json_util.h"
#include "gridview/grid_view.h"
#include "layout/layout_model.h"
#include "net/session_manager.h"
#include "net/tls_trust.h"
#include "support/qt_test_util.h"
#include "video/latency_stats.h"

using namespace nvr::client;
using nvr::client::app::AppController;
using nvr::client::test::waitFor;
using Conn = gridview::LiveStatus::Conn;

namespace {

// 서버 기동 · 카메라 연결 · 첫 키프레임까지 — 다른 빌드와 겹친 PC 에서도 넉넉히
constexpr int kWaitMs = 90000;

gridview::TileWidget* tile(AppController& app, int r, int c) {
  return app.activeGrid() ? app.activeGrid()->tileAt(r, c) : nullptr;
}

uint64_t displayed(AppController& app, int r, int c) {
  gridview::TileWidget* t = tile(app, r, c);
  return t && t->handle() ? t->handle()->pipeline()->latency().displayed : 0;
}

QString describe(AppController& app, int r, int c) {
  gridview::TileWidget* t = tile(app, r, c);
  if (!t || !t->handle()) return QStringLiteral("타일 없음");
  const auto& s = t->handle()->status();
  return QStringLiteral("conn=%1 reason=%2").arg(static_cast<int>(s.conn)).arg(s.reason);
}

// 서버가 TLS 를 켜는 판(ServerProcess::url() 이 https — 서버 보안 2차)이면 그 서버가 쓰는 인증서(<data>/tls/active.pem 의
// 첫 인증서 — 시험 서버 인증서)의 지문을 고정해 믿는다. 클라이언트가 이 인증서를 모르면 로그인이 TLS 에서 막혀
// LoggedOut 으로 끝난다(탭 t4 대기 시간 초과로 보이던 실패). 평문 판에서는 아무것도 하지 않는다.
// rest_only = 로그인 창에서 지문을 확인한 사용자처럼 REST 주소의 지문만 기억한다(전역 지문 없이 — Media 도 그것으로 믿어야 한다).
void trustServer(const itest::ServerProcess& srv, bool rest_only) {
  if (srv.url().rfind("https://", 0) != 0) return;
  const auto certs = QSslCertificate::fromPath(
      QString::fromUtf8(nvr::test::utf8Path(srv.dataDir() / "tls" / "active.pem")), QSsl::Pem);
  ASSERT_FALSE(certs.isEmpty()) << "서버 인증서(<data>/tls/active.pem)를 읽지 못했다";
  const QString fp = net::TlsTrust::fingerprintOf(certs.first());
  if (rest_only)
    net::TlsTrust::instance().trust(net::TlsTrust::hostPort(QStringLiteral("127.0.0.1"), quint16(srv.apiPort())), fp);
  else
    net::TlsTrust::instance().setPinnedFingerprint(fp);
}

void loginLayoutAndLiveVideo(bool rest_only) {
  test::tempDataDir();  // 새 layout-cache.json · nodes.json — 처음 실행하는 클라이언트
  nvr::test::TestCameraOptions h264, h265;
  h265.codec = nvr::Codec::H265;
  nvr::test::TestCamera cam264(h264), cam265(h265);
  nvr::test::TempDir tmp;
  // REST · Media 는 ServerProcess 가 nvr::test::allocatePort 로 고른다. peer_port 도 판의 고정 기본값 대신 슬롯 블록 포트로
  // 주어 같은 PC 에서 함께 도는 서버(데모 · 다른 시험)와 겹치지 않게 한다. 데이터 · 로그는 tmp 아래(--config 의 data_dir).
  itest::ServerProcess srv(tmp.path() / "srv", {{"peer_port", nvr::test::allocatePort()}});
  ASSERT_NO_THROW(srv.start());
  const std::string token = srv.login(itest::kAdminUser, itest::kAdminPw);
  ASSERT_FALSE(token.empty()) << srv.output();

  // 조사 결과처럼 프로파일 해상도 · 코덱을 싣는다. 라이브 프로파일이 녹화와 같은 카메라(main)라 작은 타일은
  // 사다리의 다른 단계(sub = stream 3)를 받는다.
  auto addCamera = [&](const char* name, const nvr::test::TestCamera& tc, const char* codec) {
    itest::json body = {{"name", name},
                        {"host", "127.0.0.1"},
                        {"media_profiles",
                         {{{"token", "main"}, {"codec", codec}, {"width", 1280}, {"height", 720}, {"rtsp_uri", tc.mainUrl()}},
                          {{"token", "sub"}, {"codec", codec}, {"width", 640}, {"height", 360}, {"rtsp_uri", tc.subUrl()}}}},
                        {"record_profile", "main"},
                        {"live_profile", "main"}};
    auto r = itest::http(srv.apiPort(), "POST", "/api/v1/cameras", token, body);
    EXPECT_EQ(r.status, 201) << r.body.dump();
    return r.body.value("id", std::string());
  };
  const std::string id264 = addCamera("정문 H.264", cam264, "h264");
  const std::string id265 = addCamera("후문 H.265", cam265, "h265");
  ASSERT_FALSE(id264.empty());
  ASSERT_FALSE(id265.empty());

  // 4×4 탭(타일 높이 ≈ 180 px) 왼쪽 위 두 칸
  itest::json cells = itest::json::array();
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c) {
      itest::json camera = r == 0 && c == 0 ? itest::json(id264) : r == 0 && c == 1 ? itest::json(id265) : nullptr;
      cells.push_back({{"r", r}, {"c", c}, {"rs", 1}, {"cs", 1}, {"camera", camera}, {"stream", "auto"}});
    }
  itest::json layout = {{"live",
                         {{"active_tab", "t4"},
                          {"rotation", {{"enabled", false}, {"pause_on_event", true}}},
                          {"tabs", {{{"id", "t4"}, {"name", "4×4"}, {"grid", {{"rows", 4}, {"cols", 4}, {"cells", cells}}}}}}}}};
  auto put = itest::http(srv.apiPort(), "PUT", "/api/v1/me/layout", token, layout, {{"If-Match", "0"}});
  ASSERT_EQ(put.status, 200) << put.body.dump();

  ASSERT_NO_FATAL_FAILURE(trustServer(srv, rest_only));
  AppController::Options opt;
  opt.latency_overlay = true;
  AppController app(opt);
  QString login_error;  // 실패하면 원인(TLS · 자격 증명 · 연결)을 함께 보인다
  QObject::connect(&app, &AppController::loginFailed, &app,
                   [&](const net::ApiError& e) { login_error = e.code + QStringLiteral(": ") + e.message; });
  app.start({QString::fromStdString(srv.url())}, QString::fromUtf8(itest::kAdminUser), QString::fromUtf8(itest::kAdminPw));

  // 1. 로그인 → 서버 레이아웃
  ASSERT_TRUE(waitFor([&] { return app.activeGrid() && app.activeGrid()->tabId() == QLatin1String("t4"); }, kWaitMs))
      << "state=" << static_cast<int>(app.session()->state()) << " tabs=" << app.model()->layout().tabs.size()
      << " login_error=" << login_error.toStdString();
  EXPECT_EQ(app.session()->state(), net::SessionManager::State::Online);

  // 2. 두 타일 모두 실제 서버 Media 에서 받은 영상을 디코딩해 표시한다
  ASSERT_TRUE(waitFor([&] { return displayed(app, 0, 0) > 0 && displayed(app, 0, 1) > 0; }, kWaitMs))
      << describe(app, 0, 0).toStdString() << " / " << describe(app, 0, 1).toStdString() << "\n"
      << srv.output();
  for (int c : {0, 1}) {
    gridview::TileWidget* t = tile(app, 0, c);
    ASSERT_TRUE(t && t->handle());
    const auto& s = t->handle()->status();
    EXPECT_EQ(s.conn, Conn::Live);
    EXPECT_EQ(s.profile, QStringLiteral("sub"));  // 작은 타일 → 사다리의 360p 단계
    EXPECT_EQ(s.video_size, QSize(640, 360));
    const QString overlay = video::formatLatencyOverlay(t->handle()->pipeline()->latency());
    EXPECT_TRUE(overlay.contains(QStringLiteral("서버 내부(tx−rx)  p50"))) << overlay.toStdString();
  }
  // 영상은 TLS 로 받았다(PRD R17.4).
  EXPECT_TRUE(net::TlsTrust::instance().mediaTls(QStringLiteral("127.0.0.1"), srv.mediaPort()));
}

}  // namespace

TEST(RealServer, LoginLayoutAndLiveVideoFromServerProcess) { loginLayoutAndLiveVideo(false); }

// 로그인 창에서 자체 서명 지문을 확인한 사용자 — REST 주소의 지문만 기억했는데 영상도 나온다(PRD 1997행)
TEST(RealServer, LiveVideoAfterConfirmingRestFingerprintOnly) { loginLayoutAndLiveVideo(true); }
