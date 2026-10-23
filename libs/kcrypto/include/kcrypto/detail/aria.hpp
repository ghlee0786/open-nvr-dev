// ARIA-128/192/256 블록 암호(KS X 1213-1 · RFC 5794). kcrypto 내부와 kcrypto 시험만 쓴다.
#pragma once

#include <cstddef>
#include <cstdint>

namespace kcrypto {

class Aria {
 public:
  static constexpr size_t kBlockSize = 16;

  Aria() = default;
  Aria(const Aria&) = delete;
  Aria& operator=(const Aria&) = delete;
  ~Aria() { clear(); }

  // keyLen 은 16 · 24 · 32. 다른 길이면 false.
  bool setKey(const uint8_t* key, size_t keyLen);
  void encryptBlock(const uint8_t in[16], uint8_t out[16]) const;
  void decryptBlock(const uint8_t in[16], uint8_t out[16]) const;
  // 독립 블록 4개(CTR 키스트림)를 엮어서 암호화한다.
  void encrypt4(const uint8_t in[64], uint8_t out[64]) const;
  // 라운드 키를 지운다(소멸자에서도 부른다).
  void clear();

 private:
  uint32_t ek_[17][4] = {};
  uint32_t dk_[17][4] = {};
  int rounds_ = 0;
};

}  // namespace kcrypto
