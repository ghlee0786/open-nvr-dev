// KWK 공급자 test-passphrase(PRD R1.5 시험 모드). 이 파일은 NVR_INSECURE_DEV 빌드에서만 컴파일된다(c01 의
// nvr_glob_sources). 운영 빌드의 KeyStore 는 이 공급자 이름을 보면 시작을 거부한다.
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "nvrcore/encoding.h"
#include "nvrstore/keys.h"

namespace nvr::store {

namespace {

// KWK = PBKDF2-HMAC-SHA256(passphrase, salt 16B, 반복 수). salt · 반복 수는 kek-<id>.bin 의 kdf 에 둔다.
class PassphraseKwkProvider : public IKwkProvider {
 public:
  PassphraseKwkProvider(std::string passphrase, uint32_t iterations)
      : pass_(reinterpret_cast<const uint8_t*>(passphrase.data()), passphrase.size()), iterations_(iterations) {
    kc_secure_zero(passphrase.data(), passphrase.size());
  }

  std::string name() const override { return "test-passphrase"; }

  kcrypto::SecretBytes create(const KwkScope&, std::string& kdf) override {
    std::vector<uint8_t> salt(16);
    if (kc_random(salt.data(), salt.size()) != KC_OK) throw std::runtime_error("keys: kc_random 실패");
    kdf = nlohmann::json{{"alg", "pbkdf2-sha256"}, {"iter", iterations_}, {"salt", nvr::base64Encode(salt)}}.dump();
    return derive(salt, iterations_);
  }

  kcrypto::SecretBytes load(const KwkScope&, const std::string& kdf) override {
    try {
      const auto j = nlohmann::json::parse(kdf);
      auto salt = nvr::base64Decode(j.at("salt").get<std::string>());
      if (j.at("alg").get<std::string>() != "pbkdf2-sha256" || !salt || salt->size() != 16)
        throw std::runtime_error("kdf");
      return derive(*salt, j.at("iter").get<uint32_t>());
    } catch (const std::exception&) {
      throw std::runtime_error("keys: test-passphrase 의 kdf(salt · 반복 수)가 없거나 잘못되었다");
    }
  }

  void destroy(const KwkScope&) override {}  // 보관하는 것이 없다

 private:
  kcrypto::SecretBytes derive(const std::vector<uint8_t>& salt, uint32_t iter) {
    kcrypto::SecretBytes kwk(32);
    if (kc_pbkdf2_sha256(pass_.data(), pass_.size(), salt.data(), salt.size(), iter, kwk.data(), kwk.size()) != KC_OK)
      throw std::runtime_error("keys: PBKDF2 실패");
    return kwk;
  }

  kcrypto::SecretBytes pass_;
  uint32_t iterations_;
};

}  // namespace

std::unique_ptr<IKwkProvider> makeTestKwkProvider(std::string passphrase) {
  return std::make_unique<PassphraseKwkProvider>(std::move(passphrase), 600000);
}

}  // namespace nvr::store
