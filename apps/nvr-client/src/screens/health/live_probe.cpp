#include "screens/health/live_probe.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QMenu>
#include <QWidget>

#include "gridview/grid_view.h"
#include "gridview/tile_widget.h"

namespace nvr::client::screens::health {

std::vector<LiveTap> openLives(const QString& camera) {
  std::vector<LiveTap> out;
  for (QWidget* top : QApplication::topLevelWidgets())
    for (auto* tile : top->findChildren<gridview::TileWidget*>()) {
      if (!tile->handle() || tile->camera().isEmpty()) continue;
      if (!camera.isEmpty() && tile->camera() != camera) continue;
      out.push_back({tile->camera(), tile->handle()->pipeline()});
    }
  return out;
}

TileMenuFilter::TileMenuFilter(Diagnose diagnose, QObject* parent) : QObject(parent), diagnose_(std::move(diagnose)) {}

bool TileMenuFilter::eventFilter(QObject* watched, QEvent* event) {
  // 타일 자신이 메뉴를 처리하면 이벤트가 그리드로 올라오지 않는다 — 그때는 그쪽 메뉴가 이긴다
  if (event->type() != QEvent::ContextMenu) return false;
  auto* grid = qobject_cast<gridview::GridView*>(watched);
  if (!grid) return false;
  const QPoint global = static_cast<QContextMenuEvent*>(event)->globalPos();
  for (gridview::TileWidget* tile : grid->tiles()) {
    if (!tile->isVisible() || tile->camera().isEmpty()) continue;
    if (!tile->rect().contains(tile->mapFromGlobal(global))) continue;
    // exec 대신 popup — 이벤트 필터 안에서 중첩 이벤트 루프를 돌리지 않는다
    auto* menu = new QMenu(grid);
    menu->setObjectName(QStringLiteral("S7-tileMenu"));
    menu->setAttribute(Qt::WA_DeleteOnClose);
    QAction* diag = menu->addAction(QStringLiteral("스트림 진단"));
    diag->setObjectName(QStringLiteral("S7-tileMenu-diagnose"));
    connect(diag, &QAction::triggered, this, [this, camera = tile->camera()] { diagnose_(camera); });
    menu->popup(global);
    return true;
  }
  return false;
}

}  // namespace nvr::client::screens::health
