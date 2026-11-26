// Media HELLO · OPEN_LIVE · OPEN_PLAYBACK 제어 JSON 처리(media_request.cpp — PRD R13 · R23).
// 입력: [0] bit0 = 0 이면 인증 전(HELLO 만, payload 4 KiB) · 1 이면 인증 뒤(C→S 64 KiB), [1] = 나눠 넣을 조각 크기(0 이면 한 번에),
// 그 뒤가 클라이언트 → 서버 스트림이다. 서버(Connection::handle)처럼 json::exception 만 bad_request 로 받고 나머지는 충돌로 본다.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "media/media_request.h"
#include "nvrcore/media_protocol.h"

using namespace nvr::server::media;
using nlohmann::json;
namespace proto = nvr::media;

namespace {

void handle(const proto::Message& m, bool authed) {
  const json j = m.json();
  try {
    if (!authed) {
      if (m.header.type != proto::MsgType::Hello) return;
      if (const auto h = parseHello(j, 1); h && h->ticket && h->token) std::abort();  // 티켓이 있으면 토큰은 보지 않는다
      return;
    }
    if (m.header.type == proto::MsgType::OpenLive) {
      const auto r = parseOpenLive(j);
      if (r.shapeOk() && r.tile_px) (void)r.tile_px->value("h", 0);
    } else if (m.header.type == proto::MsgType::OpenPlayback) {
      const auto r = parseOpenPlayback(j);
      if (r.tickets && r.tickets->is_object())
        for (const auto& cam : r.cameras) (void)r.tickets->find(cam.c_str());
    }
  } catch (const json::exception&) {
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size < 2) return 0;
  const bool authed = data[0] & 1;
  const size_t chunk = data[1] ? data[1] : size;
  proto::Decoder dec;
  dec.setMaxPayload(authed ? proto::kMaxC2SPayload : proto::kMaxPreAuthPayload);
  for (size_t i = 2; i < size && !dec.failed(); i += chunk) {
    dec.feed(data + i, std::min(chunk, size - i));
    while (auto m = dec.next()) handle(*m, authed);
  }
  return 0;
}
