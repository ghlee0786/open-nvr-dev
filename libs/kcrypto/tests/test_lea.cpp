#include <gtest/gtest.h>

#include <set>

#include <kcrypto/detail/gcm.hpp>
#include <kcrypto/detail/lea.hpp>

#include "test_util.hpp"

using kctest::hex;
using kctest::toHex;

namespace {

// 여러 블록 ECB 로 벡터를 확인하고 시험한 키 길이(비트)를 모은다.
template <size_t N>
std::set<size_t> checkEcb(const kctest::BlockVec (&vecs)[N]) {
  std::set<size_t> keyBits;
  for (const auto& v : vecs) {
    const auto k = hex(v.key), p = hex(v.pt), c = hex(v.ct);
    kcrypto::Lea lea;
    EXPECT_TRUE(lea.setKey(k.data(), k.size()));
    std::vector<uint8_t> out(p.size()), back(p.size());
    for (size_t i = 0; i < p.size(); i += 16) {
      lea.encryptBlock(p.data() + i, out.data() + i);
      lea.decryptBlock(c.data() + i, back.data() + i);
    }
    EXPECT_EQ(toHex(out), v.ct) << "키 " << v.key;
    EXPECT_EQ(toHex(back), v.pt) << "키 " << v.key;
    keyBits.insert(k.size() * 8);
  }
  return keyBits;
}

}  // namespace

// TTAK.KO-12.0223 문서 예제(LEA-256) + KCMVP 검증기준 V3.0 벡터(LEA-128/192/256).
TEST(Lea, TtaStandardAndKcmvpVectors) {
  EXPECT_EQ(checkEcb(kctest::kLeaEcbKcmvp), (std::set<size_t>{128, 192, 256}));
}

// KISA 참조 구현 lea_vs.c 의 ECB 벡터(LEA-128/192/256).
TEST(Lea, KisaReferenceEcbVectors) {
  EXPECT_EQ(checkEcb(kctest::kLeaEcbKisa), (std::set<size_t>{128, 192, 256}));
}

// 4블록 경로(SSE2 전치)가 블록 하나씩 암호화한 것과 같다.
TEST(Lea, Encrypt4MatchesSingleBlocks) {
  for (const auto& v : kctest::kLeaEcbKcmvp) {
    const auto k = hex(v.key);
    kcrypto::Lea lea;
    ASSERT_TRUE(lea.setKey(k.data(), k.size()));
    uint8_t in[64], one[64], four[64];
    for (int i = 0; i < 64; ++i) in[i] = static_cast<uint8_t>(i * 37 + k[0]);
    for (int b = 0; b < 4; ++b) lea.encryptBlock(in + 16 * b, one + 16 * b);
    lea.encrypt4(in, four);
    EXPECT_EQ(toHex(four, 64), toHex(one, 64)) << "키 " << v.key;
  }
}

// KISA 참조 구현 lea_vs.c 의 CTR 벡터 — 128비트 카운터 증가 CTR(SP 800-38A).
TEST(Lea, KisaReferenceCtrVectors) {
  std::set<size_t> keyBits;
  for (const auto& v : kctest::kLeaCtrKisa) {
    const auto k = hex(v.key), iv = hex(v.iv), p = hex(v.pt);
    kcrypto::Lea lea;
    ASSERT_TRUE(lea.setKey(k.data(), k.size()));
    uint8_t ctr[16];
    std::memcpy(ctr, iv.data(), 16);
    std::vector<uint8_t> out(p.size());
    kcrypto::ctrXor(lea, ctr, p.data(), p.size(), out.data());
    EXPECT_EQ(toHex(out), v.ct) << "키 " << v.key;
    keyBits.insert(k.size() * 8);
  }
  EXPECT_EQ(keyBits, (std::set<size_t>{128, 192, 256}));
}
