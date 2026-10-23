#include <gtest/gtest.h>

#include <string>

#include <kcrypto/detail/hmac.hpp>
#include <kcrypto/detail/sha256.hpp>
#include <kcrypto/kcrypto.h>

#include "test_util.hpp"

using kctest::bytes;
using kctest::hex;
using kctest::toHex;

namespace {

std::string sha(const std::vector<uint8_t>& m) {
  uint8_t d[32];
  kcrypto::Sha256::hash(m.data(), m.size(), d);
  return toHex(d, 32);
}

}  // namespace

// FIPS 180-4 예제(NIST CSRC "SHA256.pdf" · "SHA2_Additional.pdf")
TEST(Sha256, Fips180Examples) {
  EXPECT_EQ(sha(bytes("abc")), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  EXPECT_EQ(sha(bytes("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  EXPECT_EQ(sha({}), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

TEST(Sha256, MillionA) {
  const std::vector<uint8_t> m(1000000, 'a');
  EXPECT_EQ(sha(m), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
  // 경계가 어긋나는 조각으로 나눠 넣어도 같다.
  kcrypto::Sha256 s;
  for (size_t off = 0, step = 1; off < m.size(); off += step, step = step % 131 + 7)
    s.update(m.data() + off, std::min(step, m.size() - off));
  uint8_t d[32];
  s.final(d);
  EXPECT_EQ(toHex(d, 32), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST(Sha256, CApi) {
  ASSERT_EQ(kc_init(), KC_OK);
  uint8_t d[32];
  const auto m = bytes("abc");
  ASSERT_EQ(kc_sha256(m.data(), m.size(), d), KC_OK);
  EXPECT_EQ(toHex(d, 32), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  EXPECT_EQ(kc_sha256(nullptr, 0, d), KC_OK);
  EXPECT_EQ(kc_sha256(nullptr, 1, d), KC_ERR_PARAM);
}

// RFC 4231 4.2 ~ 4.8 (Test Case 5 는 128비트로 자른 값)
TEST(HmacSha256, Rfc4231) {
  struct Case {
    std::vector<uint8_t> key, data;
    const char* mac;
  };
  const std::vector<uint8_t> k131(131, 0xaa);
  const Case cases[] = {
      {std::vector<uint8_t>(20, 0x0b), bytes("Hi There"),
       "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"},
      {bytes("Jefe"), bytes("what do ya want for nothing?"),
       "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"},
      {std::vector<uint8_t>(20, 0xaa), std::vector<uint8_t>(50, 0xdd),
       "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe"},
      {hex("0102030405060708090a0b0c0d0e0f10111213141516171819"), std::vector<uint8_t>(50, 0xcd),
       "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b"},
      {std::vector<uint8_t>(20, 0x0c), bytes("Test With Truncation"), "a3b6167473100ee06e0c796c2955552b"},
      {k131, bytes("Test Using Larger Than Block-Size Key - Hash Key First"),
       "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"},
      {k131,
       bytes("This is a test using a larger than block-size key and a larger than block-size data. The key needs "
             "to be hashed before being used by the HMAC algorithm."),
       "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2"},
  };
  ASSERT_EQ(kc_init(), KC_OK);
  for (const auto& c : cases) {
    uint8_t m[32];
    kcrypto::Hmac::compute(c.key.data(), c.key.size(), c.data.data(), c.data.size(), m);
    const size_t n = std::strlen(c.mac) / 2;
    EXPECT_EQ(toHex(m, n), c.mac);
    ASSERT_EQ(kc_hmac_sha256(c.key.data(), c.key.size(), c.data.data(), c.data.size(), m), KC_OK);
    EXPECT_EQ(toHex(m, n), c.mac);
  }
}

// RFC 7914 §11 PBKDF2-HMAC-SHA-256 두 벡터
TEST(Pbkdf2Sha256, Rfc7914) {
  ASSERT_EQ(kc_init(), KC_OK);
  struct Case {
    const char *pw, *salt;
    uint32_t iter;
    const char* dk;
  };
  const Case cases[] = {
      {"passwd", "salt", 1,
       "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc49ca9cccf179b645991664b39d77ef317c71b845b1e30b"
       "d509112041d3a19783"},
      {"Password", "NaCl", 80000,
       "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56a1d425a1225833549adb841b51c9b3176a272bdebba1d0"
       "78478f62b397f33c8d"},
  };
  for (const auto& c : cases) {
    const auto pw = bytes(c.pw), salt = bytes(c.salt);
    std::vector<uint8_t> dk(64);
    ASSERT_EQ(kc_pbkdf2_sha256(pw.data(), pw.size(), salt.data(), salt.size(), c.iter, dk.data(), dk.size()), KC_OK);
    EXPECT_EQ(toHex(dk), c.dk);
    // 블록 경계가 아닌 길이도 앞부분이 같다.
    std::vector<uint8_t> part(40);
    kcrypto::pbkdf2Sha256(pw.data(), pw.size(), salt.data(), salt.size(), c.iter, part.data(), part.size());
    EXPECT_EQ(toHex(part), std::string(c.dk).substr(0, 80));
  }
  uint8_t out[32];
  EXPECT_EQ(kc_pbkdf2_sha256(nullptr, 0, nullptr, 0, 0, out, sizeof(out)), KC_ERR_PARAM);
}
