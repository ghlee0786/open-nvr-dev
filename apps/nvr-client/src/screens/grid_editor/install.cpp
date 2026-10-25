#include "screens/installers.h"

#include <memory>

#include <QPointer>

#include "common/json_util.h"
#include "layout/layout_model.h"
#include "screens/grid_editor/grid_editor.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

// grid.edit {tab} — 탭이 비었으면 활성 탭. 편집 화면은 하나만 연다: 이미 열려 있으면 바꾼 내용을 잃지 않게 그것을 앞으로 둔다.
void installGridEditor(const ScreenContext& ctx) {
  if (!ctx.host || !ctx.model) return;
  auto current = std::make_shared<QPointer<grid_editor::GridEditor>>();
  ctx.host->registerIntent(QStringLiteral("grid.edit"), [ctx, current](const QVariantMap& args) {
    if (*current) return (*current)->open();
    QString tab = args.value(QStringLiteral("tab")).toString();
    if (tab.isEmpty()) tab = qs(ctx.model->layout().active_tab);
    auto* editor = new grid_editor::GridEditor(ctx, tab, ctx.host->overlayParent());
    if (!editor->valid()) {
      delete editor;
      if (ctx.window) ctx.window->showNotice(QStringLiteral("편집할 탭이 없다"));
      return;
    }
    *current = editor;
    editor->open();
  });
}

}  // namespace nvr::client::screens
