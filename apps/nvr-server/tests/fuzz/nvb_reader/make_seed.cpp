// nvb_reader 의 씨앗(corpus/seed.nvb)을 만든다: 고정 키 · 세그먼트 2개(키프레임 + P 프레임 몇 개).
// 작게 만든다 — 변이 한 번이 파일 전체를 다시 쓰므로 씨앗이 크면 퍼징이 느려진다.
//   fuzz_nvb_make_seed <출력 경로>   (출력 파일이 있으면 지우고 다시 만든다)
#include <kcrypto/kcrypto.h>

#include <cstdio>
#include <exception>
#include <filesystem>

#include "fuzz_key.h"
#include "nvrstore/block.h"

using namespace nvr::store;

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "사용법: %s <seed.nvb>\n", argv[0]);
    return 2;
  }
  if (kc_init() != KC_OK) {
    std::fprintf(stderr, "kc_init 실패: %s\n", kc_last_error());
    return 1;
  }
  try {
    std::filesystem::remove(argv[1]);
    auto aead = nvr_fuzz::fixedAead();
    FileHeaderInfo h;
    h.camera = *nvr::Uuid::parse("0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10");
    h.node = *nvr::Uuid::parse("11111111-2222-4333-8444-555555555555");
    h.file_id = 1;
    h.key_id = nvr_fuzz::kKeyId;
    h.created_us = 1'792'800'000'000'000;
    h.cipher_suite = static_cast<uint16_t>(aead->suite());
    BlockWriter w(argv[1], h, aead.get(), FsyncPolicy::None);
    const std::vector<uint8_t> params = {0, 0, 0, 1, 0x67, 0x42, 0x00, 0x1e, 0xab, 0, 0, 0, 1, 0x68, 0xce, 0x38, 0x80};
    int64_t ts = h.created_us;
    for (int s = 0; s < 2; ++s) {
      w.beginSegment(SegmentInfo{ts, nvr::Codec::H264, 640, 360, 30, params});
      for (int i = 0; i < 4; ++i, ts += 33'333) {
        nvr::Frame f;
        f.ts_us = ts;
        f.key = i == 0;
        f.codec = nvr::Codec::H264;
        f.discontinuity = s == 1 && i == 0;
        if (f.key) f.data = params;
        f.data.insert(f.data.end(), {0, 0, 0, 1, static_cast<uint8_t>(f.key ? 0x65 : 0x41)});
        for (int b = 0; b < 40; ++b) f.data.push_back(static_cast<uint8_t>(1 + (b * 37 + i) % 255));
        w.writeFrame(f);
      }
      w.endSegment();
    }
    w.close();
  } catch (const std::exception& e) {
    std::fprintf(stderr, "실패: %s\n", e.what());
    return 1;
  }
  return 0;
}
