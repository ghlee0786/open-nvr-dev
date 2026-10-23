#pragma once
// 키 계층(PRD R1.5, 계약 4): 패스프레이즈 → KWK → KEK(kek.bin) → 카메라 × UTC 날짜 DEK(recindex.keys).
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <kcrypto/aead_context.hpp>

#include "nvrstore/recindex.h"

namespace nvr::store {

class KeyStore {
 public:
  // 파일이 없으면 KEK 를 kc_random 으로 만들어 저장한다. 있으면 파일의 반복 수로 풀고,
  // 패스프레이즈가 틀리면 std::runtime_error 를 던진다. iterations 는 새로 만들 때만 쓴다.
  static std::unique_ptr<KeyStore> openOrCreate(const std::filesystem::path& kek_bin, std::string_view passphrase,
                                                uint32_t iterations = 600000);
  // hex(SHA-256(KEK) 앞 8B)
  std::string kekId() const { return kek_id_; }
  // nonce(12) ‖ ct ‖ tag(16), KEK 로 ARIA-256-GCM
  std::vector<uint8_t> wrap(std::string_view aad, std::span<const uint8_t> plain);
  std::optional<std::vector<uint8_t>> unwrap(std::string_view aad, std::span<const uint8_t> sealed);

 private:
  KeyStore(const uint8_t kek[32], std::string kek_id);

  kcrypto::AeadContext kek_;
  std::string kek_id_;
};

class KeyRing {
 public:
  struct DataKey {
    int64_t key_id = 0;
    uint16_t suite = 0;
    std::shared_ptr<kcrypto::AeadContext> aead;
  };

  KeyRing(RecIndex& index, KeyStore& store) : index_(index), store_(store) {}

  // 그날의 DEK 가 이미 있으면 그 suite 그대로 돌려준다. suite: 1=ARIA256-GCM, 2=LEA256-GCM.
  DataKey getOrCreate(const std::string& camera_id, const std::string& day, uint16_t suite);
  // 행이 없거나 풀 수 없으면 nullopt.
  std::optional<DataKey> byId(int64_t key_id);
  // keys 행을 지우고 캐시에서 뺀다(마지막 참조가 사라질 때 AeadContext 가 키를 제로화한다).
  void shred(const std::string& camera_id, const std::string& day);

 private:
  std::optional<DataKey> load(const KeyRow& row);

  RecIndex& index_;
  KeyStore& store_;
  std::mutex mu_;
  std::map<int64_t, DataKey> by_id_;
  std::map<std::pair<std::string, std::string>, int64_t> by_day_;
};

// <volume>/rec/<camera_id>/<yyyymmdd>/<file_id:016x>.nvb
std::filesystem::path recFilePath(const std::filesystem::path& volume, const std::string& camera_id,
                                  const std::string& day, uint64_t file_id);

}  // namespace nvr::store
