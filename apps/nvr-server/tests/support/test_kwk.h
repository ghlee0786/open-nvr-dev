#pragma once
// 시험용 KWK 공급자와 KeyStore — KWK 를 keys 폴더의 파일(test.kwk)에 평문으로 둔다(nvrstore keys_test 의 FileKwk 와 같은 방식).
// 이름은 운영 공급자 이름을 빌린다(keys.db CHECK) — "test-passphrase" 는 NVR_INSECURE_DEV 가 아닌 빌드의 KeyStore::open 이
// 거부한다. 서버 프로세스가 열 data 폴더에는 쓰지 않는다(서버는 설정의 공급자로 연다).
#include <kcrypto/kcrypto.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>

#include "nvrstore/keys.h"

namespace nvr::test {

class FileKwkProvider : public nvr::store::IKwkProvider {
 public:
  std::string name() const override { return "systemd-creds"; }
  kcrypto::SecretBytes create(const nvr::store::KwkScope& s, std::string& kdf) override {
    kdf.clear();
    kcrypto::SecretBytes k(32);
    if (kc_random(k.data(), k.size()) != KC_OK) throw std::runtime_error("FileKwkProvider: kc_random 실패");
    std::filesystem::create_directories(s.keys_dir);
    std::ofstream(s.keys_dir / "test.kwk", std::ios::binary).write(reinterpret_cast<const char*>(k.data()), 32);
    return k;
  }
  kcrypto::SecretBytes load(const nvr::store::KwkScope& s, const std::string&) override {
    std::ifstream in(s.keys_dir / "test.kwk", std::ios::binary);
    const std::string data{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    if (data.size() != 32) throw std::runtime_error("FileKwkProvider: KWK 파일이 없다");
    return kcrypto::SecretBytes(reinterpret_cast<const uint8_t*>(data.data()), data.size());
  }
  void destroy(const nvr::store::KwkScope& s) override { std::filesystem::remove(s.keys_dir / "test.kwk"); }
};

// 상태가 없는 공급자 하나를 모든 KeyStore 가 같이 쓴다(KeyStore 보다 오래 산다).
inline nvr::store::IKwkProvider& testKwk() {
  static FileKwkProvider p;
  return p;
}

// <data_dir>/keys 의 KeyStore(없으면 만든다).
inline std::unique_ptr<nvr::store::KeyStore> openTestKeyStore(const std::filesystem::path& data_dir,
                                                              const std::string& node_uuid) {
  return nvr::store::KeyStore::open(data_dir, testKwk(), node_uuid);
}

}  // namespace nvr::test
