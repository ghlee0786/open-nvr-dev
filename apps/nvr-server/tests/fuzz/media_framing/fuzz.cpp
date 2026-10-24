// Media 프레이밍 Decoder · decodeFrame · 제어 JSON(PRD R13 · R13.4 · R23) — 클라이언트가 보내는(인증 전 HELLO 포함)
// 그리고 서버가 보내는 바이트.
// 입력: [0] bit0-1 = payload 상한(0 인증 전 4 KiB · 1 인증 뒤 C→S 64 KiB · 2·3 S→C 16 MiB), [1] = 나눠 넣을 조각 크기(0 이면
// 한 번에), 그 뒤가 스트림이다.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "nvrcore/media_protocol.h"

using namespace nvr::media;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size < 2) return 0;
  static constexpr uint32_t kLimits[] = {kMaxPreAuthPayload, kMaxC2SPayload, kMaxS2CPayload, kMaxS2CPayload};
  const uint32_t limit = kLimits[data[0] & 3];
  const size_t chunk = data[1] ? data[1] : size;
  Decoder dec;
  dec.setMaxPayload(limit);
  for (size_t i = 2; i < size && !dec.failed(); i += chunk) {
    dec.feed(data + i, std::min(chunk, size - i));
    while (auto m = dec.next()) {
      if (m->payload.size() > limit) std::abort();
      if (m->header.type == MsgType::Frame) {
        if (auto fr = decodeFrame(m->header, m->payload)) (void)fr->second.size();
      } else {
        (void)m->json();
      }
    }
  }
  return 0;
}
