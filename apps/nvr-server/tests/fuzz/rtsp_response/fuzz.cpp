// RTSP 응답 · 인터리브 프레임이 섞인 TCP 스트림(StreamParser, PRD R23) — 카메라가 보내는 바이트.
// 입력을 반으로 나눠 넣어 부분 수신 경로도 지나고, 받은 응답의 WWW-Authenticate 는 인증 도전 파서에 넘긴다.
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "rtsp/auth.h"
#include "rtsp/rtsp_message.h"

using namespace nvr::server::rtsp;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  StreamParser p;
  auto drain = [&] {
    for (;;) {
      switch (p.next()) {
        case StreamParser::Item::Message: {
          const RtspMessage& m = p.message();
          if (m.headers.size() > kMaxRtspHeaders || m.body.size() > kMaxRtspBody) std::abort();
          (void)m.cseq();
          auto offered = parseChallenges(m.headerAll("WWW-Authenticate"));
          (void)chooseChallenge(offered, true);
          break;
        }
        case StreamParser::Item::Interleaved:
          if (p.payload().size() > 0xFFFF) std::abort();
          break;
        default:
          return;
      }
    }
  };
  const size_t half = size / 2;
  p.feed(data, half);
  drain();
  p.feed(data + half, size - half);
  drain();
  return 0;
}
