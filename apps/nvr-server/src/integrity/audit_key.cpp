#include "integrity/audit_key.h"

#include <kcrypto/kcrypto.h>

#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string_view>

#include "nvrstore/keys.h"

namespace nvr::server::integrity {

namespace fs = std::filesystem;

namespace {
constexpr std::string_view kAuditKeyAad = "nvr-audit-key";
}  // namespace

std::vector<uint8_t> loadAuditKey(nvr::store::KeyStore& ks, const fs::path& file) {
  if (fs::exists(file)) {
    std::ifstream in(file, std::ios::binary);
    std::vector<uint8_t> sealed((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto key = ks.unwrap(kAuditKeyAad, sealed);
    if (!key || key->size() != 32) throw std::runtime_error("audit.key 를 풀 수 없다(KEK 가 다르거나 파일이 깨졌다)");
    return *key;
  }
  std::vector<uint8_t> key(32);
  if (kc_random(key.data(), key.size()) != KC_OK) throw std::runtime_error("감사 키를 만들 수 없다(kc_random)");
  const auto sealed = ks.wrap(kAuditKeyAad, key);
  fs::create_directories(file.parent_path());
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<const char*>(sealed.data()), static_cast<std::streamsize>(sealed.size()));
  if (!out.flush()) throw std::runtime_error("audit.key 를 쓸 수 없다");
  return key;
}

}  // namespace nvr::server::integrity
