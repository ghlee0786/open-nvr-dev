#include "sysmon/server_health.h"

#include <optional>

#include "common/clock.h"
#include "common/json_util.h"
#include "sysmon/resource_format.h"

namespace nvr::client::sysmon {
namespace {

using nlohmann::json;

const json& member(const json& o, const char* key) {
  static const json kNull;
  if (!o.is_object()) return kNull;
  auto it = o.find(key);
  return it == o.end() ? kNull : *it;
}

// 앞 키부터 처음 있는 것
const json& member(const json& o, const char* key, const char* alt) {
  const json& v = member(o, key);
  return v.is_null() ? member(o, alt) : v;
}

std::optional<double> num(const json& o, const char* key) {
  const json& v = member(o, key);
  if (!v.is_number()) return std::nullopt;
  return v.get<double>();
}

// 숫자 자체이거나 {"percent": n}
std::optional<double> percentOf(const json& v) {
  if (v.is_number()) return v.get<double>();
  return num(v, "percent");
}

ResourceMetric unavailable(ResourceKind kind) {
  ResourceMetric m;
  m.kind = kind;
  m.detail = QStringLiteral("측정 불가");
  return m;
}

ResourceMetric simple(ResourceKind kind, const json& v, const QString& prefix) {
  ResourceMetric m = unavailable(kind);
  if (auto p = percentOf(v)) {
    m.percent = clampPercent(*p);
    m.detail = prefix + formatPercent(m.percent);
  }
  return m;
}

// 사용 · 전체 바이트. used 가 없으면 total − free(available)
std::optional<std::pair<double, double>> usedTotal(const json& o) {
  auto total = num(o, "total_bytes");
  if (!total || *total <= 0) return std::nullopt;
  auto used = num(o, "used_bytes");
  if (!used) {
    auto avail = num(o, "free_bytes");
    if (!avail) avail = num(o, "available_bytes");
    if (avail) used = *total - *avail;
  }
  if (!used) return std::nullopt;
  return std::pair{*used, *total};
}

ResourceMetric memory(const json& m_json) {
  ResourceMetric m = unavailable(ResourceKind::Ram);
  auto p = percentOf(m_json);
  auto ut = usedTotal(m_json);
  if (!p && ut) p = 100.0 * ut->first / ut->second;
  if (!p) return m;
  m.percent = clampPercent(*p);
  if (ut) {
    m.detail = QStringLiteral("%1 / %2 사용").arg(formatBytes(ut->first), formatBytes(ut->second));
    m.items = {{QStringLiteral("사용"), formatBytes(ut->first)}, {QStringLiteral("전체"), formatBytes(ut->second)}};
  } else {
    m.detail = QStringLiteral("사용률 ") + formatPercent(m.percent);
  }
  return m;
}

ResourceMetric volumes(const json& list) {
  ResourceMetric m = unavailable(ResourceKind::Disk);
  if (!list.is_array()) return m;
  QString fullest;
  int n = 0;
  for (const json& v : list) {
    ++n;
    if (!v.is_object()) continue;
    auto p = num(v, "percent");
    if (!p) p = num(v, "used_pct");
    auto ut = usedTotal(v);
    if (!p && ut) p = 100.0 * ut->first / ut->second;
    if (!p) continue;
    const double pct = clampPercent(*p);
    const json& name_j = member(v, "path", "id");
    const QString name = name_j.is_string() ? qs(name_j.get<std::string>()) : QStringLiteral("볼륨 %1").arg(n);
    QString value = formatPercent(pct);
    if (ut) value += QStringLiteral(" · %1 / %2").arg(formatBytes(ut->first), formatBytes(ut->second));
    m.items.append({name, value});
    if (pct > m.percent) {
      m.percent = pct;
      fullest = name;
    }
  }
  if (m.percent >= 0) m.detail = QStringLiteral("가장 찬 볼륨 %1 %2").arg(fullest, formatPercent(m.percent));
  return m;
}

ResourceMetric network(const json& n_json) {
  ResourceMetric m = unavailable(ResourceKind::Net);
  auto p = percentOf(n_json);
  auto rx = num(n_json, "rx_bps");
  auto tx = num(n_json, "tx_bps");
  auto bw = num(n_json, "bandwidth_bps");
  if (!p && rx && tx && bw && *bw > 0) p = 100.0 * (*rx + *tx) / *bw;
  if (!p) return m;
  m.percent = clampPercent(*p);
  m.detail = QStringLiteral("사용률 ") + formatPercent(m.percent);
  if (rx) m.items.append({QStringLiteral("수신"), formatMbps(*rx)});
  if (tx) m.items.append({QStringLiteral("송신"), formatMbps(*tx)});
  if (bw) m.items.append({QStringLiteral("대역폭"), formatMbps(*bw)});
  if (rx && tx) m.detail = QStringLiteral("수신 %1 · 송신 %2").arg(formatMbps(*rx), formatMbps(*tx));
  return m;
}

}  // namespace

ResourceSnapshot fromHealthJson(const nlohmann::json& health) {
  ResourceSnapshot s;
  s.scope = ResourceScope::Server;
  s.taken_us = wallUs();
  s.metrics = {simple(ResourceKind::Cpu, member(health, "cpu"), QStringLiteral("사용률 ")),
               simple(ResourceKind::Gpu, member(health, "gpu"), QStringLiteral("사용률 ")),
               memory(member(health, "memory", "ram")),
               volumes(member(health, "volumes")),
               network(member(health, "net", "network"))};
  return s;
}

}  // namespace nvr::client::sysmon
