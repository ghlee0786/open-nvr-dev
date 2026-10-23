#pragma once
// nvrstore 시험 공용: kc_init · 임시 폴더 · 합성 H.264 프레임 · 시험 파일 만들기.
#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <random>
#include <vector>

#include <kcrypto/aead_context.hpp>
#include <kcrypto/kcrypto.h>

#include "nvrstore/block.h"
#include "support/test_support.h"

namespace nvr::store::test {

class StoreTest : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_EQ(kc_init(), KC_OK) << kc_last_error(); }
  nvr::test::TempDir tmp_;
};

inline std::unique_ptr<kcrypto::AeadContext> makeAead(kc_suite suite, uint8_t seed = 1) {
  uint8_t key[32];
  for (int i = 0; i < 32; ++i) key[i] = static_cast<uint8_t>(seed * 31 + i);
  return std::make_unique<kcrypto::AeadContext>(suite, key);
}

inline const std::vector<uint8_t> kParams = {0, 0, 0, 1, 0x67, 0x42, 0x00, 0x1e, 0xab, 0, 0, 0, 1, 0x68, 0xce, 0x38, 0x80};

// key 면 SPS · PPS · IDR, 아니면 non-IDR 슬라이스. 본문은 0 이 없는 바이트라 가짜 시작 코드가 생기지 않는다.
inline nvr::Frame makeFrame(std::mt19937& rng, int64_t ts_us, bool key) {
  nvr::Frame f;
  f.ts_us = ts_us;
  f.key = key;
  f.codec = nvr::Codec::H264;
  std::uniform_int_distribution<int> len(100, key ? 6000 : 1500), byte(1, 255);
  if (key) f.data = kParams;
  const uint8_t head[] = {0, 0, 0, 1, static_cast<uint8_t>(key ? 0x65 : 0x41)};
  f.data.insert(f.data.end(), head, head + sizeof head);
  for (int i = len(rng); i > 0; --i) f.data.push_back(static_cast<uint8_t>(byte(rng)));
  return f;
}

struct WrittenFile {
  FileHeaderInfo header;
  std::vector<nvr::Frame> frames;            // 쓴 순서
  std::vector<RecordLocation> locations;     // frames 와 같은 순서
  std::vector<int> frame_seg;                // 프레임이 속한 세그먼트 번호
  std::vector<SegmentSummary> segments;
};

// 30fps · GOP 30 으로 segments 개의 세그먼트에 frames_per_seg 개씩 쓴다. 몇 프레임에는 DISCONTINUITY 를 세운다.
inline WrittenFile writeTestFile(const std::filesystem::path& path, kcrypto::AeadContext* aead, int segments = 3,
                                 int frames_per_seg = 100, uint32_t seed = 7) {
  WrittenFile w;
  w.header.camera = *nvr::Uuid::parse("0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10");
  w.header.file_id = 0x0102030405060708ull;
  w.header.key_id = 42;
  w.header.created_us = 1'792'000'000'000'000;
  w.header.stream = 0;
  w.header.node = *nvr::Uuid::parse("11111111-2222-4333-8444-555555555555");
  w.header.cipher_suite = aead ? static_cast<uint16_t>(aead->suite()) : 0;
  std::mt19937 rng(seed);
  BlockWriter writer(path, w.header, aead);
  int64_t ts = w.header.created_us;
  for (int s = 0; s < segments; ++s) {
    writer.beginSegment(SegmentInfo{ts, nvr::Codec::H264, 1920, 1080, 30, kParams});
    for (int i = 0; i < frames_per_seg; ++i) {
      nvr::Frame f = makeFrame(rng, ts, i % 30 == 0);
      f.discontinuity = (i == 45);
      w.locations.push_back(writer.writeFrame(f));
      w.frames.push_back(std::move(f));
      w.frame_seg.push_back(s);
      ts += 33'333;
    }
    w.segments.push_back(writer.endSegment());
  }
  writer.close();
  return w;
}

}  // namespace nvr::store::test
