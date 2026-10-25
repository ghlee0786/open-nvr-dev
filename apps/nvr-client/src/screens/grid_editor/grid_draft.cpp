#include "screens/grid_editor/grid_draft.h"

#include <algorithm>
#include <set>
#include <utility>

#include "common/json_util.h"
#include "layout/grid_engine.h"

namespace nvr::client::screens::grid_editor {

using nlohmann::json;

namespace {

constexpr const char* kHiddenKey = "hidden";
constexpr const char* kPauseOnInputKey = "pause_on_input";
constexpr const char* kRotateWindowsKey = "rotate_windows";

bool boolKey(const json& obj, const char* key, bool fallback) {
  if (!obj.is_object()) return fallback;
  auto it = obj.find(key);
  return it != obj.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

// 칸 모양만(카메라 · stream 없이)
layout::Grid shapeOf(layout::Grid g) {
  for (layout::Cell& c : g.cells) {
    c.camera.reset();
    c.stream = "auto";
  }
  return g;
}

int mergedCount(const layout::Grid& g) {
  return static_cast<int>(std::count_if(g.cells.begin(), g.cells.end(), [](const layout::Cell& c) { return c.rs > 1 || c.cs > 1; }));
}

QRect areaOf(const layout::Cell& c) { return QRect(c.c, c.r, c.cs, c.rs); }

}  // namespace

const std::vector<EditorPreset>& editorPresets() {
  static const std::vector<EditorPreset> list = {
      {QStringLiteral("1"), QStringLiteral("1")},       {QStringLiteral("2x2"), QStringLiteral("2×2")},
      {QStringLiteral("3x3"), QStringLiteral("3×3")},   {QStringLiteral("4x4"), QStringLiteral("4×4")},
      {QStringLiteral("5x5"), QStringLiteral("5×5")},   {QStringLiteral("1+5"), QStringLiteral("1+5")},
      {QStringLiteral("1+7"), QStringLiteral("1+7")},   {QStringLiteral("1+12"), QStringLiteral("1+12")},
      {QStringLiteral("2+8"), QStringLiteral("2+8")},
  };
  return list;
}

std::optional<layout::Grid> editorPresetGrid(const QString& id) {
  for (int n = 1; n <= 5; ++n)
    if (id == (n == 1 ? QStringLiteral("1") : QStringLiteral("%1x%1").arg(n))) return layout::normalize(layout::Grid{n, n});
  return layout::preset(ss(id));  // 1+5 · 1+7 · 1+12 · 2+8
}

QString editorPresetOf(const layout::Grid& grid) {
  const layout::Grid shape = shapeOf(grid);
  for (const EditorPreset& p : editorPresets())
    if (editorPresetGrid(p.id) == shape) return p.id;
  return {};
}

std::vector<std::string> GridDraft::hiddenOf(const layout::Tab& t) {
  std::vector<std::string> out;
  auto it = t.extra.find(kHiddenKey);
  if (it == t.extra.end() || !it->is_array()) return out;
  std::set<std::string> placed;
  for (const layout::Cell& c : t.grid.cells)
    if (c.camera) placed.insert(*c.camera);
  for (const json& v : *it)
    if (v.is_string() && !v.get<std::string>().empty() && !placed.count(v.get<std::string>())) out.push_back(v.get<std::string>());
  return out;
}

GridDraft::GridDraft(const layout::Layout& l, const QString& tab) {
  for (const layout::Tab& t : l.tabs) {
    state_.order.push_back(t.id);
    if (t.id == ss(tab)) {
      state_.tab = t;
      valid_ = true;
    }
  }
  state_.hidden = hiddenOf(state_.tab);
  state_.pause_on_event = l.pause_on_event;
  const json live = l.extra.is_object() ? l.extra.value("live", json::object()) : json::object();
  state_.pause_on_input = boolKey(live, kPauseOnInputKey, true);
  state_.rotate_windows = boolKey(live, kRotateWindowsKey, false);
}

template <class Fn>
bool GridDraft::commit(Fn&& fn) {
  if (!valid_) return false;
  State before = state_;
  fn(state_);
  if (state_ == before) return false;
  history_.push_back(std::move(before));
  return true;
}

bool GridDraft::undo() {
  if (history_.empty()) return false;
  state_ = std::move(history_.back());
  history_.pop_back();
  return true;
}

void GridDraft::refillHidden() { state_.hidden = layout::fillEmpty(state_.tab.grid, state_.hidden); }

QString GridDraft::applyPreset(const QString& id) {
  auto shape = editorPresetGrid(id);
  if (!shape) return {};
  const bool changed = commit([&](State& s) {
    layout::Grid next = *shape;
    std::vector<std::string> cut = layout::refill(next, s.tab.grid);
    s.tab.grid = std::move(next);
    cut.insert(cut.end(), s.hidden.begin(), s.hidden.end());
    s.hidden = std::move(cut);
    refillHidden();
  });
  if (!changed) return {};
  const auto label = std::find_if(editorPresets().begin(), editorPresets().end(), [&](const EditorPreset& p) { return p.id == id; });
  return QStringLiteral("프리셋 %1 적용함").arg(label->label);
}

QString GridDraft::resize(int rows, int cols) {
  rows = std::clamp(rows, 1, kMaxEditDim);
  cols = std::clamp(cols, 1, kMaxEditDim);
  const int merged_before = mergedCount(grid());
  const bool changed = commit([&](State& s) {
    if (s.tab.grid.rows == rows && s.tab.grid.cols == cols) return;
    std::vector<std::string> cut = layout::resize(s.tab.grid, rows, cols);
    cut.insert(cut.end(), s.hidden.begin(), s.hidden.end());
    s.hidden = std::move(cut);
    refillHidden();
  });
  if (!changed) return {};
  const int lost = merged_before - mergedCount(grid());
  QString text = QStringLiteral("행 %1 · 열 %2").arg(rows).arg(cols);
  if (lost > 0) text += QStringLiteral(" · 병합 %1개 풀림").arg(lost);
  return text;
}

bool GridDraft::canMerge(const QRect& selection) const {
  return layout::canMerge(grid(), layout::mergeArea(grid(), selection));
}

QString GridDraft::merge(const QRect& selection) {
  const QRect area = layout::mergeArea(grid(), selection);
  size_t hidden_before = state_.hidden.size();
  const bool changed = commit([&](State& s) {
    auto moved = layout::mergeKeeping(s.tab.grid, selection);
    if (!moved) return;
    s.hidden.insert(s.hidden.end(), moved->begin(), moved->end());
  });
  if (!changed) return {};
  QString text = QStringLiteral("%1×%2 로 병합함").arg(area.height()).arg(area.width());
  if (state_.hidden.size() > hidden_before)
    text += QStringLiteral(" · 카메라 %1대 숨김").arg(state_.hidden.size() - hidden_before);
  return text;
}

int GridDraft::mergedTouched(const std::vector<QPoint>& spots) const {
  int n = 0;
  for (const layout::Cell& c : grid().cells) {
    if (c.rs == 1 && c.cs == 1) continue;
    if (std::any_of(spots.begin(), spots.end(), [&](const QPoint& p) { return areaOf(c).contains(p); })) ++n;
  }
  return n;
}

QString GridDraft::unmerge(const std::vector<QPoint>& spots) {
  const int n = mergedTouched(spots);
  const bool changed = commit([&](State& s) {
    std::vector<QPoint> tops;
    for (const layout::Cell& c : s.tab.grid.cells)
      if ((c.rs > 1 || c.cs > 1) &&
          std::any_of(spots.begin(), spots.end(), [&](const QPoint& p) { return areaOf(c).contains(p); }))
        tops.emplace_back(c.c, c.r);
    for (const QPoint& p : tops) layout::unmerge(s.tab.grid, p.y(), p.x());
    refillHidden();
  });
  return changed ? QStringLiteral("병합 %1개 해제함").arg(n) : QString();
}

bool GridDraft::setName(const QString& name) {
  const std::string v = ss(name.trimmed());
  if (v.empty()) return false;
  return commit([&](State& s) { s.tab.name = v; });
}

bool GridDraft::setInRotation(bool on) {
  return commit([&](State& s) { s.tab.in_rotation = on; });
}

bool GridDraft::setDwell(int seconds) {
  if (seconds <= 0) return false;
  return commit([&](State& s) { s.tab.dwell_s = seconds; });
}

bool GridDraft::moveTab(const QString& id, int index) {
  return commit([&](State& s) {
    auto it = std::find(s.order.begin(), s.order.end(), ss(id));
    if (it == s.order.end()) return;
    std::string moving = std::move(*it);
    s.order.erase(it);
    index = std::clamp(index, 0, static_cast<int>(s.order.size()));
    s.order.insert(s.order.begin() + index, std::move(moving));
  });
}

bool GridDraft::setRotationRules(bool pause_on_event, bool pause_on_input, bool rotate_windows) {
  return commit([&](State& s) {
    s.pause_on_event = pause_on_event;
    s.pause_on_input = pause_on_input;
    s.rotate_windows = rotate_windows;
  });
}

QString GridDraft::summary() const {
  return QStringLiteral("%1×%2 · 칸 %3 · 병합 %4")
      .arg(grid().rows)
      .arg(grid().cols)
      .arg(grid().cells.size())
      .arg(mergedCount(grid()));
}

layout::Layout GridDraft::applyTo(layout::Layout current) const {
  if (!valid_) return current;
  for (layout::Tab& t : current.tabs) {
    if (t.id != state_.tab.id) continue;
    t.name = state_.tab.name;
    t.dwell_s = state_.tab.dwell_s;
    t.in_rotation = state_.tab.in_rotation;
    t.grid = state_.tab.grid;
    if (!t.extra.is_object()) t.extra = json::object();
    if (state_.hidden.empty())
      t.extra.erase(kHiddenKey);
    else
      t.extra[kHiddenKey] = state_.hidden;
  }
  // 순서: 작업본에 있는 탭은 그 순서로, 그 사이 새로 생긴 탭은 뒤에 원래 순서대로
  std::stable_sort(current.tabs.begin(), current.tabs.end(), [&](const layout::Tab& a, const layout::Tab& b) {
    const auto rank = [&](const layout::Tab& t) {
      return std::find(state_.order.begin(), state_.order.end(), t.id) - state_.order.begin();
    };
    return rank(a) < rank(b);
  });
  current.pause_on_event = state_.pause_on_event;
  if (!current.extra.is_object()) current.extra = json::object();
  json& live = current.extra["live"];
  if (!live.is_object()) live = json::object();
  live[kPauseOnInputKey] = state_.pause_on_input;
  live[kRotateWindowsKey] = state_.rotate_windows;
  return current;
}

}  // namespace nvr::client::screens::grid_editor
