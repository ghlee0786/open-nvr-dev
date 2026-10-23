#include "layout/layout_merge.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "common/json_util.h"

namespace nvr::client::layout {
namespace {

using nlohmann::json;

// nullptr = 그 키가 없음(지워짐)
const json* find(const json* o, const std::string& key) {
  if (!o || !o->is_object()) return nullptr;
  auto it = o->find(key);
  return it == o->end() ? nullptr : &*it;
}

bool same(const json* a, const json* b) { return a && b ? *a == *b : a == b; }

// 3-way 규칙 하나. 둘 다 바뀌었으면 conflict 를 세우고 로컬을 — 한쪽이 지웠으면 바꾼 쪽을 살린다.
const json* pick(const json* b, const json* l, const json* s, bool& conflict) {
  if (same(l, s)) return l;
  if (same(l, b)) return s;
  if (same(s, b)) return l;
  conflict = true;
  return l ? l : s;
}

std::set<std::string> keysOf(std::initializer_list<const json*> objs) {
  std::set<std::string> keys;
  for (const json* o : objs)
    if (o && o->is_object())
      for (auto it = o->begin(); it != o->end(); ++it) keys.insert(it.key());
  return keys;
}

// 섹션 하나: 셋 다 객체(base 는 없어도 됨)면 키마다 pick, 아니면 값 통째로
std::optional<json> mergeValue(const json* b, const json* l, const json* s) {
  bool conflict = false;
  if (l && s && l->is_object() && s->is_object() && (!b || b->is_object())) {
    json out = json::object();
    for (const auto& key : keysOf({b, l, s}))
      if (const json* v = pick(find(b, key), find(l, key), find(s, key), conflict)) out[key] = *v;
    return out;
  }
  const json* v = pick(b, l, s, conflict);
  return v ? std::optional<json>(*v) : std::nullopt;
}

// 섹션들(skip 키 제외)을 out 에 병합해 넣는다
void mergeSections(const json* b, const json* l, const json* s, std::initializer_list<const char*> skip, json& out) {
  for (const auto& key : keysOf({b, l, s})) {
    if (std::any_of(skip.begin(), skip.end(), [&](const char* k) { return key == k; })) continue;
    if (auto v = mergeValue(find(b, key), find(l, key), find(s, key))) out[key] = std::move(*v);
  }
}

struct TabSet {
  std::vector<std::string> order;
  std::map<std::string, json> byId;
  explicit TabSet(const Layout& l) {
    for (const Tab& t : l.tabs) {
      order.push_back(t.id);
      byId.emplace(t.id, tabToJson(t));
    }
  }
  const json* get(const std::string& id) const {
    auto it = byId.find(id);
    return it == byId.end() ? nullptr : &it->second;
  }
};

}  // namespace

MergeResult mergeLayouts(const Layout& base, const Layout& local, const Layout& server) {
  const json jb = toJson(base), jl = toJson(local), js = toJson(server);
  json out = json::object();
  mergeSections(&jb, &jl, &js, {"version", "live"}, out);
  json live = json::object();
  mergeSections(find(&jb, "live"), find(&jl, "live"), find(&js, "live"), {"tabs"}, live);

  const TabSet tb(base), tl(local), ts(server);
  MergeResult result;
  live["tabs"] = json::array();
  auto take = [&](const std::string& id) {
    bool conflict = false;
    if (const json* v = pick(tb.get(id), tl.get(id), ts.get(id), conflict)) live["tabs"].push_back(*v);
    if (conflict) result.conflicts << qs(id);
  };
  for (const auto& id : ts.order) take(id);
  for (const auto& id : tl.order)
    if (!ts.get(id)) take(id);
  out["live"] = std::move(live);

  result.layout = fromJson(out);
  result.layout.version = server.version;
  return result;
}

}  // namespace nvr::client::layout
