// SHA-256(FIPS 180-4). kcrypto 내부와 kcrypto 시험만 쓴다.
#pragma once

#include <cstddef>
#include <cstdint>

namespace kcrypto {

class Sha256 {
 public:
  static constexpr size_t kDigestSize = 32;
  static constexpr size_t kBlockSize = 64;

  Sha256() { reset(); }
  Sha256(const Sha256&) = default;
  Sha256& operator=(const Sha256&) = default;
  ~Sha256() { clear(); }

  void reset();
  void update(const uint8_t* m, size_t n);
  // 다이제스트를 쓰고 상태를 지운다(다시 쓰려면 reset).
  void final(uint8_t out[32]);
  void clear();

  static void hash(const uint8_t* m, size_t n, uint8_t out[32]);

 private:
  void compress(const uint8_t block[64]);

  uint32_t h_[8] = {};
  uint8_t buf_[64] = {};
  size_t bufLen_ = 0;
  uint64_t total_ = 0;
};

}  // namespace kcrypto
