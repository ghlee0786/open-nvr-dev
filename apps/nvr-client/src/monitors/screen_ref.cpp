#include "monitors/screen_ref.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <QGuiApplication>
#include <QScreen>

#include "common/json_util.h"

namespace nvr::client::monitors {
namespace {

using nlohmann::json;

std::string strOf(const json& o, const char* key) {
  auto it = o.find(key);
  return it != o.end() && it->is_string() ? it->get<std::string>() : std::string();
}

std::optional<int> intOf(const json& v) {
  if (!v.is_number()) return std::nullopt;
  const double d = v.get<double>();
  if (!std::isfinite(d)) return std::nullopt;
  return static_cast<int>(std::clamp(d, -1e9, 1e9));
}

// [x,y,w,h] — 숫자 4개가 아니면 nullopt
std::optional<QRect> rectOf(const json& v) {
  if (!v.is_array() || v.size() != 4) return std::nullopt;
  int n[4];
  for (int i = 0; i < 4; ++i) {
    auto x = intOf(v[i]);
    if (!x) return std::nullopt;
    n[i] = *x;
  }
  return QRect(n[0], n[1], n[2], n[3]);
}

json rectJson(const QRect& r) { return json::array({r.x(), r.y(), r.width(), r.height()}); }

json unknownKeys(const json& o, std::initializer_list<const char*> known) {
  json out = json::object();
  for (auto it = o.begin(); it != o.end(); ++it)
    if (std::none_of(known.begin(), known.end(), [&](const char* k) { return it.key() == k; }))
      out[it.key()] = it.value();
  return out;
}

int64_t centerDistance2(const QRect& a, const QRect& b) {
  const int64_t dx = a.center().x() - b.center().x(), dy = a.center().y() - b.center().y();
  return dx * dx + dy * dy;
}

// 같은 serial · name 인 후보가 여럿일 때: 목록 위치가 같은 것 → geometry 중심이 가까운 것
int pickAmong(const std::vector<int>& cand, const ScreenRef& want, const std::vector<ScreenRef>& screens) {
  if (cand.size() == 1) return cand.front();
  if (std::find(cand.begin(), cand.end(), want.index) != cand.end()) return want.index;
  return *std::min_element(cand.begin(), cand.end(), [&](int a, int b) {
    return centerDistance2(screens[a].geometry, want.geometry) < centerDistance2(screens[b].geometry, want.geometry);
  });
}

}  // namespace

ScreenRef describe(QScreen* screen) {
  ScreenRef s;
  if (!screen) return s;
  s.serial = ss(screen->serialNumber());
  s.name = ss(screen->name());
  s.index = static_cast<int>(QGuiApplication::screens().indexOf(screen));
  s.geometry = screen->geometry();
  return s;
}

ScreenResolution resolveScreen(const ScreenRef& want, const std::vector<ScreenRef>& screens, int primary) {
  const int n = static_cast<int>(screens.size());
  auto matching = [&](auto field) {
    std::vector<int> out;
    if ((want.*field).empty()) return out;
    for (int i = 0; i < n; ++i)
      if (screens[i].*field == want.*field) out.push_back(i);
    return out;
  };
  if (auto c = matching(&ScreenRef::serial); !c.empty()) return {pickAmong(c, want, screens), ScreenMatch::Serial};
  if (auto c = matching(&ScreenRef::name); !c.empty()) return {pickAmong(c, want, screens), ScreenMatch::Name};
  if (!want.geometry.isEmpty())
    for (int i = 0; i < n; ++i)
      if (screens[i].geometry == want.geometry) return {i, ScreenMatch::Geometry};
  if (n == 0) return {};
  return {primary >= 0 && primary < n ? primary : 0, ScreenMatch::Primary};
}

std::optional<int> findAssignedScreen(const ScreenRef& want, const std::vector<ScreenRef>& screens) {
  std::vector<ScreenRef> cand;
  std::vector<int> at;
  for (size_t i = 0; i < screens.size(); ++i) {
    if (!want.serial.empty() && !screens[i].serial.empty() && want.serial != screens[i].serial) continue;
    cand.push_back(screens[i]);
    at.push_back(static_cast<int>(i));
  }
  const ScreenResolution r = resolveScreen(want, cand, 0);
  if (r.match == ScreenMatch::Primary || r.index < 0) return std::nullopt;
  return at[static_cast<size_t>(r.index)];
}

json toJson(const ScreenRef& s) {
  json j = s.extra.is_object() ? s.extra : json::object();
  if (!s.serial.empty()) j["serial"] = s.serial;
  if (!s.name.empty()) j["name"] = s.name;
  if (s.index >= 0) j["index"] = s.index;
  if (!s.geometry.isNull()) j["geometry"] = rectJson(s.geometry);
  return j;
}

ScreenRef screenRefFromJson(const json& j) {
  ScreenRef s;
  if (!j.is_object()) return s;
  s.serial = strOf(j, "serial");
  s.name = strOf(j, "name");
  if (auto it = j.find("index"); it != j.end()) s.index = intOf(*it).value_or(-1);
  if (auto it = j.find("geometry"); it != j.end()) s.geometry = rectOf(*it).value_or(QRect());
  s.extra = unknownKeys(j, {"serial", "name", "index", "geometry"});
  return s;
}

json toJson(const WindowSpec& w) {
  json j = w.extra.is_object() ? w.extra : json::object();
  j["id"] = w.id;
  j["kind"] = w.kind;
  if (!w.tab.empty()) j["tab"] = w.tab;
  j["screen"] = toJson(w.screen);
  j["fullscreen"] = w.fullscreen;
  if (w.rect) j["rect"] = rectJson(*w.rect);
  return j;
}

WindowSpec windowSpecFromJson(const json& j) {
  WindowSpec w;
  if (!j.is_object()) return w;
  w.id = strOf(j, "id");
  if (std::string k = strOf(j, "kind"); !k.empty()) w.kind = k;
  w.tab = strOf(j, "tab");
  if (auto it = j.find("screen"); it != j.end()) w.screen = screenRefFromJson(*it);
  if (auto it = j.find("fullscreen"); it != j.end() && it->is_boolean()) w.fullscreen = it->get<bool>();
  if (auto it = j.find("rect"); it != j.end()) w.rect = rectOf(*it);
  w.extra = unknownKeys(j, {"id", "kind", "tab", "screen", "fullscreen", "rect"});
  return w;
}

}  // namespace nvr::client::monitors
