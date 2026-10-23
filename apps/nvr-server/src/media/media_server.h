#pragma once
// Media 프로토콜 서버(계약 8, PRD R13). asio TCP 로 자기 스레드에서 돈다.
//   HELLO 토큰 검증 → OPEN_LIVE(LiveHub 구독) · OPEN_PLAYBACK(재생 세션) · CONTROL · CLOSE · PING/PONG.
//   권한은 요청마다 카메라별로 본다(LIVE · PLAYBACK · 재생 시간 제한). HELLO 가 미디어 티켓이면 티켓의
//   cam · ops · from/to 로 판정한다(PRD R19.5).
//   라이브 FRAME 은 메시지 헤더 flags bit0(kMsgFlagFrameTimes)를 세우고 payload 의 16B 메타 뒤에
//   i64 rx_us(허브 도착) · i64 tx_us(소켓 송신 직전)를 싣는다(PRD R18 측정). 재생 FRAME 은 그대로다.
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>

#include "auth/auth.h"
#include "live/ladder.h"
#include "live/live_hub.h"
#include "media/ticket.h"
#include "nvrcore/media_protocol.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"

namespace nvr::server::media {

inline constexpr uint8_t kMsgFlagFrameTimes = 1;  // FRAME 헤더 flags bit0: rx_us · tx_us 확장
inline constexpr uint32_t kFrameCatchUp = 16;     // frame_flags bit4: GOP 캐시의 오래된 프레임(디코딩만, 표시 안 함)

struct DecodedFrame {
  nvr::media::FrameMeta meta;
  std::optional<std::pair<int64_t, int64_t>> times;  // (rx_us, tx_us)
  std::span<const uint8_t> data;                      // Annex-B
};
// FRAME 메시지를 나눈다(확장이 있으면 시각을 꺼내고 data 는 Annex-B 만). 짧으면 nullopt.
std::optional<DecodedFrame> decodeFrameMessage(const nvr::media::Message& m);

struct MediaDeps {
  auth::AuthService& auth;
  auth::PermissionEvaluator& perms;
  live::LiveHub& live;
  nvr::store::RecIndex& index;
  nvr::store::KeyRing& keys;
  // 계약 밖 확장 — 없으면 티켓 HELLO 는 unauthorized, tile_px 는 무시(auto=sub)한다.
  ITicketKeys* tickets = nullptr;
  live::ILadderSource* ladder = nullptr;
};

// 라이브 프레임의 서버 내부 지연(tx_us − rx_us, catch_up 제외) 최근 표본의 분포
struct LatencyStats {
  size_t count = 0;
  int64_t p50_us = 0, p99_us = 0, max_us = 0;
};

class MediaServer {
 public:
  explicit MediaServer(MediaDeps deps);
  ~MediaServer();
  MediaServer(const MediaServer&) = delete;
  MediaServer& operator=(const MediaServer&) = delete;

  // port 0 이면 OS 가 고른다. 열지 못하면 false.
  bool start(const std::string& host, uint16_t port);
  void stop();
  uint16_t port() const;
  LatencyStats liveLatency() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace nvr::server::media
