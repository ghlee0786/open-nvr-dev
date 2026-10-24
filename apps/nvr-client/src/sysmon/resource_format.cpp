#include "sysmon/resource_format.h"

#include <cmath>

namespace nvr::client::sysmon {

double clampPercent(double v) {
  if (!std::isfinite(v)) return -1;
  if (v < 0) return 0;
  if (v > 100) return 100;
  return v;
}

QString formatBytes(double bytes) {
  return QStringLiteral("%1 GB").arg(bytes / (1024.0 * 1024.0 * 1024.0), 0, 'f', 1);
}

QString formatRate(double bytes_per_s) {
  if (bytes_per_s < 1024) return QStringLiteral("%1 B/s").arg(std::llround(bytes_per_s));
  if (bytes_per_s < 1024 * 1024) return QStringLiteral("%1 KB/s").arg(bytes_per_s / 1024, 0, 'f', 1);
  return QStringLiteral("%1 MB/s").arg(bytes_per_s / (1024 * 1024), 0, 'f', 1);
}

QString formatMbps(double bits_per_s) { return QStringLiteral("%1 Mbps").arg(bits_per_s / 1e6, 0, 'f', 1); }

QString formatPercent(double percent) {
  if (percent < 0) return QStringLiteral("측정 불가");
  return QStringLiteral("%1%").arg(std::lround(percent));
}

}  // namespace nvr::client::sysmon
