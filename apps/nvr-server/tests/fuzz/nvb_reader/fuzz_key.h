#pragma once
// nvb_reader 퍼징의 고정 키 — 씨앗(corpus/seed.nvb)을 만든 make_seed.cpp 와 퍼징 대상이 같은 키를 쓴다.
// 시험 전용 값이다(운영 키가 아니다).
#include <cstdint>
#include <memory>

#include <kcrypto/aead_context.hpp>

namespace nvr_fuzz {

inline constexpr uint64_t kKeyId = 42;

inline std::unique_ptr<kcrypto::AeadContext> fixedAead() {
  uint8_t key[32];
  for (int i = 0; i < 32; ++i) key[i] = static_cast<uint8_t>(0xA0 + i);
  return std::make_unique<kcrypto::AeadContext>(KC_SUITE_ARIA256_GCM, key);
}

}  // namespace nvr_fuzz
