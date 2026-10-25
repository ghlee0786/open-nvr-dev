#include "screens/multimonitor/arrange_logic.h"

#include <algorithm>

namespace nvr::client::screens::multimonitor {

using monitors::ScreenMatch;
using monitors::ScreenRef;

namespace {

// 기억만 하는 화면끼리 같은가 — 목록 위치 · 모르는 키는 PC 마다 달라 보지 않는다
bool sameMonitor(const ScreenRef& a, const ScreenRef& b) {
  return a.serial == b.serial && a.name == b.name && a.geometry == b.geometry;
}

}  // namespace

bool isEmptyRef(const ScreenRef& ref) { return ref.serial.empty() && ref.name.empty() && ref.geometry.isNull(); }

std::vector<MonitorItem> monitorItems(const std::vector<ScreenRef>& now, int primary,
                                      const std::vector<monitors::WindowState>& windows, const std::vector<ScreenRef>& extra) {
  std::vector<MonitorItem> out;
  for (size_t i = 0; i < now.size(); ++i) {
    MonitorItem m;
    m.number = static_cast<int>(out.size()) + 1;
    m.ref = now[i];
    m.screen = static_cast<int>(i);
    m.primary = m.screen == primary;
    out.push_back(m);
  }
  const auto addRemembered = [&](const ScreenRef& want) {
    if (isEmptyRef(want) || (!now.empty() && monitors::resolveScreen(want, now, primary).match != ScreenMatch::Primary))
      return;
    if (std::any_of(out.begin(), out.end(), [&](const MonitorItem& m) { return !m.connected() && sameMonitor(m.ref, want); }))
      return;
    MonitorItem m;
    m.number = static_cast<int>(out.size()) + 1;
    m.ref = want;
    out.push_back(m);
  };
  for (const monitors::WindowState& w : windows) addRemembered(w.spec.screen);
  for (const ScreenRef& r : extra) addRemembered(r);
  return out;
}

int monitorNumber(const ScreenRef& want, const std::vector<ScreenRef>& now, int primary, const std::vector<MonitorItem>& items) {
  if (isEmptyRef(want)) return 0;
  if (!now.empty()) {
    const monitors::ScreenResolution r = monitors::resolveScreen(want, now, primary);
    if (r.match != ScreenMatch::Primary)
      for (const MonitorItem& m : items)
        if (m.screen == r.index) return m.number;
  }
  for (const MonitorItem& m : items)
    if (!m.connected() && sameMonitor(m.ref, want)) return m.number;
  return 0;
}

int rememberedNumber(const monitors::WindowSpec& spec, const std::vector<ScreenRef>& now, int primary,
                     const std::vector<MonitorItem>& items) {
  return monitorNumber(spec.screen, now, primary, items);
}

ScreenRef portableRef(const ScreenRef& ref) {
  ScreenRef out;
  out.serial = ref.serial;
  out.name = ref.name;
  out.geometry = ref.geometry;
  return out;
}

QString resolutionText(const MonitorItem& item) {
  const QRect& g = item.ref.geometry;
  if (g.isNull()) return item.connected() ? QString() : QStringLiteral("마지막 위치 모름");
  const QString size = QStringLiteral("%1×%2").arg(g.width()).arg(g.height());
  const QString at = QStringLiteral("(%1,%2)").arg(g.x()).arg(g.y());
  return item.connected() ? size + QStringLiteral(" @ ") + at : size + QStringLiteral(" · 마지막 위치 ") + at;
}

QString modeText(bool fullscreen) { return fullscreen ? QStringLiteral("전체 화면") : QStringLiteral("창 모드"); }

ResultText resultText(const monitors::WindowState& w, const std::vector<ScreenRef>& now, int primary) {
  if (w.displaced) return {QStringLiteral("⚠ 못 찾음 → 주 모니터 · 창 모드"), false};
  if (isEmptyRef(w.spec.screen)) return {QStringLiteral("✓ 기억 지움 · 다음 실행부터 주 모니터"), true};
  if (!w.restored) return {QStringLiteral("✓ 이번 실행에 분리"), true};
  // 연 뒤 사용자가 옮겼을 수 있어 지금 기억으로 다시 맞춰 본다
  switch (now.empty() ? ScreenMatch::Primary : monitors::resolveScreen(w.spec.screen, now, primary).match) {
    case ScreenMatch::Serial: return {QStringLiteral("✓ 시리얼 일치"), true};
    case ScreenMatch::Name: return {QStringLiteral("✓ 이름 일치"), true};
    case ScreenMatch::Geometry: return {QStringLiteral("✓ 좌표 일치"), true};
    case ScreenMatch::Primary: break;
  }
  return {QStringLiteral("⚠ 못 찾음 → 주 모니터 · 창 모드"), false};
}

ResultText mainResultText(const std::optional<ScreenRef>& remembered, bool forgot, const std::vector<ScreenRef>& now,
                          int primary, int current) {
  if (forgot) return {QStringLiteral("✓ 기억 지움 · 다음 실행부터 주 모니터"), true};
  if (!remembered || isEmptyRef(*remembered)) return {QStringLiteral("✓ 처음 실행 · 끝낼 때 기억"), true};
  const monitors::ScreenResolution r =
      now.empty() ? monitors::ScreenResolution{} : monitors::resolveScreen(*remembered, now, primary);
  if (now.empty() || r.match == ScreenMatch::Primary) return {QStringLiteral("⚠ 기억한 모니터 없음"), false};
  if (r.index != current) return {QStringLiteral("⚠ 다른 모니터에 열림"), false};
  switch (r.match) {
    case ScreenMatch::Serial: return {QStringLiteral("✓ 시리얼 일치"), true};
    case ScreenMatch::Name: return {QStringLiteral("✓ 이름 일치"), true};
    default: return {QStringLiteral("✓ 좌표 일치"), true};
  }
}

bool sameArrangement(const nlohmann::json& a, const nlohmann::json& b) {
  if (!a.is_array() || !b.is_array() || a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    const monitors::WindowSpec x = monitors::windowSpecFromJson(a[i]), y = monitors::windowSpecFromJson(b[i]);
    if (x.id != y.id || x.tab != y.tab || x.fullscreen != y.fullscreen) return false;
    const ScreenRef p = portableRef(x.screen), q = portableRef(y.screen);
    if (p.serial != q.serial || p.name != q.name || p.geometry != q.geometry) return false;
  }
  return true;
}

}  // namespace nvr::client::screens::multimonitor
