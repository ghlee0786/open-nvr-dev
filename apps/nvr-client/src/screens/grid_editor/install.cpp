#include "screens/installers.h"

#include <memory>

#include <QDateTime>
#include <QPointer>

#include "common/json_util.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "screens/grid_editor/grid_editor.h"
#include "screens/screen_host.h"
#include "ui/kit/format_time.h"
#include "ui/main_window.h"

namespace nvr::client::screens {

namespace {

QString nowHm() { return ui::kit::formatTime(QDateTime::currentMSecsSinceEpoch() * 1000, ui::kit::TimeFormat::Time).left(5); }

}  // namespace

// grid.edit {tab} — 탭이 비었으면 활성 탭. 편집 화면은 하나만 연다: 이미 열려 있으면 바꾼 내용을 잃지 않게 그것을 앞으로 둔다.
// 서버 버전 줄(S2-08 "✓ 서버 버전 n · 시각 저장")의 시각은 편집 화면이 닫혀 있는 동안에도 여기서 기억한다.
void installGridEditor(const ScreenContext& ctx) {
  if (!ctx.host || !ctx.model) return;
  auto stamp = std::make_shared<grid_editor::SyncStamp>();
  if (ctx.sync) {
    QObject::connect(ctx.sync, &layout::LayoutSync::saved, ctx.sync, [stamp](qint64 version) {
      *stamp = {version, nowHm(), true};
    });
    // 서버 판으로 바뀌었는데(받기 · 409 병합) 올린 판이 아니면 받은 시각
    QObject::connect(ctx.model, &layout::LayoutModel::replaced, ctx.sync, [stamp, model = ctx.model, sync = ctx.sync] {
      if (!sync->dirty() && model->layout().version != stamp->version) *stamp = {model->layout().version, nowHm(), false};
    });
  }
  auto current = std::make_shared<QPointer<grid_editor::GridEditor>>();
  ctx.host->registerIntent(QStringLiteral("grid.edit"), [ctx, current, stamp](const QVariantMap& args) {
    if (*current) return (*current)->open();
    QString tab = args.value(QStringLiteral("tab")).toString();
    if (tab.isEmpty()) tab = qs(ctx.model->layout().active_tab);
    auto* editor = new grid_editor::GridEditor(ctx, tab, ctx.host->overlayParent());
    if (!editor->valid()) {
      delete editor;
      if (ctx.window) ctx.window->showNotice(QStringLiteral("편집할 탭이 없다"));
      return;
    }
    editor->setSyncStamp(stamp);
    *current = editor;
    editor->open();
  });
}

}  // namespace nvr::client::screens
