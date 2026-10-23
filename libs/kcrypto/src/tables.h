// kcrypto 내부 상수 표. 모두 tables.cpp 한 곳에 두어 무결성 시험이 같은 바이트를 HMAC 한다.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace kcrypto::tables {

using ByteTable = std::array<uint8_t, 256>;
using WordTable = std::array<uint32_t, 256>;

// ARIA S-box SB1..SB4 (RFC 5794 2.4.2).
extern const std::array<ByteTable, 4> kAriaSb;
// 치환층 + 확산층 앞부분(워드 안 3바이트 XOR)을 합친 표. [바이트 위치 0..3][입력].
// 위치 p 의 입력 바이트 s=SB(x) 를 그 워드의 p 를 뺀 나머지 세 바이트에 둔다(빅 엔디언 워드).
extern const std::array<WordTable, 4> kAriaT1;  // 홀수 라운드(SL1: SB1 SB2 SB3 SB4)
extern const std::array<WordTable, 4> kAriaT2;  // 짝수 라운드(SL2: SB3 SB4 SB1 SB2)
// ARIA 키 스케줄 상수 C1 · C2 · C3 (빅 엔디언 워드 4개씩).
extern const std::array<std::array<uint32_t, 4>, 3> kAriaC;

// LEA 키 스케줄 상수 δ[0..7] (TTAK.KO-12.0223).
extern const std::array<uint32_t, 8> kLeaDelta;

// SHA-256 라운드 상수 K[0..63] (FIPS 180-4 4.2.2).
extern const std::array<uint32_t, 64> kSha256K;

// GHASH 8비트 표 방식에서 Z·x^8 할 때 밀려난 바이트의 감산 값(상위 16비트).
extern const std::array<uint16_t, 256> kGhashReduce;

// 무결성 시험 대상 영역(위 표 전부).
struct Region {
  const void* p;
  size_t n;
};
extern const std::array<Region, 7> kIntegrityRegions;

}  // namespace kcrypto::tables
