#include "screens/emap/emap_logic.h"

#include <algorithm>

#include "common/json_util.h"
#include "screens/live/event_panel.h"

namespace nvr::client::screens::emap {

using nlohmann::json;

namespace {

QString jstr(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}

std::optional<double> jnum(const json& j, const char* key) {
  auto it = j.find(key);
  if (it == j.end() || !it->is_number()) return std::nullopt;
  return it->get<double>();
}

const json& items(const json& j) {
  static const json empty = json::array();
  if (j.is_array()) return j;
  if (j.is_object())
    if (auto it = j.find("items"); it != j.end() && it->is_array()) return *it;
  // GET /events 는 {events, next_cursor}(playback/routes.cpp)
  if (j.is_object())
    if (auto it = j.find("events"); it != j.end() && it->is_array()) return *it;
  return empty;
}

}  // namespace

QStringList mapsEndpoints() {
  return {QStringLiteral("GET /api/v1/maps"), QStringLiteral("GET /api/v1/maps/{id}/image"),
          QStringLiteral("PUT /api/v1/maps/{id}"), QStringLiteral("PUT /api/v1/maps/{id}/image")};
}

QList<MapCamera> mapCamerasFromJson(const json& j) {
  QList<MapCamera> out;
  for (const json& c : items(j)) {
    if (!c.is_object()) continue;
    MapCamera m;
    m.id = jstr(c, "id");
    if (m.id.isEmpty()) continue;
    m.name = jstr(c, "name");
    if (m.name.isEmpty()) m.name = m.id;
    m.region = jstr(c, "region_id");
    m.description = jstr(c, "description").simplified();
    m.map = jstr(c, "map_id");
    const auto x = jnum(c, "map_x"), y = jnum(c, "map_y");
    if (!m.map.isEmpty() && x && y) m.pos = QPointF(std::clamp(*x, 0.0, 1.0), std::clamp(*y, 0.0, 1.0));
    out << m;
  }
  return out;
}

QMap<QString, Plan> plansFromJson(const json& j) {
  QMap<QString, Plan> out;
  for (const json& m : items(j)) {
    if (!m.is_object()) continue;
    Plan p;
    p.id = jstr(m, "id");
    if (p.id.isEmpty()) p.id = jstr(m, "region_id");
    if (p.id.isEmpty()) continue;
    if (auto it = m.find("image"); it != m.end() && it->is_object()) {
      p.has_image = true;
      p.image_type = jstr(*it, "content_type");
    }
    if (auto it = m.find("cameras"); it != m.end() && it->is_array())
      for (const json& c : *it) {
        const QString cam = jstr(c, "camera");
        if (cam.isEmpty()) continue;
        Cone cone;
        cone.dir_deg = jnum(c, "dir_deg").value_or(cone.dir_deg);
        cone.fov_deg = std::clamp(jnum(c, "fov_deg").value_or(cone.fov_deg), 1.0, 360.0);
        cone.range = std::clamp(jnum(c, "range").value_or(cone.range), 0.01, 1.0);
        p.cones.insert(cam, cone);
      }
    if (auto it = m.find("hotspots"); it != m.end() && it->is_array())
      for (const json& h : *it) {
        Hotspot s;
        s.region = jstr(h, "region_id");
        s.rect = QRectF(jnum(h, "x").value_or(0), jnum(h, "y").value_or(0), jnum(h, "w").value_or(0),
                        jnum(h, "h").value_or(0));
        if (!s.region.isEmpty() && s.rect.isValid()) p.hotspots << s;
      }
    out.insert(p.id, p);
  }
  return out;
}

json coneToJson(const QString& camera, const Cone& c) {
  return {{"camera", ss(camera)}, {"dir_deg", c.dir_deg}, {"fov_deg", c.fov_deg}, {"range", c.range}};
}

QString statusId(Status s) {
  switch (s) {
    case Status::Event: return QStringLiteral("event");
    case Status::Offline: return QStringLiteral("offline");
    case Status::Alarm: return QStringLiteral("alarm");
    case Status::Ok: break;
  }
  return QStringLiteral("ok");
}

QString statusName(Status s) {
  switch (s) {
    case Status::Event: return QStringLiteral("이벤트");
    case Status::Offline: return QStringLiteral("끊김");
    case Status::Alarm: return QStringLiteral("알람");
    case Status::Ok: break;
  }
  return QStringLiteral("정상");
}

QString statusIconName(Status s) {
  switch (s) {
    case Status::Event: return QStringLiteral("flag-fill");
    case Status::Offline: return QStringLiteral("x-circle-fill");
    case Status::Alarm: return QStringLiteral("diamond-fill");
    case Status::Ok: break;
  }
  return QStringLiteral("record-fill");
}

// ---------------------------------------------------------------- 상태

void StatusBook::setEvents(const json& j) {
  events_.clear();
  for (const json& ev : items(j)) addEvent(ev);
}

void StatusBook::addEvent(const json& j) {
  // 행 해석(알람 연결 data.alarm_id 포함)은 라이브 이벤트 패널과 같은 규칙을 쓴다
  const auto ev = live::liveEventFromJson(j);
  if (ev) events_.insert(ev->id, Ev{ev->camera, ev->type, ev->alarm, ev->at_us, ev->acked});
}

void StatusBook::setAlarms(const json& j) {
  alarm_cameras_.clear();
  for (const json& a : items(j)) applyAlarm(a);
}

void StatusBook::applyAlarm(const json& a) {
  if (!a.is_object()) return;
  const QString id = jstr(a, "id");
  if (id.isEmpty()) return;
  const QString state = jstr(a, "state");
  // 처리(해결 · 오경보 · 상향)되면 지도 강조를 끈다 — open · claimed 만 남긴다
  if (!state.isEmpty() && state != QLatin1String("open") && state != QLatin1String("claimed")) {
    alarm_cameras_.remove(id);
    for (Ev& ev : events_)
      if (ev.alarm == id) ev.acked = true;
    return;
  }
  QString camera = jstr(a, "camera_id");
  if (camera.isEmpty()) camera = jstr(a, "camera");
  if (camera.isEmpty())
    if (auto it = events_.find(jstr(a, "event_id")); it != events_.end()) camera = it->camera;
  if (!camera.isEmpty()) alarm_cameras_.insert(id, camera);
}

void StatusBook::applyCameraState(const json& d) {
  if (!d.is_object()) return;
  const QString camera = jstr(d, "camera");
  if (!camera.isEmpty()) setConnState(camera, jstr(d, "state"));
}

void StatusBook::setConnState(const QString& camera, const QString& state) {
  // PRD R12.4: online · offline · auth_failed · unsupported — online 이 아니면 끊김으로 보인다
  if (state.isEmpty() || state == QLatin1String("online"))
    offline_.remove(camera);
  else
    offline_.insert(camera);
}

const StatusBook::Ev* StatusBook::latest(const QString& camera, qint64 now_us) const {
  const Ev* best = nullptr;
  for (const Ev& ev : events_) {
    if (ev.camera != camera || ev.acked || ev.at_us < now_us - kEventHoldUs) continue;
    if (!best || ev.at_us > best->at_us) best = &ev;
  }
  return best;
}

Status StatusBook::status(const QString& camera, qint64 now_us) const {
  for (const QString& c : alarm_cameras_)
    if (c == camera) return Status::Alarm;
  const Ev* ev = latest(camera, now_us);
  if (ev && !ev->alarm.isEmpty()) return Status::Alarm;
  if (offline_.contains(camera)) return Status::Offline;
  return ev ? Status::Event : Status::Ok;
}

QString StatusBook::eventType(const QString& camera, qint64 now_us) const {
  const Ev* ev = latest(camera, now_us);
  return ev ? ev->type : QString();
}

qint64 StatusBook::eventAt(const QString& camera, qint64 now_us) const {
  const Ev* ev = latest(camera, now_us);
  return ev ? ev->at_us : 0;
}

// ---------------------------------------------------------------- 계층

MapSummary summarize(const RegionIndex& index, const QList<MapCamera>& cameras, const StatusBook& book,
                     const QString& region, qint64 now_us) {
  MapSummary s;
  const QStringList tree = index.subtree(region);
  for (const MapCamera& c : cameras) {
    if (!tree.contains(c.region) && !(c.pos && tree.contains(c.map))) continue;
    ++s.cameras;
    if (book.status(c.id, now_us) == Status::Event || book.status(c.id, now_us) == Status::Alarm) ++s.events;
  }
  return s;
}

QList<MapCamera> camerasOf(const QList<MapCamera>& cameras, const QString& map) {
  QList<MapCamera> out;
  for (const MapCamera& c : cameras)
    if ((c.pos && c.map == map) || (c.region == map && !(c.pos && c.map != map))) out << c;
  std::stable_sort(out.begin(), out.end(), [&](const MapCamera& a, const MapCamera& b) {
    const bool pa = a.pos && a.map == map, pb = b.pos && b.map == map;
    if (pa != pb) return pa;
    return a.name.localeAwareCompare(b.name) < 0;
  });
  return out;
}

QStringList siblingMaps(const RegionIndex& index, const QString& map) {
  const Region* r = index.find(map);
  if (!r) return index.children(QString());
  const QString parent = r->parent.isEmpty() || !index.find(r->parent) ? QString() : r->parent;
  QStringList out;
  if (!parent.isEmpty()) {
    out << parent << index.children(parent);
    return out;
  }
  // 최상위(캔버스 캠퍼스 보기): 최상위 지도들 + 자기 하위 — 캠퍼스에서도 층 단추가 보인다(캔버스 캠퍼스 · 1층 · 2층 · B1)
  out << index.children(QString());
  for (const QString& child : index.children(map))
    if (!out.contains(child)) out << child;
  return out;
}

QString shortEventName(const QString& name) {
  static const QString suffix = QStringLiteral(" 감지");
  return name.endsWith(suffix) && name.size() > suffix.size() ? name.left(name.size() - suffix.size()) : name;
}

QList<Hotspot> autoHotspots(const QStringList& children, bool full) {
  QList<Hotspot> out;
  const int n = int(children.size());
  if (n == 0) return out;
  if (!full) {
    // 위쪽 절반 안에 상자를 두어 아래에는 놓인 카메라 아이콘이 보이게 한다
    const int cols = std::min(n, 3), rows = (n + cols - 1) / cols;
    const double gap = 0.04, w = (1.0 - gap * (cols + 1)) / cols, h = std::min(0.3, (0.6 - gap * (rows + 1)) / rows);
    for (int i = 0; i < n; ++i)
      out << Hotspot{children[i], QRectF(gap + (i % cols) * (w + gap), gap + (i / cols) * (h + gap), w, h)};
    return out;
  }
  // 판 전체(캔버스 캠퍼스 보기: 위 줄 2개 · 아래 줄 넓은 1개) — 마지막 줄은 남은 상자가 줄을 채운다
  const int cols = n == 1 ? 1 : n <= 4 ? 2 : 3, rows = (n + cols - 1) / cols;
  const double gap = 0.08, h = (1.0 - gap * (rows + 1)) / rows;
  for (int i = 0; i < n; ++i) {
    const int row = i / cols, in_row = std::min(cols, n - row * cols), col = i % cols;
    const double w = (1.0 - gap * (in_row + 1)) / in_row;
    out << Hotspot{children[i], QRectF(gap + col * (w + gap), gap + row * (h + gap), w, h)};
  }
  return out;
}

// ---------------------------------------------------------------- 저장

QList<Op> saveOps(const QString& map, const Draft& draft, const Plan* plan) {
  QList<Op> ops;
  const QString base = QStringLiteral("/api/v1/maps/") + map;
  if (!draft.image.isEmpty())
    ops << Op{"PUT", base + QStringLiteral("/image"),
              {{"content_type", ss(draft.image_type)}, {"data_base64", draft.image.toBase64().toStdString()}}};
  for (auto it = draft.moved.cbegin(); it != draft.moved.cend(); ++it)
    ops << Op{"PUT", QStringLiteral("/api/v1/cameras/") + it.key(),
              {{"map_id", ss(map)}, {"map_x", it.value().x()}, {"map_y", it.value().y()}}};
  if (!draft.cones.isEmpty() || !draft.hotspots.isEmpty()) {
    QMap<QString, Cone> cones = plan ? plan->cones : QMap<QString, Cone>();
    for (auto it = draft.cones.cbegin(); it != draft.cones.cend(); ++it) cones.insert(it.key(), it.value());
    json cams = json::array(), spots = json::array();
    for (auto it = cones.cbegin(); it != cones.cend(); ++it) cams.push_back(coneToJson(it.key(), it.value()));
    for (const Hotspot& h : mergedHotspots(plan, draft))
      spots.push_back({{"region_id", ss(h.region)}, {"x", h.rect.x()}, {"y", h.rect.y()}, {"w", h.rect.width()},
                       {"h", h.rect.height()}});
    ops << Op{"PUT", base, {{"cameras", cams}, {"hotspots", spots}}};
  }
  return ops;
}

QList<Hotspot> mergedHotspots(const Plan* plan, const Draft& draft) {
  QList<Hotspot> out;
  if (plan)
    for (const Hotspot& h : plan->hotspots)
      if (!draft.hotspots.contains(h.region)) out << h;
  for (auto it = draft.hotspots.cbegin(); it != draft.hotspots.cend(); ++it) out << Hotspot{it.key(), it.value()};
  return out;
}

QString planType(const QString& file_name, const QByteArray& head) {
  if (head.startsWith("\x89PNG\r\n\x1a\n")) return QStringLiteral("image/png");
  const QString lower = file_name.toLower();
  if (lower.endsWith(QLatin1String(".svg")) && head.contains("<svg")) return QStringLiteral("image/svg+xml");
  return {};
}

QString megabytes(qint64 bytes) { return QStringLiteral("%1 MB").arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 1); }

}  // namespace nvr::client::screens::emap
