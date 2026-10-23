#include <kcrypto/detail/sha256.hpp>

#include <cstring>

#include <kcrypto/detail/bytes.hpp>

#include "tables.h"

namespace kcrypto {

using detail::loadBe32;
using detail::rotr32;
using detail::storeBe32;
using detail::storeBe64;

void Sha256::reset() {
  static constexpr uint32_t kInit[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
  std::memcpy(h_, kInit, sizeof(h_));
  bufLen_ = 0;
  total_ = 0;
}

void Sha256::compress(const uint8_t block[64]) {
  const auto& k = tables::kSha256K;
  uint32_t w[64];
  for (int i = 0; i < 16; ++i) w[i] = loadBe32(block + 4 * i);
  for (int i = 16; i < 64; ++i) {
    const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
    const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
    w[i] = w[i - 16] + s0 + w[i - 7] + s1;
  }
  uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], h = h_[7];
  for (int i = 0; i < 64; ++i) {
    const uint32_t t1 = h + (rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
    const uint32_t t2 = (rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
    h = g;
    g = f;
    f = e;
    e = d + t1;
    d = c;
    c = b;
    b = a;
    a = t1 + t2;
  }
  h_[0] += a;
  h_[1] += b;
  h_[2] += c;
  h_[3] += d;
  h_[4] += e;
  h_[5] += f;
  h_[6] += g;
  h_[7] += h;
  secureZero(w, sizeof(w));
}

void Sha256::update(const uint8_t* m, size_t n) {
  if (n == 0) return;
  total_ += n;
  if (bufLen_ > 0) {
    const size_t take = n < 64 - bufLen_ ? n : 64 - bufLen_;
    std::memcpy(buf_ + bufLen_, m, take);
    bufLen_ += take;
    m += take;
    n -= take;
    if (bufLen_ < 64) return;
    compress(buf_);
    bufLen_ = 0;
  }
  while (n >= 64) {
    compress(m);
    m += 64;
    n -= 64;
  }
  if (n > 0) {
    std::memcpy(buf_, m, n);
    bufLen_ = n;
  }
}

void Sha256::final(uint8_t out[32]) {
  const uint64_t bits = total_ * 8;
  buf_[bufLen_++] = 0x80;
  if (bufLen_ > 56) {
    std::memset(buf_ + bufLen_, 0, 64 - bufLen_);
    compress(buf_);
    bufLen_ = 0;
  }
  std::memset(buf_ + bufLen_, 0, 56 - bufLen_);
  storeBe64(buf_ + 56, bits);
  compress(buf_);
  for (int i = 0; i < 8; ++i) storeBe32(out + 4 * i, h_[i]);
  clear();
}

void Sha256::clear() {
  secureZero(h_, sizeof(h_));
  secureZero(buf_, sizeof(buf_));
  secureZero(&bufLen_, sizeof(bufLen_));
  secureZero(&total_, sizeof(total_));
}

void Sha256::hash(const uint8_t* m, size_t n, uint8_t out[32]) {
  Sha256 s;
  s.update(m, n);
  s.final(out);
}

}  // namespace kcrypto
