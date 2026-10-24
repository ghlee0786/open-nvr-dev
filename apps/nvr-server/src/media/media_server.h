#pragma once
// Media 프로토콜 서버(계약 8, PRD R13). asio TCP 로 자기 스레드에서 돈다.
//   HELLO 토큰 검증 → OPEN_LIVE(LiveHub 구독) · OPEN_PLAYBACK(재생 세션) · CONTROL · CLOSE · PING/PONG.
//   권한은 요청마다 카메라별로 본다(LIVE · PLAYBACK · 재생 시간 제한). HELLO 가 미디어 티켓이면 티켓의
//   cam · ops · from/to 로 판정한다(PRD R19.5).
//   라이브 FRAME 은 nvrcore encodeFrame 의 시각 확장(rx_us · tx_us, 둘 다 nvr::monotonicUs)을 싣는다
//   (PRD R13.3.1 · R18 측정). tx_us 는 소켓에 넘기기 직전에 채운다. 재생 FRAME 은 확장이 없다.
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "auth/auth.h"
#include "live/ladder.h"
#include "live/live_hub.h"
#include "media/ticket.h"
#include "nvrcore/media_protocol.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"

namespace nvr::server::media {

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
