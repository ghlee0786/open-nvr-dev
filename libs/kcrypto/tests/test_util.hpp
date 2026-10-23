// kcrypto 시험 공용 도우미 · 벡터 형식.
#pragma once

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace kctest {

inline std::vector<uint8_t> hex(const char* s) {
  auto nib = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
  std::vector<uint8_t> v(std::strlen(s) / 2);
  for (size_t i = 0; i < v.size(); ++i) v[i] = static_cast<uint8_t>(nib(s[2 * i]) << 4 | nib(s[2 * i + 1]));
  return v;
}

inline std::string toHex(const uint8_t* p, size_t n) {
  static const char* d = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; ++i) {
    s += d[p[i] >> 4];
    s += d[p[i] & 15];
  }
  return s;
}

inline std::string toHex(const std::vector<uint8_t>& v) { return toHex(v.data(), v.size()); }

inline std::vector<uint8_t> bytes(const char* s) {
  return std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(s), reinterpret_cast<const uint8_t*>(s) + std::strlen(s));
}

struct BlockVec {
  const char* key;
  const char* pt;
  const char* ct;
};

struct CtrVec {
  const char* key;
  const char* iv;
  const char* pt;
  const char* ct;
};

struct GcmVec {
  const char* key;
  const char* iv;
  const char* aad;
  const char* pt;
  const char* ct;
  const char* tag;
};

// CAVP HMAC_DRBG: 인스턴스화 → (entropyReseed 가 있으면 재시드) → 생성(addl1) → 생성(addl2) = returned.
struct DrbgVec {
  const char* entropy;
  const char* nonce;
  const char* pers;
  const char* entropyReseed;
  const char* addlReseed;
  const char* addl1;
  const char* addl2;
  const char* returned;
};

// CAVP ECC CDH: 상대 공개키 QCAVS 와 내 개인키 dIUT → 내 공개키 QIUT · 공유 비밀 ZIUT.
struct EcdhVec {
  const char* d;
  const char* peer;
  const char* pub;
  const char* z;
};

// CAVP ECDSA SigVer: 메시지 Msg(SHA-256 을 거쳐 검증) · 공개키 · 서명 r || s → 받아들일지(Result P/F).
struct EcdsaVec {
  const char* msg;
  const char* pub;
  const char* sig;
  bool ok;
};

// CAVP KBKDF 카운터 모드: KO = KDF(KI, FixedInputData), 길이 L 비트.
struct KbkdfVec {
  unsigned bits;
  const char* ki;
  const char* fixed;
  const char* ko;
};

#include "kat_vectors.inc"

}  // namespace kctest
