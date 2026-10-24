// RTP 헤더(parseRtp) · H.264/H.265 재조립(Depacketizer, PRD R23) — 카메라가 보내는 RTP 패킷열.
// 입력: [0] bit0 = 코덱(0 H.264 · 1 H.265), 그 뒤 (u16 길이 BE · RTP 패킷)* — 인터리브 프레임의 길이 16비트와 같다.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <span>

#include "nvrcore/nal.h"
#include "rtsp/depacketizer.h"

using namespace nvr::server::rtsp;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size < 1) return 0;
  const nvr::Codec codec = (data[0] & 1) ? nvr::Codec::H265 : nvr::Codec::H264;
  Depacketizer d(codec, {}, [&](AccessUnit&& au) {
    if (au.data.size() > kMaxAuBytes) std::abort();
    (void)nvr::nal::spsResolution(codec, d.paramSets().sps);
  });
  size_t i = 1;
  int64_t rx_us = 0;
  while (i + 2 <= size) {
    const size_t len = static_cast<size_t>(data[i]) << 8 | data[i + 1];
    i += 2;
    if (len > size - i) break;
    if (auto p = parseRtp(std::span<const uint8_t>(data + i, len))) d.push(*p, rx_us += 1000);
    i += len;
  }
  return 0;
}
