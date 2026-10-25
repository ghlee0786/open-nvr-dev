#include "integrity/audit_key.h"

#include "nvrstore/keys.h"

namespace nvr::server::integrity {

std::vector<uint8_t> loadAuditKey(nvr::store::KeyStore& ks) {
  const auto k = ks.nodeKey(nvr::store::NodeKeyKind::Audit);
  return std::vector<uint8_t>(k.key.data(), k.key.data() + k.key.size());
}

}  // namespace nvr::server::integrity
