#include "layout/layout_model.h"

#include <algorithm>
#include <utility>

#include "common/json_util.h"
#include "layout/grid_engine.h"

namespace nvr::client::layout {
namespace {

QStringList toQStringList(const std::vector<std::string>& v) {
  QStringList out;
  for (const auto& s : v) out << qs(s);
  return out;
}

}  // namespace

LayoutModel::LayoutModel(QObject* parent) : QObject(parent) {}

void LayoutModel::replace(Layout l) {
  // JSON 을 한 번 거쳐 fromJson 과 똑같은 정규화를 받는다
  layout_ = fromJson(toJson(l));
  emit replaced();
  emit changed();
}

const Tab* LayoutModel::tab(const QString& id) const {
  const std::string key = ss(id);
  for (const Tab& t : layout_.tabs)
    if (t.id == key) return &t;
  return nullptr;
}

Tab* LayoutModel::findTab(const QString& id) { return const_cast<Tab*>(std::as_const(*this).tab(id)); }

void LayoutModel::emitTabs() {
  emit tabsChanged();
  emit changed();
}

template <class Fn>
bool LayoutModel::editGrid(const QString& tab, Fn&& fn) {
  Tab* t = findTab(tab);
  if (!t) return false;
  const Grid before = t->grid;
  fn(t->grid);
  if (t->grid == before) return false;
  emit gridChanged(tab);
  emit changed();
  return true;
}

QString LayoutModel::addTab(const QString& name) {
  Tab t;
  t.id = newTabId(layout_.tabs);
  t.name = ss(name);
  t.grid = normalize(t.grid);
  layout_.tabs.push_back(t);
  const bool activate = layout_.active_tab.empty();
  if (activate) layout_.active_tab = t.id;
  emit tabsChanged();
  if (activate) emit activeTabChanged(qs(t.id));
  emit changed();
  return qs(t.id);
}

void LayoutModel::removeTab(const QString& id) {
  auto& tabs = layout_.tabs;
  auto it = std::find_if(tabs.begin(), tabs.end(), [&](const Tab& t) { return t.id == ss(id); });
  if (it == tabs.end()) return;
  const auto index = it - tabs.begin();
  tabs.erase(it);
  const bool was_active = layout_.active_tab == ss(id);
  if (was_active) {
    if (tabs.empty())
      layout_.active_tab.clear();
    else
      layout_.active_tab = tabs[static_cast<size_t>(std::min<std::ptrdiff_t>(index, std::ssize(tabs) - 1))].id;
  }
  emit tabsChanged();
  if (was_active) emit activeTabChanged(qs(layout_.active_tab));
  emit changed();
}

void LayoutModel::renameTab(const QString& id, const QString& name) {
  Tab* t = findTab(id);
  if (!t || t->name == ss(name)) return;
  t->name = ss(name);
  emitTabs();
}

void LayoutModel::moveTab(const QString& id, int index) {
  auto& tabs = layout_.tabs;
  auto it = std::find_if(tabs.begin(), tabs.end(), [&](const Tab& t) { return t.id == ss(id); });
  if (it == tabs.end()) return;
  const auto from = it - tabs.begin();
  const auto to = std::clamp<std::ptrdiff_t>(index, 0, std::ssize(tabs) - 1);
  if (from == to) return;
  Tab moving = std::move(*it);
  tabs.erase(it);
  tabs.insert(tabs.begin() + to, std::move(moving));
  emitTabs();
}

void LayoutModel::setActiveTab(const QString& id) {
  if (!tab(id) || layout_.active_tab == ss(id)) return;
  layout_.active_tab = ss(id);
  emit activeTabChanged(id);
  emit changed();
}

void LayoutModel::setTabDwell(const QString& id, int dwell_s) {
  Tab* t = findTab(id);
  if (!t || dwell_s <= 0 || t->dwell_s == dwell_s) return;
  t->dwell_s = dwell_s;
  emitTabs();
}

void LayoutModel::setTabInRotation(const QString& id, bool in_rotation) {
  Tab* t = findTab(id);
  if (!t || t->in_rotation == in_rotation) return;
  t->in_rotation = in_rotation;
  emitTabs();
}

void LayoutModel::setRotation(bool enabled, bool pause_on_event) {
  if (layout_.rotation_enabled == enabled && layout_.pause_on_event == pause_on_event) return;
  layout_.rotation_enabled = enabled;
  layout_.pause_on_event = pause_on_event;
  // 순환 설정만의 신호는 계약에 없다 — 저장 트리거만
  emit changed();
}

QStringList LayoutModel::setGridSize(const QString& tab, int rows, int cols) {
  Tab* t = findTab(tab);
  if (!t) return {};
  std::vector<std::string> cut;
  editGrid(tab, [&](Grid& g) {
    cut = resize(g, rows, cols);
    // 빈 칸에는 숨겨 둔 카메라를 차례로 되돌리고, 새로 넘친 카메라는 숨김에 더한다(디자인 S1-03)
    std::vector<std::string> hidden = t->hidden;
    for (Cell& c : g.cells)
      if (!c.camera && !hidden.empty()) {
        c.camera = hidden.front();
        hidden.erase(hidden.begin());
      }
    hidden.insert(hidden.end(), cut.begin(), cut.end());
    t->hidden = std::move(hidden);
  });
  return toQStringList(cut);
}

void LayoutModel::setHiddenCameras(const QString& tab, const QStringList& cameras) {
  Tab* t = findTab(tab);
  std::vector<std::string> ids;
  for (const QString& id : cameras) ids.push_back(ss(id));
  if (!t || t->hidden == ids) return;
  t->hidden = std::move(ids);
  emit changed();  // 그리드는 그대로 — 저장만
}

QStringList LayoutModel::applyPreset(const QString& tab, const QString& name) {
  auto shape = preset(ss(name));
  if (!shape) return {};
  std::vector<std::string> cut;
  editGrid(tab, [&](Grid& g) {
    Grid next = *shape;
    cut = refill(next, g);
    g = std::move(next);
  });
  return toQStringList(cut);
}

void LayoutModel::setCellCamera(const QString& tab, int r, int c, const std::optional<QString>& camera) {
  editGrid(tab, [&](Grid& g) {
    const int i = cellAt(g, r, c);
    if (i < 0) return;
    Cell& cell = g.cells[static_cast<size_t>(i)];
    const std::optional<std::string> id = camera && !camera->isEmpty() ? std::optional(ss(*camera)) : std::nullopt;
    if (cell.camera == id) return;
    cell.camera = id;
    cell.stream = "auto";
  });
}

void LayoutModel::swapCells(const QString& tab, int r1, int c1, int r2, int c2) {
  editGrid(tab, [&](Grid& g) { layout::dropTile(g, r1, c1, r2, c2, true); });
}

int LayoutModel::mergeCells(const QString& tab, const QRect& area) {
  std::optional<int> dropped;
  editGrid(tab, [&](Grid& g) { dropped = merge(g, area); });
  return dropped.value_or(-1);
}

void LayoutModel::unmergeCell(const QString& tab, int r, int c) {
  editGrid(tab, [&](Grid& g) { unmerge(g, r, c); });
}

void LayoutModel::clearCell(const QString& tab, int r, int c) { setCellCamera(tab, r, c, std::nullopt); }

QStringList LayoutModel::dropCameras(const QString& tab, int r, int c, const QStringList& cameras) {
  std::vector<std::string> ids;
  for (const QString& id : cameras) ids.push_back(ss(id));
  if (!findTab(tab)) return cameras;
  std::vector<std::string> left;
  editGrid(tab, [&](Grid& g) { left = layout::dropCameras(g, r, c, ids); });
  return toQStringList(left);
}

void LayoutModel::dropTile(const QString& tab, int from_r, int from_c, int to_r, int to_c, bool swap) {
  editGrid(tab, [&](Grid& g) { layout::dropTile(g, from_r, from_c, to_r, to_c, swap); });
}

void LayoutModel::setWindows(const nlohmann::json& windows) {
  if (!windows.is_array() || layout_.windows == windows) return;
  layout_.windows = windows;
  emit windowsChanged();
  emit changed();
}

void LayoutModel::setShortcuts(const std::map<std::string, std::string>& shortcuts) {
  if (layout_.shortcuts == shortcuts) return;
  layout_.shortcuts = shortcuts;
  emit shortcutsChanged();
  emit changed();
}

nlohmann::json LayoutModel::savedFilters() const {
  const auto it = layout_.extra.find("saved_filters");
  return it != layout_.extra.end() ? *it : nlohmann::json();
}

void LayoutModel::setSavedFilters(const nlohmann::json& filters) {
  // 모르는 최상위 키(extra)로 보존되던 칸이다 — 그대로 그 자리에 두어 병합(키 단위)이 같은 규칙을 쓴다
  if (!filters.is_array() || savedFilters() == filters) return;
  layout_.extra["saved_filters"] = filters;
  emit changed();
}

void LayoutModel::setTree(const nlohmann::json& tree) {
  if (!tree.is_object() || layout_.tree == tree) return;
  layout_.tree = tree;
  emit changed();
}

void LayoutModel::setPlayback(const nlohmann::json& playback) {
  if (!playback.is_object() || layout_.playback == playback) return;
  layout_.playback = playback;
  emit changed();
}

}  // namespace nvr::client::layout
