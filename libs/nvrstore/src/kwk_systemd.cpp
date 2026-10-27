// KWK 공급자 systemd-creds(PRD R1.5, Linux 기본): 노드마다 자격 nvr-kwk-<node_id> 를
// `systemd-creds encrypt --name=nvr-kwk-<node_id> --with-key=auto` 로 /etc/credstore.encrypted/nvr-kwk-<node_id> 에 둔다
// (같은 호스트의 다른 노드 · 설치판 · Dev 판이 서로의 KWK 를 덮어쓰지 않게). 자격 이름은 kek-<id>.bin 의 kdf
// {"cred":"<이름>"} 로 남기고, kdf 에 cred 가 없으면(옛 설치) 호스트 하나뿐인 자격 nvr-kwk 를 쓴다.
// 서비스 유닛의 LoadCredentialEncrypted=<이름> 이 풀어 준 $CREDENTIALS_DIRECTORY/<이름> 을 먼저 읽고, 없으면(설치 명령 ·
// 콘솔) systemd-creds decrypt 로 푼다. TPM2 가 있으면 그 기계에 묶인다.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

#include "nvrstore/keys.h"

namespace nvr::store {

namespace {

constexpr size_t kKwkLen = 32;
constexpr const char* kLegacyCred = "nvr-kwk";  // 노드별 이름 전의 설치(kdf null)
constexpr const char* kCredDir = "/etc/credstore.encrypted/";

// 자격 이름은 파일 이름이자 명령줄 인자다 — 영숫자 · '-' · '_' · '.' 만(셸 메타 문자 · '/' 를 막는다),
// 길이는 systemd 의 자격 이름 상한(NAME_MAX 255) 안.
std::string checkedCred(const std::string& name) {
  bool ok = !name.empty() && name.size() <= 255 && name != "." && name != "..";
  for (const char c : name)
    ok = ok && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                c == '.');
  if (!ok) throw std::runtime_error("keys(systemd): 자격 이름으로 쓸 수 없다: " + name);
  return name;
}

std::string credOf(const KwkScope& s) { return checkedCred("nvr-kwk-" + s.node_id); }

// kdf(kek-<id>.bin 의 "kdf") 의 cred. 없으면 옛 이름 nvr-kwk.
std::string credOf(const std::string& kdf) {
  if (kdf.empty()) return kLegacyCred;
  const auto j = nlohmann::json::parse(kdf, nullptr, false);
  if (!j.is_object() || !j.contains("cred") || !j["cred"].is_string()) return kLegacyCred;
  return checkedCred(j["cred"].get<std::string>());
}

class SystemdKwkProvider : public IKwkProvider {
 public:
  std::string name() const override { return "systemd-creds"; }

  kcrypto::SecretBytes create(const KwkScope& scope, std::string& kdf) override {
    const std::string cred = credOf(scope);
    kcrypto::SecretBytes kwk(kKwkLen);
    if (kc_random(kwk.data(), kwk.size()) != KC_OK) throw std::runtime_error("keys(systemd): kc_random 실패");
    // 평문 KWK 는 파이프로만 넘긴다(임시 파일 · 명령줄에 두지 않는다).
    FILE* p = ::popen(("systemd-creds encrypt --name=" + cred + " --with-key=auto - " + kCredDir + cred).c_str(), "w");
    if (p == nullptr) throw std::runtime_error("keys(systemd): systemd-creds 를 실행할 수 없다");
    const bool wrote = std::fwrite(kwk.data(), 1, kwk.size(), p) == kwk.size();
    if (::pclose(p) != 0 || !wrote) throw std::runtime_error("keys(systemd): systemd-creds encrypt 실패");
    kdf = nlohmann::json{{"cred", cred}}.dump();
    return kwk;
  }

  kcrypto::SecretBytes load(const KwkScope&, const std::string& kdf) override {
    const std::string cred = credOf(kdf);
    kcrypto::SecretBytes kwk(kKwkLen);
    if (const char* dir = std::getenv("CREDENTIALS_DIRECTORY")) {
      std::ifstream f(std::string(dir) + "/" + cred, std::ios::binary);
      if (f && f.read(reinterpret_cast<char*>(kwk.data()), kKwkLen) && f.gcount() == kKwkLen) return kwk;
    }
    FILE* p = ::popen(("systemd-creds decrypt --name=" + cred + " " + kCredDir + cred + " -").c_str(), "r");
    if (p == nullptr) throw std::runtime_error("keys(systemd): systemd-creds 를 실행할 수 없다");
    const size_t n = std::fread(kwk.data(), 1, kwk.size(), p);
    if (::pclose(p) != 0 || n != kKwkLen) throw std::runtime_error("keys(systemd): " + cred + " 자격을 풀 수 없다");
    return kwk;
  }

  // 이 노드의 자격만 지운다. 옛 nvr-kwk 는 같은 호스트의 다른 옛 노드가 쓰고 있을 수 있어 남긴다.
  void destroy(const KwkScope& scope) override { std::remove((kCredDir + credOf(scope)).c_str()); }
};

}  // namespace

std::unique_ptr<IKwkProvider> makeSystemdKwkProvider() { return std::make_unique<SystemdKwkProvider>(); }

}  // namespace nvr::store
