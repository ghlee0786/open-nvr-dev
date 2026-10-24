#include "common/resource_types.h"

namespace nvr::client {

ResourceLevel levelOf(double percent) {
  if (percent >= 90) return ResourceLevel::Danger;
  if (percent >= 70) return ResourceLevel::Warn;
  return ResourceLevel::Normal;
}

QString resourceName(ResourceKind kind) {
  switch (kind) {
    case ResourceKind::Cpu: return QStringLiteral("CPU");
    case ResourceKind::Gpu: return QStringLiteral("GPU");
    case ResourceKind::Ram: return QStringLiteral("RAM");
    case ResourceKind::Disk: return QStringLiteral("디스크");
    case ResourceKind::Net: return QStringLiteral("NET");
  }
  return {};
}

}  // namespace nvr::client
