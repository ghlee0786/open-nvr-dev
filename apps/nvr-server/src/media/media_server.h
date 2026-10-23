#pragma once
// Media 프로토콜 서버(계약 8, PRD R13). asio TCP 로 자기 스레드에서 돈다.
//   HELLO 토큰 검증 → OPEN_LIVE(LiveHub 구독) · OPEN_PLAYBACK(재생 세션) · CONTROL · CLOSE · PING/PONG.
//   권한은 요청마다 카메라별로 본다(LIVE · PLAYBACK · 재생 시간 제한).
#include <cstdint>
#include <memory>
#include <string>

#include "auth/auth.h"
#include "live/live_hub.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"

namespace nvr::server::media {

struct MediaDeps {
  auth::AuthService& auth;
  auth::PermissionEvaluator& perms;
  live::LiveHub& live;
  nvr::store::RecIndex& index;
  nvr::store::KeyRing& keys;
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

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace nvr::server::media
