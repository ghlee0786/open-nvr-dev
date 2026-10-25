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

QList<Region> regionsFromJson(const json& j) {
  QList<Region> out;
  if (!j.is_array()) return out;
  for (const json& r : j) {
    Region x{jstr(r, "id"), jstr(r, "parent_id"), jstr(r, "name"), jint(r, "sort")};
    if (!x.id.isEmpty()) out << x;
  }
  return out;
}

QList<Camera> camerasFromJson(const json& j) {
  QList<Camera> out;
  if (!j.is_array()) return out;
  for (const json& c : j) {
    Camera x{jstr(c, "id"), jstr(c, "name"), jstr(c, "host"), jstr(c, "region_id"), jstr(c, "probe_state")};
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
    Group x{jstr(g, "id"), jstr(g, "name"), jint(g, "sort"), {}};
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

QList<Op> moveGroupOps(const QList<Group>& groups, const QString& id, const QString& before) {
  QList<Op> ops;
  QStringList order;
  for (const Group& g : groups) order << g.id;
  if (!order.contains(id) || before == id) return ops;
  order.removeAll(id);
  const int at = before.isEmpty() ? -1 : order.indexOf(before);
  order.insert(at < 0 ? order.size() : at, id);
  for (int i = 0; i < order.size(); ++i) {
    const auto g = std::find_if(groups.begin(), groups.end(), [&](const Group& x) { return x.id == order[i]; });
    if (g->sort != i) ops << Op{"PUT", QStringLiteral("/api/v1/groups/") + g->id, json{{"sort", i}}};
  }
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
