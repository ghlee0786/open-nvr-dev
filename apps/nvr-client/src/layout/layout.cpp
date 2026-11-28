#include "layout/layout.h"

#include <algorithm>
#include <cmath>
#include <set>

#include <QRandomGenerator>
#include <QString>

#include "layout/grid_engine.h"

namespace nvr::client::layout {
namespace {

using nlohmann::json;

const json& member(const json& o, const char* key) {
  static const json kNull;
  if (!o.is_object()) return kNull;
  auto it = o.find(key);
  return it == o.end() ? kNull : *it;
}

std::optional<int> intOf(const json& v) {
  if (!v.is_number()) return std::nullopt;
  const double d = v.get<double>();
  if (!std::isfinite(d)) return std::nullopt;
  return static_cast<int>(std::clamp(d, -1e9, 1e9));
}

int intOr(const json& v, int def) { return intOf(v).value_or(def); }
bool boolOr(const json& v, bool def) { return v.is_boolean() ? v.get<bool>() : def; }
std::string strOr(const json& v, std::string def) { return v.is_string() ? v.get<std::string>() : def; }

// o 에서 known 에 없는 키만
json unknownKeys(const json& o, std::initializer_list<const char*> known) {
  json out = json::object();
  if (!o.is_object()) return out;
  for (auto it = o.begin(); it != o.end(); ++it)
    if (std::none_of(known.begin(), known.end(), [&](const char* k) { return it.key() == k; }))
      out[it.key()] = it.value();
  return out;
}

json objectOr(const json& v) { return v.is_object() ? v : json::object(); }

std::optional<Cell> cellFromJson(const json& j) {
  auto r = intOf(member(j, "r")), c = intOf(member(j, "c"));
  if (!r || !c) return std::nullopt;
  Cell cell;
  cell.r = *r;
  cell.c = *c;
  cell.rs = intOr(member(j, "rs"), 1);
  cell.cs = intOr(member(j, "cs"), 1);
  if (const json& cam = member(j, "camera"); cam.is_string()) cell.camera = cam.get<std::string>();
  cell.stream = strOr(member(j, "stream"), "auto");
  return cell;
}

Tab tabFromJson(const json& j) {
  Tab t;
  t.id = strOr(member(j, "id"), "");
  t.name = strOr(member(j, "name"), "");
  t.dwell_s = intOr(member(j, "dwell_s"), 15);
  if (t.dwell_s <= 0) t.dwell_s = 15;
  t.in_rotation = boolOr(member(j, "in_rotation"), true);
  const json& g = member(j, "grid");
  t.grid.rows = intOr(member(g, "rows"), 1);
  t.grid.cols = intOr(member(g, "cols"), 1);
  if (const json& cells = member(g, "cells"); cells.is_array())
    for (const json& cj : cells)
      if (auto cell = cellFromJson(cj)) t.grid.cells.push_back(std::move(*cell));
  t.grid = normalize(std::move(t.grid));
  if (const json& h = member(j, "hidden"); h.is_array())
    for (const json& cam : h)
      if (cam.is_string()) t.hidden.push_back(cam.get<std::string>());
  t.extra = unknownKeys(j, {"id", "name", "dwell_s", "in_rotation", "grid", "hidden"});
  if (json ge = unknownKeys(g, {"rows", "cols", "cells"}); !ge.empty()) t.extra["grid"] = std::move(ge);
  return t;
}

json cellToJson(const Cell& cell) {
  return {{"r", cell.r},
          {"c", cell.c},
          {"rs", cell.rs},
          {"cs", cell.cs},
          {"camera", cell.camera ? json(*cell.camera) : json(nullptr)},
          {"stream", cell.stream}};
}

}  // namespace

Layout fromJson(const json& j) {
  Layout l;
  if (const json& v = member(j, "version"); v.is_number_integer()) l.version = std::max<int64_t>(0, v.get<int64_t>());
  const json& live = member(j, "live");
  l.active_tab = strOr(member(live, "active_tab"), "");
  const json& rot = member(live, "rotation");
  l.rotation_enabled = boolOr(member(rot, "enabled"), false);
  l.pause_on_event = boolOr(member(rot, "pause_on_event"), true);
  if (const json& tabs = member(live, "tabs"); tabs.is_array())
    for (const json& tj : tabs)
      if (tj.is_object()) l.tabs.push_back(tabFromJson(tj));

  // 빈 id · 앞 탭과 겹치는 id 는 새로 준다
  std::set<std::string> seen;
  for (Tab& t : l.tabs) {
    if (t.id.empty() || seen.count(t.id)) t.id = newTabId(l.tabs);
    seen.insert(t.id);
  }
  if (!seen.count(l.active_tab)) l.active_tab = l.tabs.empty() ? std::string() : l.tabs.front().id;

  l.playback = objectOr(member(j, "playback"));
  if (const json& w = member(j, "windows"); w.is_array()) l.windows = w;
  l.tree = objectOr(member(j, "tree"));
  if (const json& sc = member(j, "shortcuts"); sc.is_object())
    for (auto it = sc.begin(); it != sc.end(); ++it)
      if (it.value().is_string()) l.shortcuts[it.key()] = it.value().get<std::string>();

  l.extra = unknownKeys(j, {"version", "live", "playback", "windows", "tree", "shortcuts"});
  if (json le = unknownKeys(live, {"active_tab", "rotation", "tabs"}); !le.empty()) l.extra["live"] = std::move(le);
  return l;
}

json tabToJson(const Tab& t) {
  json j = objectOr(t.extra);
  json g = objectOr(member(j, "grid"));
  g["rows"] = t.grid.rows;
  g["cols"] = t.grid.cols;
  g["cells"] = json::array();
  for (const Cell& cell : t.grid.cells) g["cells"].push_back(cellToJson(cell));
  j["id"] = t.id;
  j["name"] = t.name;
  j["dwell_s"] = t.dwell_s;
  j["in_rotation"] = t.in_rotation;
  j["grid"] = std::move(g);
  if (!t.hidden.empty()) j["hidden"] = t.hidden;
  return j;
}

json toJson(const Layout& l) {
  json j = objectOr(l.extra);
  json live = objectOr(member(j, "live"));
  live["active_tab"] = l.active_tab;
  live["rotation"] = {{"enabled", l.rotation_enabled}, {"pause_on_event", l.pause_on_event}};
  live["tabs"] = json::array();
  for (const Tab& t : l.tabs) live["tabs"].push_back(tabToJson(t));
  j["version"] = l.version;
  j["live"] = std::move(live);
  j["playback"] = l.playback;
  j["windows"] = l.windows;
  j["tree"] = l.tree;
  j["shortcuts"] = json(l.shortcuts);
  return j;
}

std::string newTabId(const std::vector<Tab>& existing) {
  for (;;) {
    const quint32 v = QRandomGenerator::global()->generate() & 0xFFFFFFu;
    std::string id = "t" + QStringLiteral("%1").arg(v, 6, 16, QLatin1Char('0')).toStdString();
    if (std::none_of(existing.begin(), existing.end(), [&](const Tab& t) { return t.id == id; })) return id;
  }
}

}  // namespace nvr::client::layout
