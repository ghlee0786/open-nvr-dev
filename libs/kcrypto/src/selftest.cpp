// 시동 · 수동 자가시험의 알고리즘별 KAT(PRD R1.2). 벡터 출처는 각 줄의 주석.
#include <cstring>
#include <vector>

#include <kcrypto/detail/aria.hpp>
#include <kcrypto/detail/gcm.hpp>
#include <kcrypto/detail/hmac.hpp>
#include <kcrypto/detail/hmac_drbg.hpp>
#include <kcrypto/detail/lea.hpp>
#include <kcrypto/detail/p256.hpp>
#include <kcrypto/detail/sha256.hpp>

#include "internal.h"

namespace kcrypto::internal {
namespace {

std::vector<uint8_t> unhex(const char* s) {
  auto nib = [](char c) { return c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10; };
  std::vector<uint8_t> v(std::strlen(s) / 2);
  for (size_t i = 0; i < v.size(); ++i) v[i] = static_cast<uint8_t>(nib(s[2 * i]) << 4 | nib(s[2 * i + 1]));
  return v;
}

// 주입(KC_INJECT_SELFTEST_KAT) 중이면 모든 비교를 틀린 것으로 본다.
bool same(const uint8_t* got, const std::vector<uint8_t>& want) {
  if (injected() == KC_INJECT_SELFTEST_KAT) return false;
  return std::memcmp(got, want.data(), want.size()) == 0;
}

template <class Cipher>
bool blockKat(const char* key, const char* pt, const char* ct) {
  const auto k = unhex(key), p = unhex(pt), c = unhex(ct);
  Cipher cipher;
  uint8_t out[16], back[16];
  if (!cipher.setKey(k.data(), k.size())) return false;
  cipher.encryptBlock(p.data(), out);
  cipher.decryptBlock(out, back);
  return same(out, c) && same(back, p);
}

template <class Cipher>
bool gcmKat(const char* key, const char* iv, const char* aad, const char* pt, const char* ct, const char* tag) {
  const auto k = unhex(key), n = unhex(iv), a = unhex(aad), p = unhex(pt), c = unhex(ct), t = unhex(tag);
  Gcm<Cipher> gcm;
  if (!gcm.setKey(k.data(), k.size())) return false;
  std::vector<uint8_t> out(p.size()), back(p.size());
  uint8_t tg[16];
  gcm.seal(n.data(), a.data(), a.size(), p.data(), p.size(), out.data(), tg);
  if (!same(out.data(), c) || !same(tg, t)) return false;
  if (!gcm.open(n.data(), a.data(), a.size(), c.data(), c.size(), back.data(), t.data()) || !same(back.data(), p))
    return false;
  tg[15] ^= 1;  // 태그 검증이 실제로 거부하는지
  return !gcm.open(n.data(), a.data(), a.size(), c.data(), c.size(), back.data(), tg);
}

// CAVP 형식: 인스턴스화 → (재시드) → 생성 → 생성, 두 번째 출력과 비교.
bool drbgKat(const char* ent, const char* nonce, const char* pers, const char* entReseed, const char* addlReseed,
             const char* addl1, const char* addl2, const char* want) {
  const auto e = unhex(ent), n = unhex(nonce), p = unhex(pers), a1 = unhex(addl1), a2 = unhex(addl2), w = unhex(want);
  HmacDrbg d;
  d.instantiate(e.data(), e.size(), n.data(), n.size(), p.data(), p.size());
  if (entReseed != nullptr) {
    const auto er = unhex(entReseed), ar = unhex(addlReseed);
    d.reseed(er.data(), er.size(), ar.data(), ar.size());
  }
  std::vector<uint8_t> out(w.size());
  return d.generate(out.data(), out.size(), a1.data(), a1.size()) &&
         d.generate(out.data(), out.size(), a2.data(), a2.size()) && same(out.data(), w);
}

// PRD R1.2 표의 KAT 1~14. 각 항목은 앞 항목의 결과와 관계없이 돌아 항목별 결과가 모두 남는다.
bool katAria128() {  // RFC 5794 부록 A.1
  return blockKat<Aria>("000102030405060708090a0b0c0d0e0f", "00112233445566778899aabbccddeeff",
                        "d718fbd6ab644c739da95f3be6451778");
}
bool katAria256() {  // RFC 5794 부록 A.3
  return blockKat<Aria>("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f",
                        "00112233445566778899aabbccddeeff", "f92bd7c79fb72e2f2b8f80c1972d24fc");
}
bool katLea128() {  // KCMVP 검증기준 V3.0
  return blockKat<Lea>("07ab6305b025d83f79addaa63ac8ad00", "f28ae3256aad23b415e028063b610c60",
                       "64d908fcb7ebfef90fd670106de7c7c5");
}
bool katLea256() {  // TTAK.KO-12.0223 예제
  return blockKat<Lea>("0f1e2d3c4b5a69788796a5b4c3d2e1f0f0e1d2c3b4a5968778695a4b3c2d1e0f",
                       "303132333435363738393a3b3c3d3e3f", "d651aff647b189c13a8900ca27f9e197");
}
bool katAria256Gcm() {  // RFC 8269 A.2.2
  return gcmKat<Aria>(
      "0c5ffd37a11edc42c325287fc0604f2e3e8cd5671a00fe3216aa5eb105783b54", "000020e8f5eb00000000315e",
      "8008315ebf2e6fe020e8f5eb",
      "f57af5fd4ae19562976ec57a5a7ad55a5af5c5e5c5fdf5c55ad57a4a7272d57262e9729566ed66e97ac54a4a5a7ad5e1"
      "5ae5fdd5fd5ac5d56ae56ad5c572d54ae54ac55a956afd6aed5a4ac562957a9516991691d572fd14e97ae962ed7a9f4a"
      "955af572e162f57a956666e17ae1f54a95f566d54a66e16e4afd6a9f7ae1c5c55ae5d56afde916c5e94a6ec56695e14a"
      "fde1148416e94ad57ac5146ed59d1cc5",
      "6f9e4bcbc8c85fc0128fb1e4a0a20cb9932ff74581f54fc013dd054b19f99371425b352d97d3f337b90b63d1b082adee"
      "ea9d2d7391897d591b985e55fb50cb5350cf7d38dc27dda127c078a149c8eb98083d66363a46e3726af217d3a00275ad"
      "5bf772c7610ea4c23006878f0ee69a8397703169a419303f40b72e4573714d19e2697df61e7c7252e5abc6bade876ac4"
      "961bfac4d5e867afca351a48aed52822",
      "e210d6ced2cf430ff841472915e7ef48");
}
bool katLea128Gcm() {  // KCMVP 검증기준 V3.0
  return gcmKat<Lea>("070c3c1f8dad001eeeb3b7e228b4edd5", "cf80826c545707fb875a6acd",
                     "5b40d674e94ad55eb879b8a93cfe38389cf25d07b9479fbb6bff4c7e0d9b29093dd75c02",
                     "dd9489895d163c0e3d6f8765cd3bec1c388e7c0cc02b412e4bf7dab01fad6548ead2a2c905ec54f4f9efeb9043f861bd"
                     "543d6285dc44afb44854c4e9892ab9ee18ec66453763ca037964aee2848f8591",
                     "b6342e3528a03430f3982537c8b6a184e9799e80c0875ba49a0c9300083f51256d739d34a2633e5b475394f81c78646d"
                     "3a96dd11ef235bd4758f6c6f97ea0b89e98bfb8a99664e33170a63c4fe5ca3f8",
                     "87af9d1bd0208c0d42cb7788dd3fe2db");
}
bool katSha256() {  // FIPS 180-4 예제 "abc"
  uint8_t d[32];
  Sha256::hash(reinterpret_cast<const uint8_t*>("abc"), 3, d);
  return same(d, unhex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
}
bool katHmacSha256() {  // RFC 4231 Test Case 2
  uint8_t m[32];
  const char* data = "what do ya want for nothing?";
  Hmac::compute(reinterpret_cast<const uint8_t*>("Jefe"), 4, reinterpret_cast<const uint8_t*>(data), std::strlen(data),
                m);
  return same(m, unhex("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
}
bool katDrbgNoReseed() {  // NIST CAVP HMAC_DRBG.rsp [SHA-256] no_reseed COUNT 0
  return drbgKat("ca851911349384bffe89de1cbdc46e6831e44d34a4fb935ee285dd14b71a7488", "659ba96c601dc69fc902940805ec0ca8",
                 "", nullptr, nullptr, "", "",
                 "e528e9abf2dece54d47c7e75e5fe302149f817ea9fb4bee6f4199697d04d5b89d54fbb978a15b5c443c9ec21036d2460"
                 "b6f73ebad0dc2aba6e624abf07745bc107694bb7547bb0995f70de25d6b29e2d3011bb19d27676c07162c8b5ccde0668"
                 "961df86803482cb37ed6d5c0bb8d50cf1f50d476aa0458bdaba806f48be9dcb8");
}
bool katDrbgReseed() {  // NIST CAVP HMAC_DRBG.rsp [SHA-256] pr_false(pers·addl 256) COUNT 0
  return drbgKat("cdb0d9117cc6dbc9ef9dcb06a97579841d72dc18b2d46a1cb61e314012bdf416", "d0c0d01d156016d0eb6b7e9c7c3c8da8",
                 "6f0fb9eab3f9ea7ab0a719bfa879bf0aaed683307fda0c6d73ce018b6e34faaa",
                 "8ec6f7d5a8e2e88f43986f70b86e050d07c84b931bcf18e601c5a3eee3064c82",
                 "1ab4ca9014fa98a55938316de8ba5a68c629b0741bdd058c4d70c91cda5099b3",
                 "16e2d0721b58d839a122852abd3bf2c942a31c84d82fca74211871880d7162ff",
                 "53686f042a7b087d5d2eca0d2a96de131f275ed7151189f7ca52deaa78b79fb2",
                 "dda04a2ca7b8147af1548f5d086591ca4fd951a345ce52b3cd49d47e84aa31a183e31fbc42a1ff1d95afec7143c8008c"
                 "97bc2a9c091df0a763848391f68cb4a366ad89857ac725a53b303ddea767be8dc5f605b1b95f6d24c9f06be65a973a08"
                 "9320b3cc42569dcfd4b92b62a993785b0301b3fc452445656fce22664827b88f");
}
bool katPbkdf2() {  // RFC 7914 §11: P = "passwd", S = "salt", c = 1, dkLen = 64
  uint8_t dk[64];
  pbkdf2Sha256(reinterpret_cast<const uint8_t*>("passwd"), 6, reinterpret_cast<const uint8_t*>("salt"), 4, 1, dk,
               sizeof(dk));
  return same(dk, unhex("55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"
                        "49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783"));
}
// NIST CAVP KBKDF800-108 KDFCTR_gen.rsp [PRF=HMAC_SHA256][CTRLOCATION=BEFORE_FIXED][RLEN=32_BITS] COUNT=0
bool katKbkdf() {
  const auto ki = unhex("dd1d91b7d90b2bd3138533ce92b272fbf8a369316aefe242e659cc0ae238afe0");
  const auto fixed = unhex(
      "01322b96b30acd197979444e468e1c5c6859bf1b1cf951b7e725303e237e46b864a145fab25e517b08f8683d0315bb2911d80a0e8a"
      "ba17f3b413faac");
  uint8_t ko[16];
  kbkdfHmacSha256Fixed(ki.data(), ki.size(), fixed.data(), fixed.size(), ko, sizeof(ko));
  return same(ko, unhex("10621342bfb0fd40046c0e29f2cfdbf0"));
}
// NIST CAVP KAS_ECC_CDH_PrimitiveTest.txt [P-256] COUNT = 0 — 공개키 유도(QIUT = dIUT·G)와 공유 비밀(ZIUT),
// 곡선 밖의 상대 공개키 거부
bool katEcdh() {
  const auto d = unhex("7d7dc5f71eb29ddaf80d6214632eeae03d9058af1fb6d22ed80badb62bc1a534");
  auto peer = unhex(
      "04700c48f77f56584c5cc632ca65640db91b6bacce3a4df6b42ce7cc838833d287db71e509e3fd9b060ddb20ba5c51dcc5948d46fb"
      "f640dfe0441782cab85fa4ac");
  uint8_t pub[65], z[32];
  const bool ok = p256::publicKey(d.data(), pub) &&
                  same(pub, unhex("04ead218590119e8876b29146ff89ca61770c4edbbf97d38ce385ed281d8a6b23028af61281fd3"
                                  "5e2fa7002523acc85a429cb06ee6648325389f59edfce1405141")) &&
                  p256::sharedSecret(d.data(), peer.data(), z) &&
                  same(z, unhex("46fc62106420ff012e54a434fbdd2d25ccc5852060561e68040dd7778997bd7b"));
  peer[64] ^= 1;
  return ok && !p256::sharedSecret(d.data(), peer.data(), z);
}
// NIST CAVP 186-3ecdsatestvectors SigVer.rsp [P-256,SHA-256] 넷째 벡터(Result = P) — 정상 서명 수락,
// 해시 · r 을 1비트 바꾼 것과 곡선 밖 공개키 거부
bool katEcdsa() {
  const auto msg = unhex(
      "e1130af6a38ccb412a9c8d13e15dbfc9e69a16385af3c3f1e5da954fd5e7c45fd75e2b8c36699228e92840c0562fbf3772f07e17f1ad"
      "d56588dd45f7450e1217ad239922dd9c32695dc71ff2424ca0dec1321aa47064a044b7fe3c2b97d03ce470a592304c5ef21eed9f93da"
      "56bb232d1eeb0035f9bf0dfafdcc4606272b20a3");
  auto pub = unhex(
      "04e424dc61d4bb3cb7ef4344a7f8957a0c5134e16f7a67c074f82e6e12f49abf3c970eed7aa2bc48651545949de1dddaf0127e5965ac"
      "85d1243d6f60e7dfaee927");
  auto sig = unhex(
      "bf96b99aa49c705c910be33142017c642ff540c76349b9dab72f981fd9347f4f17c55095819089c2e03b9cd415abdf12444e323075d9"
      "8f31920b9e0f57ec871c");
  uint8_t h[32];
  Sha256::hash(msg.data(), msg.size(), h);
  // 주입(KC_INJECT_SELFTEST_KAT) 중이면 수락을 틀린 것으로 본다(다른 KAT 의 same() 과 같은 뜻).
  bool ok = p256::ecdsaVerify(pub.data(), h, sig.data()) && injected() != KC_INJECT_SELFTEST_KAT;
  h[31] ^= 1;
  ok = ok && !p256::ecdsaVerify(pub.data(), h, sig.data());
  h[31] ^= 1;
  sig[0] ^= 1;
  ok = ok && !p256::ecdsaVerify(pub.data(), h, sig.data());
  sig[0] ^= 1;
  pub[64] ^= 1;
  return ok && !p256::ecdsaVerify(pub.data(), h, sig.data());
}

using KatFn = bool (*)();
constexpr KatFn kKats[kKatCount] = {katAria128,    katAria256,      katLea128,     katLea256,  katAria256Gcm,
                                    katLea128Gcm,  katSha256,       katHmacSha256, katDrbgNoReseed,
                                    katDrbgReseed, katPbkdf2,       katKbkdf,      katEcdh,    katEcdsa};

}  // namespace

const char* const kKatNames[kKatCount] = {"ARIA-128",           "ARIA-256",          "LEA-128",     "LEA-256",
                                          "ARIA-256-GCM",       "LEA-128-GCM",       "SHA-256",     "HMAC-SHA256",
                                          "HMAC_DRBG",          "HMAC_DRBG-reseed",  "PBKDF2-HMAC-SHA256",
                                          "KBKDF-HMAC-SHA256",  "ECDH-P256",         "ECDSA-P256"};

bool runKats(int results[kKatCount], std::string& why) {
  std::string failed;
  for (size_t i = 0; i < kKatCount; ++i) {
    const bool ok = kKats[i]();
    results[i] = ok ? 1 : 0;
    if (!ok) failed += (failed.empty() ? "" : ", ") + std::string(kKatNames[i]);
  }
  if (failed.empty()) return true;
  why = "자가시험 실패: KAT " + failed;
  return false;
}

}  // namespace kcrypto::internal
