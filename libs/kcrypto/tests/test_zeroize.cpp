// CSP 제로화(PRD R1.2 · R17.2): 키 스케줄 · GHASH 표 · DRBG 상태 · HMAC 내부 패드 상태가 해제(소멸자)와
// clear() 때 실제로 0 이 되는지 객체 메모리 패턴으로 확인한다.
#include <gtest/gtest.h>

#include <new>

#include <kcrypto/detail/aria.hpp>
#include <kcrypto/detail/gcm.hpp>
#include <kcrypto/detail/hmac.hpp>
#include <kcrypto/detail/hmac_drbg.hpp>
#include <kcrypto/detail/lea.hpp>
#include <kcrypto/detail/sha256.hpp>

namespace {

const uint8_t kKey[32] = {0x0f, 0x1e, 0x2d, 0x3c, 0x4b, 0x5a, 0x69, 0x78, 0x87, 0x96, 0xa5,
                          0xb4, 0xc3, 0xd2, 0xe1, 0xf0, 0xf0, 0xe1, 0xd2, 0xc3, 0xb4, 0xa5,
                          0x96, 0x87, 0x78, 0x69, 0x5a, 0x4b, 0x3c, 0x2d, 0x1e, 0x0f};

size_t nonZero(const unsigned char* p, size_t n) {
  const volatile unsigned char* q = p;  // 컴파일러가 "죽은 객체" 읽기를 접지 못하게
  size_t c = 0;
  for (size_t i = 0; i < n; ++i) c += q[i] != 0;
  return c;
}

// 0 으로 채운 저장소에 객체를 만들고 비밀을 넣은 뒤, 해제 경로(release)를 거치면 저장소가 전부 0 인지.
template <class T, class Init, class Release>
void expectWiped(const char* what, Init init, Release release) {
  alignas(T) unsigned char storage[sizeof(T)] = {};
  T* obj = new (storage) T();
  init(*obj);
  EXPECT_GT(nonZero(storage, sizeof(T)), 16u) << what << ": 비밀이 들어가지 않았다(시험이 무의미)";
  release(obj);
  EXPECT_EQ(nonZero(storage, sizeof(T)), 0u) << what;
}

template <class T, class Init>
void expectWipedBoth(const char* what, Init init) {
  expectWiped<T>(what, init, [](T* o) { o->~T(); });
  // clear() 만 부른 경우 — 이 객체들은 힙 자원이 없어 소멸자를 따로 부르지 않아도 된다.
  expectWiped<T>(what, init, [](T* o) { o->clear(); });
}

}  // namespace

TEST(Zeroize, AriaKeySchedule) {
  expectWipedBoth<kcrypto::Aria>("Aria", [](kcrypto::Aria& a) { ASSERT_TRUE(a.setKey(kKey, 32)); });
}

TEST(Zeroize, LeaKeySchedule) {
  expectWipedBoth<kcrypto::Lea>("Lea", [](kcrypto::Lea& l) { ASSERT_TRUE(l.setKey(kKey, 32)); });
}

TEST(Zeroize, GhashTable) {
  expectWipedBoth<kcrypto::Ghash>("Ghash", [](kcrypto::Ghash& g) { g.init(kKey, false); });
}

TEST(Zeroize, GcmContexts) {
  expectWipedBoth<kcrypto::Gcm<kcrypto::Aria>>("Gcm<Aria>",
                                                [](kcrypto::Gcm<kcrypto::Aria>& g) { ASSERT_TRUE(g.setKey(kKey, 32)); });
  expectWipedBoth<kcrypto::Gcm<kcrypto::Lea>>("Gcm<Lea>",
                                               [](kcrypto::Gcm<kcrypto::Lea>& g) { ASSERT_TRUE(g.setKey(kKey, 16)); });
}

TEST(Zeroize, Sha256State) {
  expectWipedBoth<kcrypto::Sha256>("Sha256", [](kcrypto::Sha256& s) { s.update(kKey, 20); });
}

TEST(Zeroize, HmacInnerOuterPadStates) {
  expectWipedBoth<kcrypto::Hmac>("Hmac", [](kcrypto::Hmac& h) {
    h.setKey(kKey, 32);
    h.update(kKey, 5);
  });
}

TEST(Zeroize, HmacDrbgState) {
  expectWipedBoth<kcrypto::HmacDrbg>("HmacDrbg", [](kcrypto::HmacDrbg& d) {
    d.instantiate(kKey, 32, kKey, 16, nullptr, 0);
    uint8_t out[32];
    ASSERT_TRUE(d.generate(out, sizeof(out)));
  });
}
