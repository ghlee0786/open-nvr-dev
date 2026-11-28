#include "screens/camera_tree/tree_model.h"

#include <algorithm>
#include <functional>

#include "common/json_util.h"
#include "nvrcore/dto.h"

namespace nvr::client::screens::camera_tree {

using nlohmann::json;

namespace {

// 서버 PTZ 판정(onvif/ptz.cpp supported)과 같게 — PTZ 서비스 주소가 있고 조사가 노드를 찾았다(capabilities.ptz.supported).
// 조사는 모든 카메라에 capabilities.ptz 를 넣는다(없으면 {"supported":false}) — 키만으로는 PTZ 가 아니다.
bool ptzSupported(const nvr::dto::Camera& d) {
  const bool service = d.services.is_object() && d.services.contains("ptz") && d.services["ptz"].is_string() &&
                       !d.services["ptz"].get<std::string>().empty();
  const json caps = d.capabilities.is_object() ? d.capabilities.value("ptz", json()) : json();
  return service && caps.is_object() && caps.contains("supported") && caps["supported"].is_boolean() &&
         caps["supported"].get<bool>();
}

// dto 의 from_json 이 형이 틀린 항목에 던지면 그 항목만 버린다.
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

QString channelState(const json& diag, const char* channel) {
  if (!diag.is_object()) return {};
  auto ch = diag.find("channels");
  if (ch == diag.end() || !ch->is_object()) return {};
  auto c = ch->find(channel);
  if (c == ch->end() || !c->is_object()) return {};
  auto st = c->find("state");
  return st != c->end() && st->is_string() ? qs(st->get<std::string>()) : QString();
}

// 급한 순서(작을수록 급함) — 폴더 상태는 그 아래 카메라 중 가장 급한 것
int urgency(Status s) {
  switch (s) {
    case Status::Alarm: return 0;
    case Status::Offline: return 1;
    case Status::Online: return 2;
    case Status::Recording: return 3;
    case Status::Unknown: return 4;
    case Status::NoPermission: return 5;
  }
  return 6;
}

}  // namespace

bool isOnline(const LiveState& s) {
  return s.connection == QLatin1String("online") || s.recording == QLatin1String("recording");
}

Status statusOf(const Camera& c, const LiveState& s) {
  if (!(c.perms & nvr::perm::LIVE)) return Status::NoPermission;
  if (s.alarm) return Status::Alarm;
  if (s.connection == QLatin1String("offline")) return Status::Offline;
  if (s.recording == QLatin1String("recording")) return Status::Recording;
  if (s.connection == QLatin1String("online")) return Status::Online;
  return Status::Unknown;
}

std::vector<Camera> camerasFromJson(const json& arr) {
  return fromArray<nvr::dto::Camera, Camera>(arr, [](const nvr::dto::Camera& d) {
    Camera c{qs(d.id), qs(d.name), qs(d.host), qs(d.model), qs(d.region_id), d.effective_perms,
             ptzSupported(d)};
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

LiveState liveStateFromDiagnostics(const json& diag) {
  const QString rec = channelState(diag, "record"), live = channelState(diag, "live");
  const auto streaming = QLatin1String("streaming"), backoff = QLatin1String("backoff");
  LiveState s;
  if (rec == streaming || live == streaming) s.connection = QStringLiteral("online");
  else if (rec == backoff || live == backoff) s.connection = QStringLiteral("offline");
  if (rec == streaming) s.recording = QStringLiteral("recording");
  else if (!s.connection.isEmpty()) s.recording = QStringLiteral("not_recording");
  return s;
}

QStringList regionPath(const std::vector<Region>& regions, const QString& id) {
  QStringList names;
  std::set<QString> seen;
  QString cur = id;
  while (!cur.isEmpty() && !seen.count(cur)) {
    seen.insert(cur);
    auto it = std::find_if(regions.begin(), regions.end(), [&](const Region& r) { return r.id == cur; });
    if (it == regions.end()) break;
    names.prepend(it->name);
    cur = it->parent_id;
  }
  return names;
}

QString joinPath(const QStringList& names) { return names.join(QStringLiteral(" › ")); }

bool matches(const Camera& c, const QString& path, const QString& query) {
  const QString q = query.trimmed();
  if (q.isEmpty()) return true;
  for (const QString* s : {&c.name, &c.host, &c.model, &path})
    if (s->contains(q, Qt::CaseInsensitive)) return true;
  return false;
}

bool passes(const Camera& c, const LiveState& s, Filter f) {
  const bool viewable = c.perms & nvr::perm::LIVE;
  switch (f) {
    case Filter::All: return true;
    case Filter::Online: return viewable && isOnline(s);
    case Filter::Offline: return viewable && s.connection == QLatin1String("offline");
    case Filter::Recording: return viewable && s.recording == QLatin1String("recording");
    case Filter::Alarm: return viewable && s.alarm;
    case Filter::NoPermission: return !viewable;
    // 연결됐지만 녹화 안 됨(캔버스 ○) — 녹화가 돌면 연결은 된 것이라 connection 만 online 인 경우
    case Filter::NotRecording:
      return viewable && s.connection == QLatin1String("online") && s.recording != QLatin1String("recording");
  }
  return true;
}

Counts countStates(const std::vector<Camera>& cameras, const std::map<QString, LiveState>& states) {
  Counts n;
  for (const Camera& c : cameras) {
    auto it = states.find(c.id);
    const LiveState s = it != states.end() ? it->second : LiveState{};
    ++n.total;
    n.online += passes(c, s, Filter::Online);
    n.offline += passes(c, s, Filter::Offline);
    n.recording += passes(c, s, Filter::Recording);
    n.alarm += passes(c, s, Filter::Alarm);
    n.no_permission += passes(c, s, Filter::NoPermission);
    n.not_recording += passes(c, s, Filter::NotRecording);
  }
  return n;
}

std::vector<Row> buildRows(const BuildInput& in) {
  const std::map<QString, LiveState> no_states;
  const std::set<QString> no_collapsed;
  const std::vector<Region> no_regions;
  const std::vector<Group> no_groups;
  const auto& states = in.states ? *in.states : no_states;
  const auto& collapsed = in.collapsed ? *in.collapsed : no_collapsed;
  const auto& all_regions = in.regions ? *in.regions : no_regions;
  const auto& all_groups = in.groups ? *in.groups : no_groups;
  const bool filtering = !in.query.trimmed().isEmpty() || in.filter != Filter::All;

  auto stateOf = [&](const QString& id) {
    auto it = states.find(id);
    return it != states.end() ? it->second : LiveState{};
  };
  // 카메라마다 검색에 쓰는 경로 글자 = 지역 경로 + 속한 그룹 이름(어느 모드에서도 같은 카메라가 찾아지게)
  std::map<QString, QString> region_path, search_path;
  if (in.cameras)
    for (const Camera& c : *in.cameras) {
      QStringList words{joinPath(regionPath(all_regions, c.region_id))};
      region_path[c.id] = words.first();
      for (const Group& g : all_groups)
        if (g.members.contains(c.id)) words << g.name;
      search_path[c.id] = words.join(QLatin1Char(' '));
    }
  // 검색 · 필터에 맞는 카메라를 이름순으로(그룹 모드의 그룹 안만 그룹 순서)
  std::vector<const Camera*> visible;
  if (in.cameras)
    for (const Camera& c : *in.cameras)
      if (matches(c, search_path[c.id], in.query) && passes(c, stateOf(c.id), in.filter)) visible.push_back(&c);
  std::stable_sort(visible.begin(), visible.end(), [](const Camera* a, const Camera* b) { return byName(a->name, b->name); });

  auto cameraRow = [&](const Camera& c, int depth) {
    const LiveState s = stateOf(c.id);
    Row r;
    r.depth = depth;
    r.key = c.id;
    r.label = c.name;
    r.path = region_path[c.id];
    r.status = statusOf(c, s);
    r.cameras = {c.id};
    r.count = 1;
    switch (r.status) {
      case Status::Alarm: r.tag = QStringLiteral("이벤트"); break;  // 행에는 ⚑(flag-fill) 아이콘으로 그린다
      case Status::Offline: r.tag = QStringLiteral("끊김"); break;
      case Status::Online: r.tag = QStringLiteral("녹화 안 됨"); break;
      case Status::NoPermission: r.tag = QStringLiteral("권한 없음"); break;
      default: r.tag = c.ptz ? QStringLiteral("PTZ") : QString();
    }
    return r;
  };

  // out 에 폴더 행과 (펼쳐졌으면) 그 아래 행을 붙이고, 그 아래 보이는 카메라를 표시 순서로 돌려준다.
  // 필터 중에 보이는 카메라가 없으면 폴더째 뺀다.
  using Children = std::function<void(std::vector<Row>& sub, QStringList& cams)>;
  auto addFolder = [&](std::vector<Row>& out, const QString& key, const QString& label, const QString& path, int depth,
                       const Children& children) {
    std::vector<Row> sub;
    QStringList cams;
    children(sub, cams);
    if (filtering && cams.isEmpty()) return cams;
    cams.removeDuplicates();
    Row f;
    f.folder = true;
    f.depth = depth;
    f.key = key;
    f.label = label;
    f.path = path;
    f.cameras = cams;
    f.count = static_cast<int>(cams.size());
    f.expanded = !collapsed.count(key);
    // 폴더 상태 = 그 아래 카메라 중 가장 급한 것(카메라가 없으면 모름)
    for (const QString& id : cams) {
      auto it = std::find_if(in.cameras->begin(), in.cameras->end(), [&](const Camera& c) { return c.id == id; });
      const Status s = statusOf(*it, stateOf(id));
      if (id == cams.first() || urgency(s) < urgency(f.status)) f.status = s;
    }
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
      std::vector<Group> groups = all_groups;
      std::stable_sort(groups.begin(), groups.end(), [](const Group& a, const Group& b) {
        return a.sort != b.sort ? a.sort < b.sort : byName(a.name, b.name);
      });
      // 그룹 안은 그룹이 정한 순서(members) 그대로 — 캔버스 Group1 = 정문 PTZ-01 · BulletCam1 · 별관 BulletCam5
      for (const Group& g : groups)
        addFolder(rows, QStringLiteral("g:") + g.id, g.name, g.name, 0, [&](std::vector<Row>& sub, QStringList& cams) {
          std::set<QString> placed;
          for (const QString& id : g.members) {
            if (!placed.insert(id).second) continue;
            auto it = std::find_if(visible.begin(), visible.end(), [&](const Camera* c) { return c->id == id; });
            if (it == visible.end()) continue;
            sub.push_back(cameraRow(**it, 1));
            cams << id;
          }
        });
      // 어느 그룹에도 없는 카메라는 그룹 보기에 넣지 않는다(캔버스 그룹 보기 = 그룹 폴더만) — 지역 · 전체 보기에서 찾는다.
      // locate() 는 그 모드에 없으면 전체 보기로 간다.
      break;
    }

    case Mode::Region: {
      std::vector<Region> regions = all_regions;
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
            return addFolder(out, QStringLiteral("r:") + reg.id, reg.name, joinPath(regionPath(all_regions, reg.id)), depth,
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
        addFolder(rows, QStringLiteral("r:"), QStringLiteral("지역 없음"), {}, 0,
                  [&](std::vector<Row>& sub, QStringList& cams) { addCameras(sub, cams, 1, loose); });
      break;
    }
  }
  return rows;
}

std::optional<QStringList> folderPathOf(const BuildInput& in, const QString& camera) {
  // 접힘 · 검색 · 필터 없이 모두 펼친 행에서 그 카메라의 첫 자리를 찾아 위로 올라가며 폴더를 모은다
  BuildInput open = in;
  open.query.clear();
  open.filter = Filter::All;
  open.collapsed = nullptr;
  const std::vector<Row> rows = buildRows(open);
  auto it = std::find_if(rows.begin(), rows.end(), [&](const Row& r) { return !r.folder && r.key == camera; });
  if (it == rows.end()) return std::nullopt;
  QStringList keys;
  int depth = it->depth;
  for (auto p = std::make_reverse_iterator(it); p != rows.rend() && depth > 0; ++p)
    if (p->folder && p->depth < depth) {
      keys.prepend(p->key);
      depth = p->depth;
    }
  return keys;
}

}  // namespace nvr::client::screens::camera_tree
