#include <cstring>

#include "internal.h"
#include "kc_integrity_value.h"  // 빌드 때 생성: kIntegrityExpected[32]

namespace kcrypto::internal {

bool integrityMatches() {
  uint8_t mac[32];
  integrityMac(mac);
  const bool ok = std::memcmp(mac, kIntegrityExpected, sizeof(mac)) == 0;
  kc_secure_zero(mac, sizeof(mac));
  return ok;
}

}  // namespace kcrypto::internal
