// DESCRIBE 응답 본문 SDP(parseSdp, PRD R23) — 파라미터셋은 SPS 해상도 파서(nvrcore nal)까지 넘긴다.
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

#include "nvrcore/nal.h"
#include "rtsp/sdp.h"

using namespace nvr::server::rtsp;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  auto s = parseSdp(std::string_view(reinterpret_cast<const char*>(data), size));
  if (!s) return 0;
  if (s->media.size() > kMaxSdpMedia) std::abort();
  for (const auto& m : s->media) {
    auto ps = m.paramSets();
    if (ps.vps.size() + ps.sps.size() + ps.pps.size() > kMaxSdpParamSetsTotal) std::abort();
    if (m.codec() == nvr::Codec::H264 || m.codec() == nvr::Codec::H265) {
      (void)ps.complete(m.codec());
      (void)nvr::nal::spsResolution(m.codec(), ps.sps);
    }
    (void)resolveControl("rtsp://192.0.2.1:554/stream/", m.control);
  }
  (void)resolveControl("rtsp://192.0.2.1:554/stream", s->control);
  (void)s->video();
  return 0;
}
