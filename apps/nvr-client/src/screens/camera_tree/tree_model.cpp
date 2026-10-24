#include "screens/camera_tree/tree_model.h"

#include <algorithm>
#include <functional>

#include "common/json_util.h"
#include "nvrcore/dto.h"

namespace nvr::client::screens::camera_tree {

using nlohmann::json;

namespace {

QString str(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}

// dto 의 from_json 이 타입이 틀린 항목에 던지면 그 항목만 버린다.
template <class Dto, class Out, class Conv>
std::vector<Out> fromArray(const json& arr, Conv conv) {
  std::vector<Out> out;
  if (!arr.is_array()) return out;
  for (const json& j : arr) {
    try {
      Out o = conv(j.get<Dto>());
      if (!o.id.isEmpty()) out.push_back(std::move(o));
    } catch (const json::exception&) {
    }
  }
  return out;
}

bool byName(const QString& a, const QString& b) { return QString::localeAwareCompare(a, b) < 0; }

}  // namespace

Status statusOf(const LiveState& s) {
  if (s.connection == QLatin1String("offline") || s.connection == QLatin1String("auth_failed") ||
      s.connection == QLatin1String("unsupported"))
    return Status::Offline;
  // 녹화 중이면 연결은 된 것 — camera_state 를 아직 못 받았어도 정상으로 본다.
  if (s.recording == QLatin1String("recording")) return Status::Ok;
  if (s.recording == QLatin1String("not_recording") || s.recording == QLatin1String("gap"))
    return Status::NotRecording;
  return Status::Unknown;
}

std::vector<Camera> camerasFromJson(const json& arr) {
  return fromArray<nvr::dto::Camera, Camera>(arr, [](const nvr::dto::Camera& d) {
    Camera c{qs(d.id), qs(d.name), qs(d.host), qs(d.model), qs(d.region_id), d.effective_perms,
             d.capabilities.is_object() && d.capabilities.contains("ptz")};
    if (c.name.isEmpty()) c.name = c.id;
    return c;
  });
}

std::vector<Region> regionsFromJson(const json& arr) {
  return fromArray<nvr::dto::Region, Region>(arr, [](const nvr::dto::Region& d) {
    return Region{qs(d.id), qs(d.parent_id), qs(d.name), d.sort};
  });
}

std::vector<Group> groupsFromJson(const json& arr) {
  return fromArray<nvr::dto::Group, Group>(arr, [](const nvr::dto::Group& d) {
    Group g{qs(d.id), qs(d.name), d.sort, {}};
    for (const std::string& m : d.members) g.members << qs(m);
    return g;
  });
}

LiveState liveStateFromJson(const json& camera) {
  if (!camera.is_object()) return {};
  return {str(camera, "camera_state"), str(camera, "recording_state"), false};
}

bool matches(const Camera& c, const QString& query) {
  const QString q = query.trimmed();
  if (q.isEmpty()) return true;
  return c.name.contains(q, Qt::CaseInsensitive) || c.host.contains(q, Qt::CaseInsensitive) ||
         c.model.contains(q, Qt::CaseInsensitive);
}

bool passes(const LiveState& s, Filter f) {
  switch (f) {
    case Filter::All: return true;
    case Filter::Offline: return statusOf(s) == Status::Offline;
    case Filter::NotRecording: return statusOf(s) == Status::NotRecording;
    case Filter::Event: return s.event;
  }
  return true;
}

Counts countStates(const std::vector<Camera>& cameras, const std::map<QString, LiveState>& states) {
  Counts n;
  for (const Camera& c : cameras) {
    auto it = states.find(c.id);
    const LiveState s = it != states.end() ? it->second : LiveState{};
    const Status st = statusOf(s);
    ++n.total;
    if (st == Status::Ok || st == Status::NotRecording || s.connection == QLatin1String("online")) ++n.connected;
    if (st == Status::Offline) ++n.offline;
    if (st == Status::NotRecording) ++n.not_recording;
    if (s.event) ++n.event;
  }
  return n;
}

std::vector<Row> buildRows(const BuildInput& in) {
  const std::map<QString, LiveState> no_states;
  const std::set<QString> no_collapsed;
  const auto& states = in.states ? *in.states : no_states;
  const auto& collapsed = in.collapsed ? *in.collapsed : no_collapsed;
  const bool filtering = !in.query.trimmed().isEmpty() || in.filter != Filter::All;

  auto stateOf = [&](const QString& id) {
    auto it = states.find(id);
    return it != states.end() ? it->second : LiveState{};
  };
  // 검색 · 필터에 맞는 카메라를 이름순으로
  std::vector<const Camera*> visible;
  if (in.cameras)
    for (const Camera& c : *in.cameras)
      if (matches(c, in.query) && passes(stateOf(c.id), in.filter)) visible.push_back(&c);
  std::stable_sort(visible.begin(), visible.end(), [](const Camera* a, const Camera* b) { return byName(a->name, b->name); });

  auto cameraRow = [&](const Camera& c, int depth) {
    const LiveState s = stateOf(c.id);
    Row r;
    r.depth = depth;
    r.key = c.id;
    r.label = c.name;
    r.status = statusOf(s);
    r.event = s.event;
    r.cameras = {c.id};
    // 태그는 가장 급한 것 하나 — 끊김 > 이벤트 > 녹화 안 됨 > PTZ
    if (r.status == Status::Offline) r.tag = QStringLiteral("끊김");
    else if (r.event) r.tag = QStringLiteral("⚑");
    else if (r.status == Status::NotRecording) r.tag = QStringLiteral("녹화 안 됨");
    else if (c.ptz) r.tag = QStringLiteral("PTZ");
    return r;
  };

  // out 에 폴더 행과 (펼쳐졌으면) 그 아래 행을 붙이고, 그 아래 보이는 카메라를 표시 순서로 돌려준다.
  // 필터 중에 보이는 카메라가 없으면 폴더째 뺀다.
  using Children = std::function<void(std::vector<Row>& sub, QStringList& cams)>;
  auto addFolder = [&](std::vector<Row>& out, const QString& key, const QString& label, int depth,
                       const Children& children) {
    std::vector<Row> sub;
    QStringList cams;
    children(sub, cams);
    if (filtering && cams.isEmpty()) return cams;
    Row f;
    f.folder = true;
    f.depth = depth;
    f.key = key;
    f.label = label;
    f.cameras = cams;
    f.expanded = !collapsed.count(key);
    if (!cams.isEmpty()) f.tag = QString::number(cams.size());
    out.push_back(f);
    if (f.expanded) out.insert(out.end(), sub.begin(), sub.end());
    return cams;
  };
  auto addCameras = [&](std::vector<Row>& sub, QStringList& cams, int depth, const std::function<bool(const Camera&)>& pick) {
    for (const Camera* c : visible)
      if (pick(*c)) {
        sub.push_back(cameraRow(*c, depth));
        cams << c->id;
      }
  };

  std::vector<Row> rows;
  switch (in.mode) {
    case Mode::All:
      for (const Camera* c : visible) rows.push_back(cameraRow(*c, 0));
      break;

    case Mode::Group: {
      std::vector<Group> groups = in.groups ? *in.groups : std::vector<Group>{};
      std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) {
        return a.sort != b.sort ? a.sort < b.sort : byName(a.name, b.name);
      });
      for (const Group& g : groups)
        addFolder(rows, QStringLiteral("g:") + g.id, g.name, 0, [&](std::vector<Row>& sub, QStringList& cams) {
          addCameras(sub, cams, 1, [&](const Camera& c) { return g.members.contains(c.id); });
        });
      break;
    }

    case Mode::Region: {
      std::vector<Region> regions = in.regions ? *in.regions : std::vector<Region>{};
      std::stable_sort(regions.begin(), regions.end(), [](const Region& a, const Region& b) {
        return a.sort != b.sort ? a.sort < b.sort : byName(a.name, b.name);
      });
      std::set<QString> known;
      for (const Region& r : regions) known.insert(r.id);
      // 지역 안에서는 그 지역 카메라가 먼저, 하위 지역이 뒤. 부모가 없거나 모르는 부모면 맨 위.
      // 순환이 있어도 멈추도록 이미 넣은 지역은 건너뛴다.
      std::set<QString> seen;
      std::function<QStringList(std::vector<Row>&, const Region&, int)> addRegion =
          [&](std::vector<Row>& out, const Region& reg, int depth) {
            seen.insert(reg.id);
            return addFolder(out, QStringLiteral("r:") + reg.id, reg.name, depth,
                             [&](std::vector<Row>& sub, QStringList& cams) {
                               addCameras(sub, cams, depth + 1, [&](const Camera& c) { return c.region_id == reg.id; });
                               for (const Region& child : regions)
                                 if (child.parent_id == reg.id && !seen.count(child.id))
                                   cams << addRegion(sub, child, depth + 1);
                             });
          };
      for (const Region& r : regions)
        if ((r.parent_id.isEmpty() || !known.count(r.parent_id)) && !seen.count(r.id)) addRegion(rows, r, 0);
      const auto loose = [&](const Camera& c) { return !known.count(c.region_id); };
      if (std::any_of(visible.begin(), visible.end(), [&](const Camera* c) { return loose(*c); }))
        addFolder(rows, QStringLiteral("r:"), QStringLiteral("지역 없음"), 0,
                  [&](std::vector<Row>& sub, QStringList& cams) { addCameras(sub, cams, 1, loose); });
      break;
    }
  }
  return rows;
}

}  // namespace nvr::client::screens::camera_tree
