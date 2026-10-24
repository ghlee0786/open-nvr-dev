// KWK 공급자 test-passphrase(PRD R1.5 시험 모드). 이 파일은 NVR_INSECURE_DEV 빌드에서만 컴파일된다(c01 의
// nvr_glob_sources). 운영 빌드의 KeyStore 는 이 공급자 이름을 보면 시작을 거부한다.
#include "nvrstore/keys.h"

namespace nvr::store {

std::unique_ptr<IKwkProvider> makeTestKwkProvider(std::string passphrase) {
  return detail::makePassphraseKwkProvider(std::move(passphrase), 600000);
}

}  // namespace nvr::store
