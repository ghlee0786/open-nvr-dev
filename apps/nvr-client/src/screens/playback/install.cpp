#include <limits>
#include <utility>

#include <QAction>
#include <QShortcut>

#include "actions/action_registry.h"
#include "net/session_manager.h"
#include "screens/installers.h"
#include "screens/playback/playback_page.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

void installPlayback(const ScreenContext& ctx) {
  using playback::PlaybackEngine;
  using playback::PlaybackPage;

  PlaybackPage::Deps deps;
  deps.rest = ctx.rest;
  net::SessionManager* session = ctx.session;
  deps.endpoint = [session](const QString& camera, PlaybackEngine::EndpointDone done) {
    session->fetchMediaEndpoint(camera, QStringLiteral("playback"), 0, std::numeric_limits<int64_t>::max(),
                                std::move(done));
  };
  // 노드를 넘는 재생(PRD R7.5 · R19.7) — 카메라마다 그 시각부터의 구간 목록
  deps.plan = [session](const QString& camera, qint64 from_us, PlaybackEngine::PlanDone done) {
    session->fetchPlaybackPlan(camera, from_us, std::numeric_limits<int64_t>::max(), std::move(done));
  };
  deps.overlay = ctx.host->overlayParent();  // 되돌리기 토스트는 주 창 오른쪽 아래
  auto* page = new PlaybackPage(std::move(deps));
  ctx.host->setWorkspacePage(Workspace::Playback, page);
  page->refreshCameras();

  ui::MainWindow* window = ctx.window;
  ScreenHost* host = ctx.host;
  QObject::connect(page, &PlaybackPage::notice, window, [window](const QString& text) { window->showNotice(text); });
  QObject::connect(page, &PlaybackPage::intentRequested, host,
                   [host](const QString& id, const QVariantMap& args) { host->invoke(id, args); });
  // 다른 화면에서 카메라가 바뀌었을 수 있으므로 재생 작업 공간에 올 때 목록을 다시 받는다
  QObject::connect(window, &ui::MainWindow::workspaceChanged, page, [page](Workspace w) {
    if (w == Workspace::Playback) page->refreshCameras();
  });

  host->registerIntent(QStringLiteral("playback.open"), [page, window](const QVariantMap& args) {
    window->setWorkspace(Workspace::Playback);
    page->openAt(args.value(QStringLiteral("cameras")).toStringList(), args.value(QStringLiteral("at_us")).toLongLong());
  });
  host->registerIntent(QStringLiteral("bookmark.add"), [page](const QVariantMap& args) {
    page->addBookmark(args.value(QStringLiteral("camera")).toString(), args.value(QStringLiteral("at_us")).toLongLong(),
                      args.value(QStringLiteral("end_us")).toLongLong());
  });

  auto on = [&](const char* id, auto fn) {
    if (QAction* a = ctx.actions->action(QString::fromLatin1(id))) QObject::connect(a, &QAction::triggered, page, fn);
  };
  on("playback.toggle", [page] { page->togglePlay(); });
  on("playback.forward", [page] { page->playForward(); });
  on("playback.reverse", [page] { page->playReverse(); });
  on("playback.stop", [page] { page->stop(); });
  on("playback.frame.prev", [page] { page->stepFrame(-1); });
  on("playback.frame.next", [page] { page->stepFrame(1); });
  on("playback.speed.down", [page] { page->speedDown(); });
  on("playback.speed.up", [page] { page->speedUp(); });
  on("playback.event.prev", [page] { page->gotoEvent(false); });
  on("playback.event.next", [page] { page->gotoEvent(true); });
  on("playback.day.start", [page] { page->gotoDayEdge(false); });
  on("playback.day.end", [page] { page->gotoDayEdge(true); });
  on("playback.goto_time", [page] { page->showGoto(); });
  on("timeline.zoom_in", [page] { page->zoomTimeline(true); });
  on("timeline.zoom_out", [page] { page->zoomTimeline(false); });
  on("playback.date", [page] { page->showCalendar(); });
  on("playback.snapshot_panel", [page] { page->toggleEventPanel(); });
  on("playback.bookmark", [page] { page->bookmarkHere(); });
  on("playback.export", [page] { page->exportSelection(); });
  // S · Z · Ctrl+Z — 키맵(S4: playback.snapshot · playback.zoom · playback.undo)이 맡는다. 화면 안 단축키(키맵 없이 쓰는 화면용)는
  // 끈다(같은 키가 두 번 걸려 모호해지지 않게).
  for (const auto& [action, local] : {std::pair{"playback.snapshot", "S4-key-snapshot"}, std::pair{"playback.zoom", "S4-key-zoom"},
                                      std::pair{"playback.undo", "S4-key-undo"}})
    if (ctx.actions->action(QString::fromLatin1(action)))
      if (auto* sc = page->findChild<QShortcut*>(QString::fromLatin1(local))) sc->setEnabled(false);
  on("playback.snapshot", [page] { page->takeSnapshot(); });
  on("playback.zoom", [page] { page->cycleZoom(); });
  on("playback.undo", [page] {
    if (!page->undoLayout()) emit page->notice(QStringLiteral("되돌릴 레이아웃 변경이 없습니다"));
  });
  // 서버 전환 중(장애 조치 재로그인) — 화면이 타일 · 저장 동작 · 타임라인에 표시하고, 끝나면 다시 부른다
  // 페이지는 앱 동안 하나 — 로그아웃하면 앞 사용자의 재생 상태를 비우고, 다음 로그인 때 카메라 목록을 다시 받는다
  // (같은 작업 공간으로 돌아오면 workspaceChanged 가 오지 않는다)
  if (session) {
    QObject::connect(session, &net::SessionManager::stateChanged, page, [page](net::SessionManager::State s) {
      if (s == net::SessionManager::State::Reconnecting) page->setServerSwitching(true);
      else if (s == net::SessionManager::State::Online) page->setServerSwitching(false);
      else if (s == net::SessionManager::State::LoggedOut) page->signedOut();
    });
    QObject::connect(session, &net::SessionManager::loggedIn, page, [page] { page->refreshCameras(); });
  }
  // "재생" 메뉴의 항목 · 차례는 app/menu_catalog.cpp 의 구성표가 정한다(위 playback.* 동작) — 여기서는 addMenuAction 을 부르지 않는다.
}

}  // namespace nvr::client::screens
