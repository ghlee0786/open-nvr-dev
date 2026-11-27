#include "screens/region_group/region_group_logic.h"

#include <algorithm>

#include <QSet>

#include "common/json_util.h"

namespace nvr::client::screens::region_group {

using nlohmann::json;

namespace {

QString jstr(const json& j, const char* key) {
  if (!j.is_object() || !j.contains(key) || !j.at(key).is_string()) return {};
  return qs(j.at(key).get<std::string>());
}
int jint(const json& j, const char* key) {
  return j.is_object() && j.contains(key) && j.at(key).is_number() ? j.at(key).get<int>() : 0;
}

QString regionPath(const QString& id) { return QStringLiteral("/api/v1/regions/") + id; }

}  // namespace

bool regionsHaveField(const json& j, const char* key) {
  if (!j.is_array()) return false;
  return std::any_of(j.begin(), j.end(), [key](const json& r) { return r.is_object() && r.contains(key); });
}

namespace {
struct TypeRow {
  const char* code;
  const char* label;
  const char* tone;
};
const TypeRow kTypes[] = {{"site", "사이트", "pu"}, {"building", "건물", "ac"}, {"floor", "층", "okt"},
                          {"zone", "구역", "evt"},  {"room", "호실", "tx2"}};
}  // namespace

QStringList regionTypeCodes() {
  QStringList out;
  for (const TypeRow& t : kTypes) out << QString::fromLatin1(t.code);
  return out;
}

QString regionTypeLabel(const QString& code) {
  for (const TypeRow& t : kTypes)
    if (code == QLatin1String(t.code)) return QString::fromUtf8(t.label);
  return code;
}

QString regionTypeCode(const QString& label) {
  for (const TypeRow& t : kTypes)
    if (label == QString::fromUtf8(t.label) || label == QLatin1String(t.code)) return QString::fromLatin1(t.code);
  return label;
}

QString regionTypeTone(const QString& label) {
  for (const TypeRow& t : kTypes)
    if (label == QString::fromUtf8(t.label) || label == QLatin1String(t.code)) return QString::fromLatin1(t.tone);
  return QStringLiteral("tx3");  // 카메라 · 모르는 유형
}

bool cameraOnline(const QString& state) {
  return state == QLatin1String("streaming") || state == QLatin1String("connected") || state == QLatin1String("online") ||
         state == QLatin1String("recording");
}

bool cameraNameShowsRegion(const QString& name, const QStringList& path) {
  const QString first = name.section(QLatin1Char(' '), 0, 0);
  if (first.size() < 2) return false;
  return std::any_of(path.begin(), path.end(), [&](const QString& r) { return r.startsWith(first); });
}

AccessPreview accessPreviewFromJson(const json& j) {
  AccessPreview out;
  if (!j.is_object()) return out;
  auto people = [](const json& a) {
    QList<AccessPreview::Person> list;
    if (!a.is_array()) return list;
    for (const json& p : a) {
      if (p.is_string()) {
        list << AccessPreview::Person{qs(p.get<std::string>()), {}};
        continue;
      }
      QStringList detail;
      for (const char* k : {"role", "rule"})
        if (!jstr(p, k).isEmpty()) detail << jstr(p, k);
      list << AccessPreview::Person{jstr(p, "user"), detail.join(QStringLiteral(" · "))};
    }
    return list;
  };
  out.lose = people(j.value("lose", json()));
  out.gain = people(j.value("gain", json()));
  const auto count = [&j](const char* k, qsizetype fallback) {
    return j.contains(k) && j[k].is_number_integer() ? j[k].get<int>() : static_cast<int>(fallback);
  };
  out.lose_count = count("lose_count", out.lose.size());
  out.gain_count = count("gain_count", out.gain.size());
  out.names_hidden = j.value("names_hidden", false) == true;
  out.same = j.contains("same") && j["same"].is_number() ? j["same"].get<int>() : -1;
  out.same_note = jstr(j, "same_note");
  return out;
}

QList<Region> regionsFromJson(const json& j) {
  QList<Region> out;
  if (!j.is_array()) return out;
  for (const json& r : j) {
    Region x{jstr(r, "id"), jstr(r, "parent_id"), jstr(r, "name"), jint(r, "sort"), jstr(r, "type"), jstr(r, "map_name")};
    if (!x.id.isEmpty()) out << x;
  }
  return out;
}

QList<Camera> camerasFromJson(const json& j) {
  QList<Camera> out;
  if (!j.is_array()) return out;
  for (const json& c : j) {
    Camera x{jstr(c, "id"), jstr(c, "name"), jstr(c, "host"), jstr(c, "region_id"), jstr(c, "probe_state"), jstr(c, "state"),
             jstr(c, "suggested_region_id")};
    if (x.id.isEmpty()) continue;
    if (x.name.isEmpty()) x.name = x.id;
    out << x;
  }
  return out;
}

QList<Group> groupsFromJson(const json& j) {
  QList<Group> out;
  if (!j.is_array()) return out;
  for (const json& g : j) {
    Group x{jstr(g, "id"), jstr(g, "name"), jint(g, "sort"), {}, jstr(g, "description"), jstr(g, "parent_id")};
    if (x.id.isEmpty()) continue;
    if (g.contains("members") && g["members"].is_array())
      for (const json& m : g["members"])
        if (m.is_string()) x.members << qs(m.get<std::string>());
    out << x;
  }
  std::stable_sort(out.begin(), out.end(), [](const Group& a, const Group& b) {
    return a.sort != b.sort ? a.sort < b.sort : a.name < b.name;
  });
  return out;
}

RegionIndex::RegionIndex(const QList<Region>& regions) {
  for (const Region& r : regions) regions_.insert(r.id, r);
}

const Region* RegionIndex::find(const QString& id) const {
  auto it = regions_.constFind(id);
  return it == regions_.constEnd() ? nullptr : &it.value();
}

QString RegionIndex::effectiveParent(const Region& r) const {
  return r.parent.isEmpty() || !regions_.contains(r.parent) || r.parent == r.id ? QString() : r.parent;
}

QStringList RegionIndex::children(const QString& id) const {
  QList<const Region*> kids;
  for (const Region& r : regions_)
    if (effectiveParent(r) == id && r.id != id) kids << &r;
  std::sort(kids.begin(), kids.end(), [](const Region* a, const Region* b) {
    if (a->sort != b->sort) return a->sort < b->sort;
    if (a->name != b->name) return a->name < b->name;
    return a->id < b->id;
  });
  QStringList out;
  for (const Region* r : kids) out << r->id;
  return out;
}

QStringList RegionIndex::subtree(const QString& id) const {
  QStringList out{id};
  QSet<QString> seen{id};
  // 너비 우선 — 서버가 순환을 막지만 데이터가 깨져도 멈추게 본 것은 다시 넣지 않는다
  for (int i = 0; i < out.size(); ++i)
    for (const QString& c : children(out[i]))
      if (!seen.contains(c)) {
        seen.insert(c);
        out << c;
      }
  return out;
}

QStringList RegionIndex::pathNames(const QString& id) const {
  QStringList out;
  QSet<QString> seen;
  for (const Region* r = find(id); r && !seen.contains(r->id); r = find(effectiveParent(*r))) {
    seen.insert(r->id);
    out.prepend(r->name);
  }
  return out;
}

bool RegionIndex::canMove(const QString& id, const QString& new_parent) const {
  if (!find(id)) return false;
  if (new_parent.isEmpty()) return true;
  return find(new_parent) && !subtree(id).contains(new_parent);
}

int directCameraCount(const QList<Camera>& cameras, const QString& region) {
  return int(std::count_if(cameras.begin(), cameras.end(), [&](const Camera& c) { return c.region == region; }));
}

int totalCameraCount(const RegionIndex& index, const QList<Camera>& cameras, const QString& region) {
  const QStringList ids = index.subtree(region);
  const QSet<QString> set(ids.begin(), ids.end());
  return int(std::count_if(cameras.begin(), cameras.end(), [&](const Camera& c) { return set.contains(c.region); }));
}

QList<Camera> unassignedCameras(const RegionIndex& index, const QList<Camera>& cameras) {
  QList<Camera> out;
  for (const Camera& c : cameras)
    if (c.region.isEmpty() || !index.find(c.region)) out << c;
  return out;
}

QList<Op> moveRegionOps(const RegionIndex& index, const QString& id, const QString& new_parent, const QString& before) {
  QList<Op> ops;
  if (!index.canMove(id, new_parent) || before == id) return ops;
  const Region* self = index.find(id);
  QStringList order = index.children(new_parent);
  order.removeAll(id);
  const int at = before.isEmpty() ? -1 : order.indexOf(before);
  order.insert(at < 0 ? order.size() : at, id);
  for (int i = 0; i < order.size(); ++i) {
    const Region* r = index.find(order[i]);
    json body = json::object();
    if (r->sort != i) body["sort"] = i;
    if (r->id == id && self->parent != new_parent) body["parent_id"] = ss(new_parent);
    if (!body.empty()) ops << Op{"PUT", regionPath(r->id), body};
  }
  return ops;
}

namespace {
const Group* findGroup(const QList<Group>& groups, const QString& id) {
  for (const Group& g : groups)
    if (g.id == id) return &g;
  return nullptr;
}
// 상위 표기를 따르지 않는(최상위) 그룹인가
bool rawTop(const QList<Group>& groups, const Group& g) {
  return g.parent.isEmpty() || g.parent == g.id || !findGroup(groups, g.parent);
}
QString groupPath(const QString& id) { return QStringLiteral("/api/v1/groups/") + id; }
}  // namespace

QString groupParent(const QList<Group>& groups, const QString& id) {
  const Group* g = findGroup(groups, id);
  if (!g || rawTop(groups, *g)) return {};
  const Group* p = findGroup(groups, g->parent);
  return rawTop(groups, *p) ? p->id : QString();
}

QStringList groupChildren(const QList<Group>& groups, const QString& parent) {
  QStringList out;
  for (const Group& g : groups)  // groupsFromJson 이 sort → 이름 순으로 둔다
    if (groupParent(groups, g.id) == parent) out << g.id;
  return out;
}

bool canMoveGroup(const QList<Group>& groups, const QString& id, const QString& new_parent) {
  if (!findGroup(groups, id)) return false;
  if (new_parent.isEmpty()) return true;
  if (new_parent == id || !findGroup(groups, new_parent) || !groupParent(groups, new_parent).isEmpty()) return false;
  return groupChildren(groups, id).isEmpty();
}

QList<Op> moveGroupOps(const QList<Group>& groups, const QString& id, const QString& new_parent, const QString& before) {
  QList<Op> ops;
  if (!canMoveGroup(groups, id, new_parent) || before == id) return ops;
  const bool reparent = groupParent(groups, id) != new_parent;
  QStringList order = groupChildren(groups, new_parent);
  order.removeAll(id);
  const int at = before.isEmpty() ? -1 : order.indexOf(before);
  order.insert(at < 0 ? order.size() : at, id);
  for (int i = 0; i < order.size(); ++i) {
    const Group* g = findGroup(groups, order[i]);
    json body = json::object();
    if (g->sort != i) body["sort"] = i;
    if (g->id == id && reparent) body["parent_id"] = ss(new_parent);
    if (!body.empty()) ops << Op{"PUT", groupPath(g->id), body};
  }
  return ops;
}

QList<Op> moveGroupOps(const QList<Group>& groups, const QString& id, const QString& before) {
  return moveGroupOps(groups, id, groupParent(groups, id), before);
}

QList<Op> deleteGroupOps(const QList<Group>& groups, const QString& id) {
  QList<Op> ops;
  if (!findGroup(groups, id)) return ops;
  int sort = int(groupChildren(groups, QString()).size());
  for (const QString& c : groupChildren(groups, id)) ops << Op{"PUT", groupPath(c), json{{"parent_id", ""}, {"sort", sort++}}};
  ops << Op{"DELETE", groupPath(id), json()};
  return ops;
}

DeletePlan deletePlan(const RegionIndex& index, const QList<Camera>& cameras, const QString& id) {
  DeletePlan plan;
  const Region* self = index.find(id);
  if (!self) return plan;
  plan.parent = index.find(self->parent) ? self->parent : QString();
  plan.regions = index.children(id);
  for (const Camera& c : cameras)
    if (c.region == id) plan.cameras << c.id;
  plan.subtree_regions = int(index.subtree(id).size()) - 1;
  plan.subtree_cameras = totalCameraCount(index, cameras, id);
  // 상위 지역의 끝에 같은 순서로 붙인다
  int sort = int(index.children(plan.parent).size());
  for (const QString& r : plan.regions)
    plan.ops << Op{"PUT", regionPath(r), json{{"parent_id", ss(plan.parent)}, {"sort", sort++}}};
  for (const QString& c : plan.cameras)
    plan.ops << Op{"PUT", QStringLiteral("/api/v1/cameras/") + c, json{{"region_id", ss(plan.parent)}}};
  plan.ops << Op{"DELETE", regionPath(id), json()};
  return plan;
}

QString defaultMoveTarget(const RegionIndex& index, const QString& from, const QString& fallback) {
  if (!index.find(from)) return index.find(fallback) ? fallback : QString();
  QStringList chain;  // 최상위 → from
  QSet<QString> seen;
  for (const Region* r = index.find(from); r && !seen.contains(r->id); r = index.find(r->parent)) {
    seen.insert(r->id);
    chain.prepend(r->id);
  }
  for (const QString& id : chain) {
    const Region* r = index.find(id);
    const QStringList sib = index.children(index.find(r->parent) ? r->parent : QString());
    if (sib.size() < 2) continue;
    const int at = int(sib.indexOf(id));
    return at + 1 < sib.size() ? sib[at + 1] : sib[at - 1];
  }
  return {};
}

namespace {
json* findById(json* arr, const std::string& id) {
  if (!arr || !arr->is_array()) return nullptr;
  for (json& o : *arr)
    if (o.is_object() && o.value("id", std::string()) == id) return &o;
  return nullptr;
}
void eraseById(json* arr, const std::string& id) {
  if (!arr || !arr->is_array()) return;
  for (auto it = arr->begin(); it != arr->end(); ++it)
    if (it->is_object() && it->value("id", std::string()) == id) {
      arr->erase(it);
      return;
    }
}
}  // namespace

void applyOps(const QList<Op>& ops, json* regions, json* cameras, json* groups) {
  for (const Op& op : ops) {
    const QStringList parts = op.path.split(QLatin1Char('/'), Qt::SkipEmptyParts);  // api v1 kind id [members]
    if (parts.size() < 4) continue;
    const QString& kind = parts[2];
    const std::string id = ss(parts[3]);
    json* arr = kind == QLatin1String("regions") ? regions : kind == QLatin1String("cameras") ? cameras
                : kind == QLatin1String("groups")                                         ? groups
                                                                                           : nullptr;
    if (!arr) continue;
    if (op.method == "DELETE") {
      eraseById(arr, id);
      continue;
    }
    if (op.method != "PUT" || !op.body.is_object()) continue;
    json* o = findById(arr, id);
    if (!o) continue;
    if (parts.size() == 5 && parts[4] == QLatin1String("members")) {
      if (op.body.contains("members")) (*o)["members"] = op.body["members"];
    } else {
      o->update(op.body);
    }
  }
}

int ruleCount(const json& roles, const char* scope, const QString& target_id) {
  int n = 0;
  if (!roles.is_array()) return 0;
  const std::string target = ss(target_id);
  for (const json& r : roles) {
    if (!r.is_object() || !r.contains("camera_rules") || !r["camera_rules"].is_array()) continue;
    for (const json& rule : r["camera_rules"])
      if (rule.value("scope", std::string()) == scope && rule.value("target", std::string()) == target) ++n;
  }
  return n;
}

}  // namespace nvr::client::screens::region_group
