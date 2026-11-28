#include "screens/live/live_presets.h"

#include <algorithm>

#include "common/json_util.h"
#include "layout/grid_engine.h"
#include "layout/layout_model.h"

namespace nvr::client::screens::live {

using layout::Cell;
using layout::Grid;

const QList<GridPreset>& gridPresets() {
  static const QList<GridPreset> presets = {
      {QStringLiteral("1"), QStringLiteral("1분할"), 1, 1, {}},
      {QStringLiteral("2x2"), QStringLiteral("4분할"), 2, 2, {}},
      {QStringLiteral("3x3"), QStringLiteral("9분할"), 3, 3, {}},
      {QStringLiteral("4x4m"), QStringLiteral("16분할 병합"), 4, 4, QRect(0, 0, 2, 2)},
      {QStringLiteral("1+7"), QStringLiteral("1+7"), 4, 4, QRect(0, 0, 3, 3)},
  };
  return presets;
}

Grid presetGrid(const QString& id) {
  Grid g;
  for (const GridPreset& p : gridPresets()) {
    if (p.id != id) continue;
    g.rows = p.rows;
    g.cols = p.cols;
    if (!p.big.isEmpty()) g.cells.push_back({p.big.y(), p.big.x(), p.big.height(), p.big.width(), {}, "auto"});
  }
  return layout::normalize(std::move(g));
}

QString presetOf(const Grid& grid) {
  const auto shape = [](const Grid& g) {
    std::vector<QRect> out;
    for (const Cell& c : g.cells) out.emplace_back(c.c, c.r, c.cs, c.rs);
    return out;
  };
  const auto have = shape(grid);
  for (const GridPreset& p : gridPresets()) {
    const Grid g = presetGrid(p.id);
    if (g.rows == grid.rows && g.cols == grid.cols && shape(g) == have) return p.id;
  }
  return {};
}

QStringList applyGridPreset(layout::LayoutModel* model, const QString& tab, const QString& id) {
  const layout::Tab* t = model->tab(tab);
  const auto known = std::any_of(gridPresets().begin(), gridPresets().end(), [&](const GridPreset& p) { return p.id == id; });
  if (!t || !known) return {};
  Grid target = presetGrid(id);
  const std::vector<std::string> cut = layout::refill(target, t->grid);
  // 숨겨 둔 카메라를 빈 칸에 차례로 되돌리고, 새로 넘친 카메라는 숨김으로 남긴다(디자인 S1-03) — 아래 단계가 끝난 뒤 정한다
  std::vector<std::string> hidden = t->hidden;
  for (Cell& c : target.cells)
    if (!c.camera && !hidden.empty()) {
      c.camera = hidden.front();
      hidden.erase(hidden.begin());
    }
  hidden.insert(hidden.end(), cut.begin(), cut.end());

  // 모델에는 그리드를 통째로 바꾸는 함수가 없다 — 행열 → 병합 풀기/만들기 → 칸 카메라 순으로 맞춘다.
  // 중간 상태에서 카메라가 잠깐 빠져도 마지막 단계가 target 의 카메라로 다시 채운다.
  model->setGridSize(tab, target.rows, target.cols);
  const auto sameCell = [](const Cell& a, const Cell& b) { return a.r == b.r && a.c == b.c && a.rs == b.rs && a.cs == b.cs; };
  const std::vector<Cell> sized = model->tab(tab)->grid.cells;  // 아래에서 모델이 바뀌므로 복사해 둔다
  for (const Cell& c : sized) {
    if (c.rs == 1 && c.cs == 1) continue;
    if (std::none_of(target.cells.begin(), target.cells.end(), [&](const Cell& x) { return sameCell(x, c); }))
      model->unmergeCell(tab, c.r, c.c);
  }
  for (const Cell& c : target.cells) {
    if (c.rs == 1 && c.cs == 1) continue;
    const auto& now = model->tab(tab)->grid.cells;
    if (std::none_of(now.begin(), now.end(), [&](const Cell& x) { return sameCell(x, c); }))
      model->mergeCells(tab, QRect(c.c, c.r, c.cs, c.rs));
  }
  for (const Cell& c : target.cells)
    model->setCellCamera(tab, c.r, c.c, c.camera ? std::optional<QString>(qs(*c.camera)) : std::nullopt);
  QStringList keep;
  for (const std::string& s : hidden) keep << qs(s);
  model->setHiddenCameras(tab, keep);  // 중간 단계(setGridSize)가 바꾼 숨김을 최종 값으로

  QStringList out;
  for (const std::string& s : cut) out << qs(s);
  return out;
}

}  // namespace nvr::client::screens::live
