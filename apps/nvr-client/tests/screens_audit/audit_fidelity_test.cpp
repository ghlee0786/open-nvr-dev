// 감사(S20) 와이어프레임 대조 그림 — Audit.dc.html 처음 상태(감사 로그 11행 · 첫 행 고름 · ✓ 체인 검증 통과 · 48,213행 · 14:30 검증)를
// 가짜 감사 서버로 1440×900 에 띄워 grab 한 PNG 를 남긴다(data/e2e/fidelity/s20-audit*.png).
// 위 72px 는 공용 AppBar 자리(캔버스의 AppBar 두 줄) — 이 화면 폴더 밖이라 ch 색 띠로 비워 둔다.
#include <QCoreApplication>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFontDatabase>
#include <QImage>
#include <QPainter>
#include <gtest/gtest.h>

#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/audit/audit_page.h"
#include "screens_audit/audit_fixture.h"
#include "support/qt_test_util.h"
#include "ui/kit/screen_state.h"
#include "ui/theme.h"

using namespace nvr::client;
using namespace nvr::client::screens::audit;
namespace fx = nvr::client::test::audit;
using nvr::client::test::waitUntil;

namespace {

constexpr int kW = 1440, kH = 900, kAppBar = 72;

// offscreen 플랫폼은 시스템 글꼴을 모른다 — 본문(Pretendard → 맑은 고딕) · 고정폭(Consolas) · 기호(Segoe UI Symbol)를 올린다.
void loadFonts() {
  const QString win = qEnvironmentVariable("WINDIR", QStringLiteral("C:/Windows")) + QStringLiteral("/Fonts/");
  const QString user = qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Microsoft/Windows/Fonts/");
  for (const QString& f : {user + QStringLiteral("Pretendard-Regular.ttf"), user + QStringLiteral("Pretendard-Medium.ttf"),
                           user + QStringLiteral("Pretendard-SemiBold.ttf"), win + QStringLiteral("malgun.ttf"),
                           win + QStringLiteral("malgunbd.ttf"), win + QStringLiteral("consola.ttf"),
                           win + QStringLiteral("consolab.ttf"), win + QStringLiteral("segoeui.ttf"),
                           win + QStringLiteral("seguisb.ttf"), win + QStringLiteral("seguisym.ttf")})
    if (QFile::exists(f)) QFontDatabase::addApplicationFont(f);
}

void shoot(ui::Theme theme, const QString& name) {
  ui::ThemeManager::instance().setTheme(theme);
  // 감사자 jung.audit(audit.view) 로그인 — 머리 "jung.audit · 감사자"(캔버스)
  fx::AuditServer srv;
  net::SessionManager session;
  ASSERT_TRUE(srv.startSession(&session));
  ASSERT_TRUE(waitUntil([&] { return session.state() == net::SessionManager::State::Online; }, 10000));
  AuditPage::Deps d;
  d.rest = session.rest();
  d.session = &session;
  d.zone = fx::seoul();
  d.now_us = fx::nowUs();
  AuditPage page(std::move(d));
  page.resize(kW, kH - kAppBar);
  page.show();
  auto* state = page.findChild<ui::kit::ScreenState*>(QStringLiteral("S20-state"));
  ASSERT_TRUE(waitUntil([&] { return state->state() == ui::kit::ScreenState::State::Ready && page.rows().size() == 11; }, 10000));
  ASSERT_TRUE(waitUntil([&] { return page.verifyState().kind == Verify::Kind::Ok; }, 10000));
  // 쌓인 배치 요청(판 최대 높이 등)을 처리한 뒤 그린다 — 시간을 기다리지 않는다
  QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
  QCoreApplication::processEvents();
  QImage shot(kW, kH, QImage::Format_ARGB32);
  shot.fill(ui::ThemeManager::instance().color(u"ch"));
  QPainter painter(&shot);
  painter.setPen(ui::ThemeManager::instance().color(u"ln"));
  painter.drawLine(0, kAppBar - 1, kW, kAppBar - 1);
  painter.drawImage(0, kAppBar, page.grab().toImage());
  painter.end();
  const QString dir = QStringLiteral(NVR_SOURCE_DIR) + QStringLiteral("/data/e2e/fidelity");
  QDir().mkpath(dir);
  ASSERT_TRUE(shot.save(dir + QLatin1Char('/') + name));
}

}  // namespace

TEST(AuditFidelity, GrabsCanvasInitialState) {
  test::tempDataDir();
  loadFonts();
  shoot(ui::Theme::Dark, QStringLiteral("s20-audit.png"));
  shoot(ui::Theme::Light, QStringLiteral("s20-audit-light.png"));
  ui::ThemeManager::instance().setTheme(ui::Theme::Dark);
}
