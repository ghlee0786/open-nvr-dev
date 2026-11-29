#pragma once
// Media 제어 JSON(HELLO · OPEN_LIVE · OPEN_PLAYBACK — 계약 8, PRD R13)을 요청 구조체로 읽는다. 인증 · 권한 · 스트림 상한
// 판정은 Connection(media_server.cpp)이 한다 — 여기는 읽기만 해서 퍼징 대상(tests/fuzz/media_request, PRD R22.7 · R23)이 된다.
// 필드 타입이 틀리면 nlohmann::json::exception 을 던진다(Connection::handle 이 bad_request 로 바꾼다).
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace nvr::server::media {

struct HelloRequest {
  bool proto_ok = true;               // proto 가 없으면(옛 클라이언트) 맞는 것으로 본다
  std::optional<std::string> ticket;  // 문자열일 때만
  std::optional<std::string> token;   // ticket 이 없고 문자열일 때만
};
// j 가 객체가 아니면 nullopt(HELLO 로 인증하지 않은 것).
std::optional<HelloRequest> parseHello(const nlohmann::json& j, uint32_t proto_version);

struct OpenLiveRequest {
  std::string camera, stream;
  bool prefetch = false;
  const nlohmann::json* ticket = nullptr;   // 있으면 j 안을 가리킨다
  const nlohmann::json* tile_px = nullptr;  // 객체일 때만
  bool shapeOk() const { return !camera.empty() && (stream == "auto" || stream == "sub" || stream == "main"); }
};
OpenLiveRequest parseOpenLive(const nlohmann::json& j);

struct OpenPlaybackRequest {
  std::vector<std::string> cameras;
  int64_t start_us = 0;
  double speed = 1.0;
  const nlohmann::json* tickets = nullptr;  // 있으면 j 안을 가리킨다
  std::string via = "normal";               // 열람 대장 playback.view 의 via(normal · instant_replay · alarm) — 그 밖이면 빈 값
};
OpenPlaybackRequest parseOpenPlayback(const nlohmann::json& j);

}  // namespace nvr::server::media
