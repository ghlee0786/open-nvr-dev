#include <QStringList>

#include "screens/event_search/events_workspace.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 이벤트 작업 공간 — 이벤트 검색(S6) · 옆 탭 북마크 · 증거 보존(S21).
// 의도 events.search {cameras, from_us, to_us, type?} · bookmark.list {}.
void installEventSearch(const ScreenContext& ctx) {
  using event_search::EventSearchPage;
  using event_search::EventsWorkspace;
  using event_search::EvidencePage;

  EventSearchPage::Deps search;
  search.rest = ctx.rest;
  search.session = ctx.session;
  search.model = ctx.model;  // 저장한 필터 = 공용 계정 레이아웃(S6-06)
  EvidencePage::Deps evidence;
  evidence.rest = ctx.rest;
  evidence.session = ctx.session;
  auto* page = new EventsWorkspace(std::move(search), std::move(evidence));
  ctx.host->setWorkspacePage(Workspace::Events, page);
  page->search()->refreshCameras();

  ui::MainWindow* window = ctx.window;
  ScreenHost* host = ctx.host;
  auto notice = [window](const QString& text) { window->showNotice(text); };
  auto intent = [host](const QString& id, const QVariantMap& args) { host->invoke(id, args); };
  QObject::connect(page->search(), &EventSearchPage::notice, window, notice);
  QObject::connect(page->evidence(), &EvidencePage::notice, window, notice);
  QObject::connect(page->search(), &EventSearchPage::intentRequested, host, intent);
  QObject::connect(page->evidence(), &EvidencePage::intentRequested, host, intent);
  // 다른 화면에서 카메라가 바뀌었을 수 있으므로 이 작업 공간에 올 때 목록을 다시 받는다
  QObject::connect(window, &ui::MainWindow::workspaceChanged, page, [page](Workspace w) {
    if (w == Workspace::Events) page->search()->refreshCameras();
  });

  host->registerIntent(QStringLiteral("events.search"), [page, window](const QVariantMap& args) {
    window->setWorkspace(Workspace::Events);
    page->showTab(EventsWorkspace::Tab::Search);
    page->search()->openSearch(args.value(QStringLiteral("cameras")).toStringList(),
                               args.value(QStringLiteral("from_us")).toLongLong(),
                               args.value(QStringLiteral("to_us")).toLongLong(), args.value(QStringLiteral("type")).toString());
  });
  host->registerIntent(QStringLiteral("bookmark.list"), [page, window](const QVariantMap&) {
    window->setWorkspace(Workspace::Events);
    page->showTab(EventsWorkspace::Tab::Evidence);
  });
  // "이벤트" 메뉴의 진입(workspace.events)은 app/menu_catalog.cpp 의 구성표에 있다 — 여기서는 addMenuAction 을 부르지 않는다.
}

}  // namespace nvr::client::screens
