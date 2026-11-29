#include "media/media_request.h"

namespace nvr::server::media {

using nlohmann::json;

namespace {

const json* field(const json& j, const char* key) {
  auto it = j.find(key);
  return it == j.end() ? nullptr : &*it;
}

}  // namespace

std::optional<HelloRequest> parseHello(const json& j, uint32_t proto_version) {
  if (!j.is_object()) return std::nullopt;
  HelloRequest h;
  if (j.contains("proto") && j["proto"] != proto_version) h.proto_ok = false;
  if (j.contains("ticket") && j["ticket"].is_string())
    h.ticket = j["ticket"].get<std::string>();
  else if (j.contains("token") && j["token"].is_string())
    h.token = j["token"].get<std::string>();
  return h;
}

OpenLiveRequest parseOpenLive(const json& j) {
  OpenLiveRequest r;
  r.camera = j.value("camera", "");
  r.stream = j.value("stream", "auto");
  r.prefetch = j.value("prefetch", false);
  r.ticket = field(j, "ticket");
  if (j.contains("tile_px") && j["tile_px"].is_object()) r.tile_px = &j["tile_px"];
  return r;
}

OpenPlaybackRequest parseOpenPlayback(const json& j) {
  OpenPlaybackRequest r;
  r.cameras = j.value("cameras", std::vector<std::string>{});
  r.start_us = j.at("start_us").get<int64_t>();
  r.speed = j.value("speed", 1.0);
  r.tickets = field(j, "tickets");
  if (const json* v = field(j, "via")) {
    const std::string s = v->is_string() ? v->get<std::string>() : "";
    r.via = s == "normal" || s == "instant_replay" || s == "alarm" ? s : "";
  }
  return r;
}

}  // namespace nvr::server::media
