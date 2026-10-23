// KWK 공급자 systemd-creds(PRD R1.5, Linux 기본): `systemd-creds encrypt --name=nvr-kwk --with-key=auto` 로 만든
// /etc/credstore.encrypted/nvr-kwk. 서비스 유닛의 LoadCredentialEncrypted=nvr-kwk 가 풀어 준 $CREDENTIALS_DIRECTORY/nvr-kwk
// 를 먼저 읽고, 없으면(설치 명령 · 콘솔) systemd-creds decrypt 로 푼다. TPM2 가 있으면 그 기계에 묶인다.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

#include "nvrstore/keys.h"

namespace nvr::store {

namespace {

constexpr size_t kKwkLen = 32;
constexpr const char* kCredPath = "/etc/credstore.encrypted/nvr-kwk";

class SystemdKwkProvider : public IKwkProvider {
 public:
  std::string name() const override { return "systemd-creds"; }

  kcrypto::SecretBytes create(const KwkScope&, std::string& kdf) override {
    kdf.clear();
    kcrypto::SecretBytes kwk(kKwkLen);
    if (kc_random(kwk.data(), kwk.size()) != KC_OK) throw std::runtime_error("keys(systemd): kc_random 실패");
    // 평문 KWK 는 파이프로만 넘긴다(임시 파일 · 명령줄에 두지 않는다).
    FILE* p = ::popen((std::string("systemd-creds encrypt --name=nvr-kwk --with-key=auto - ") + kCredPath).c_str(), "w");
    if (p == nullptr) throw std::runtime_error("keys(systemd): systemd-creds 를 실행할 수 없다");
    const bool wrote = std::fwrite(kwk.data(), 1, kwk.size(), p) == kwk.size();
    if (::pclose(p) != 0 || !wrote) throw std::runtime_error("keys(systemd): systemd-creds encrypt 실패");
    return kwk;
  }

  kcrypto::SecretBytes load(const KwkScope&, const std::string&) override {
    kcrypto::SecretBytes kwk(kKwkLen);
    if (const char* dir = std::getenv("CREDENTIALS_DIRECTORY")) {
      std::ifstream f(std::string(dir) + "/nvr-kwk", std::ios::binary);
      if (f && f.read(reinterpret_cast<char*>(kwk.data()), kKwkLen) && f.gcount() == kKwkLen) return kwk;
    }
    FILE* p = ::popen((std::string("systemd-creds decrypt --name=nvr-kwk ") + kCredPath + " -").c_str(), "r");
    if (p == nullptr) throw std::runtime_error("keys(systemd): systemd-creds 를 실행할 수 없다");
    const size_t n = std::fread(kwk.data(), 1, kwk.size(), p);
    if (::pclose(p) != 0 || n != kKwkLen) throw std::runtime_error("keys(systemd): nvr-kwk 자격을 풀 수 없다");
    return kwk;
  }

  void destroy(const KwkScope&) override { std::remove(kCredPath); }
};

}  // namespace

std::unique_ptr<IKwkProvider> makeSystemdKwkProvider() { return std::make_unique<SystemdKwkProvider>(); }

}  // namespace nvr::store
