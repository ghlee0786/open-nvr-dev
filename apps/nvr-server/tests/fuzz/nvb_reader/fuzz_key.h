#pragma once
// nvb_reader 퍼징의 고정 DEK — 씨앗(corpus/seed.nvb)을 만든 make_seed.cpp 와 퍼징 대상이 같은 키를 쓴다.
// 시험 전용 값이다(운영 키가 아니다).
#include <cstdint>
#include <memory>

#include "nvrstore/block.h"

namespace nvr_fuzz {

inline constexpr uint64_t kKeyId = 42;

inline std::shared_ptr<const nvr::store::DataKey> fixedKey() {
  auto k = std::make_shared<nvr::store::DataKey>();
  k->key_id = kKeyId;
  k->suite = KC_SUITE_ARIA256_GCM;
  k->day = 20261024;
  k->dek = kcrypto::SecretBytes(32);
  for (int i = 0; i < 32; ++i) k->dek.data()[i] = static_cast<uint8_t>(0xA0 + i);
  return k;
}

}  // namespace nvr_fuzz
