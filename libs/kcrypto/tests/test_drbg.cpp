#include <gtest/gtest.h>

#include <kcrypto/detail/hmac_drbg.hpp>

#include "test_util.hpp"

using kctest::hex;
using kctest::toHex;

namespace {

// CAVP 절차: 인스턴스화 → (재시드) → 생성 → 생성, 두 번째 출력이 ReturnedBits.
template <size_t N>
int runCavp(const kctest::DrbgVec (&vecs)[N]) {
  int n = 0;
  for (const auto& v : vecs) {
    const auto e = hex(v.entropy), nonce = hex(v.nonce), p = hex(v.pers), a1 = hex(v.addl1), a2 = hex(v.addl2);
    const auto want = hex(v.returned);
    kcrypto::HmacDrbg d;
    d.instantiate(e.data(), e.size(), nonce.data(), nonce.size(), p.data(), p.size());
    if (v.entropyReseed != nullptr) {
      const auto er = hex(v.entropyReseed), ar = hex(v.addlReseed);
      d.reseed(er.data(), er.size(), ar.data(), ar.size());
    }
    std::vector<uint8_t> out(want.size());
    EXPECT_TRUE(d.generate(out.data(), out.size(), a1.data(), a1.size()));
    EXPECT_TRUE(d.generate(out.data(), out.size(), a2.data(), a2.size()));
    EXPECT_EQ(toHex(out), v.returned) << "EntropyInput " << v.entropy;
    ++n;
  }
  return n;
}

}  // namespace

// NIST CAVP drbgvectors_no_reseed/HMAC_DRBG.rsp [SHA-256] — 개인화 문자열 · 추가 입력 4가지 조합
TEST(HmacDrbg, CavpNoReseed) { EXPECT_GE(runCavp(kctest::kDrbgNoReseed), 4); }

// NIST CAVP drbgvectors_pr_false/HMAC_DRBG.rsp [SHA-256] — 재시드 포함
TEST(HmacDrbg, CavpReseed) { EXPECT_GE(runCavp(kctest::kDrbgReseed), 4); }

TEST(HmacDrbg, RejectsUninstantiatedAndOversizedRequests) {
  kcrypto::HmacDrbg d;
  uint8_t out[16];
  EXPECT_FALSE(d.generate(out, sizeof(out)));
  const uint8_t seed[48] = {1, 2, 3};
  d.instantiate(seed, 32, seed + 32, 16, nullptr, 0);
  EXPECT_TRUE(d.generate(out, sizeof(out)));
  std::vector<uint8_t> big(kcrypto::HmacDrbg::kMaxRequest + 1);
  EXPECT_FALSE(d.generate(big.data(), big.size()));
  EXPECT_EQ(d.reseedCounter(), 2u);
}
