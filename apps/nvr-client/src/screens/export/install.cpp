#include <QAction>
#include <QKeySequence>

#include "actions/action_registry.h"
#include "net/session_manager.h"
#include "screens/export/download_page.h"
#include "screens/export/export_page.h"
#include "screens/export/export_queue.h"
#include "screens/installers.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// 내보내기 · 반출 요청(S5) · 녹화 다운로드(S23) — 둘 다 별도 창이고 대기열(ExportQueue)을 함께 쓴다.
// 의도 export.open {cameras, from_us, to_us, reason?} · download.open {cameras?, from_us?, to_us?} · export.requests {}.
// 재생의 X(playback.export)는 재생 화면이 이미 export.open 으로 넘긴다(screens/playback/install.cpp) — 여기서 같은 동작에
// 또 붙이면 창이 두 번 열린다.
void installExport(const ScreenContext& ctx) {
  using exporting::DownloadPage;
  using exporting::ExportPage;
  using exporting::ExportQueue;

  ui::MainWindow* window = ctx.window;
  ScreenHost* host = ctx.host;
  net::SessionManager* session = ctx.session;
  // 서버 작업은 창을 닫아도 계속된다 — 대기열은 주 창이 소유한다
  auto* queue = new ExportQueue(ctx.rest, window);
  if (session)
    QObject::connect(session, &net::SessionManager::failedOver, queue,
                     [queue](const QString& node_id, const QUrl&, const QString&) { queue->nodeSwitched(node_id); });

  auto can = [session](const QString& perm) { return session && session->hasGlobalPermission(perm); };
  auto me = [session]() -> QStringList {
    if (!session) return {};
    const auto& u = session->loginInfo().user;
    return {QString::fromStdString(u.id), QString::fromStdString(u.username)};
  };
  auto notice = [window](const QString& text) { window->showNotice(text); };
  auto intent = [host](const QString& id, const QVariantMap& args) { host->invoke(id, args); };

  const QString export_id = QStringLiteral("export"), download_id = QStringLiteral("download");
  window->addToolWindow(export_id, QStringLiteral("내보내기 · 반출 요청"), [ctx, queue, can, me, notice, intent] {
    ExportPage::Deps d;
    d.rest = ctx.rest;
    d.queue = queue;
    d.can = can;
    d.me = me;
    auto* p = new ExportPage(std::move(d));
    QObject::connect(p, &ExportPage::notice, p, notice);
    // [증거 보존 보기](S5-08) → S21
    QObject::connect(p, &ExportPage::intentRequested, p, intent);
    return p;
  });
  window->addToolWindow(download_id, QStringLiteral("녹화 다운로드"), [ctx, queue, notice, intent] {
    DownloadPage::Deps d;
    d.rest = ctx.rest;
    d.queue = queue;
    auto* p = new DownloadPage(std::move(d));
    QObject::connect(p, &DownloadPage::notice, p, notice);
    QObject::connect(p, &DownloadPage::intentRequested, p, intent);
    return p;
  });
  auto openExport = [window, export_id]() -> ExportPage* {
    QWidget* w = window->openToolWindow(export_id);
    if (w) w->resize(w->size().expandedTo(QSize(1000, 640)));  // 캔버스 대화 상자 너비 1000
    return w ? w->findChild<ExportPage*>() : nullptr;
  };
  auto openDownload = [window, download_id]() -> DownloadPage* {
    QWidget* w = window->openToolWindow(download_id);
    if (w) w->resize(w->size().expandedTo(QSize(1380, 820)));
    return w ? w->findChild<DownloadPage*>() : nullptr;
  };

  host->registerIntent(QStringLiteral("export.open"), [openExport](const QVariantMap& args) {
    if (ExportPage* p = openExport()) p->open(exporting::openArgsFromVariant(args));
  });
  host->registerIntent(QStringLiteral("download.open"), [openDownload](const QVariantMap& args) {
    if (DownloadPage* p = openDownload()) p->open(exporting::openArgsFromVariant(args));
  });
  host->registerIntent(QStringLiteral("export.requests"), [openExport](const QVariantMap&) {
    if (ExportPage* p = openExport()) {
      p->reload();
      p->showTab(ExportPage::Tab::Requests);
    }
  });

  // "파일" 메뉴 — 동작 id 는 의도 이름과 같다. 녹화 다운로드 = Ctrl+Shift+X(설계 S23 진입).
  if (ctx.actions) {
    const struct {
      const char* id;
      const char* name;
      QKeySequence key;
    } defs[] = {{"export.open", "내보내기…", {}},
                {"download.open", "녹화 다운로드…", QKeySequence(QStringLiteral("Ctrl+Shift+X"))},
                {"export.requests", "반출 요청…", {}}};
    for (const auto& d : defs) {
      const QString id = QString::fromLatin1(d.id);
      QAction* a = ctx.actions->add({id, QString::fromUtf8(d.name), d.key, actions::Scope::Global});
      QObject::connect(a, &QAction::triggered, host, [host, id] { host->invoke(id); });
      host->addMenuAction(QStringLiteral("파일"), id);
    }
  }
}

}  // namespace nvr::client::screens
