#include "live/ladder.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>

#include "db/repos.h"
#include "nvrcore/types.h"

namespace nvr::server::live {

namespace {

bool videoCodec(const std::string& codec) {
  const auto c = nvr::codecFromName(codec);
  if (c != nvr::Codec::Unknown) return c == nvr::Codec::H264 || c == nvr::Codec::H265;
  // ONVIF 응답 그대로("H264") 저장된 경우도 받는다.
  std::string lower(codec);
  std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char ch) { return std::tolower(ch); });
  return lower == "h264" || lower == "h265" || lower == "hevc";
}

}  // namespace

int streamForProfile(const nvr::dto::Camera& cam, const std::string& token) {
  if (token.empty()) return -1;
  if (token == cam.record_profile) return 0;
  if (token == cam.live_profile) return 1;
  for (size_t i = 0; i < cam.media_profiles.size(); ++i)
    if (cam.media_profiles[i].token == token) return 2 + static_cast<int>(i);
  return -1;
}

std::string profileForStream(const nvr::dto::Camera& cam, int stream) {
  if (stream == 0) return cam.record_profile;
  if (stream == 1) return cam.live_profile;
  const int i = stream - 2;
  if (i < 0 || i >= static_cast<int>(cam.media_profiles.size())) return {};
  return cam.media_profiles[static_cast<size_t>(i)].token;
}

int effectiveMaxSessions(const nvr::dto::Camera& cam) {
  if (cam.max_sessions && *cam.max_sessions >= 1) return *cam.max_sessions;
  if (cam.rtsp_cache.is_object()) {
    auto it = cam.rtsp_cache.find("observed_max_sessions");
    if (it != cam.rtsp_cache.end() && it->is_number_integer() && it->get<int>() >= 1) return it->get<int>();
  }
  return kDefaultMaxSessions;
}

CameraLadder ladderOf(const nvr::dto::Camera& cam, int peer_sessions) {
  CameraLadder l;
  for (const auto& p : cam.media_profiles) {
    if (!videoCodec(p.codec)) continue;
    l.steps.push_back({p.token, p.width, p.height, p.fps, p.bitrate_kbps, streamForProfile(cam, p.token)});
  }
  std::stable_sort(l.steps.begin(), l.steps.end(), [](const LadderStep& a, const LadderStep& b) {
    return a.height != b.height ? a.height < b.height : a.width < b.width;
  });
  l.max_sessions = effectiveMaxSessions(cam);
  // 서브 녹화(recording.secondary_stream)는 아직 dto 에 없어 녹화 채널만 센다.
  l.records = cam.enabled && cam.recording.mode != "off";
  l.fixed_sessions = l.records ? 1 : 0;
  l.peer_sessions = std::max(0, peer_sessions);
  return l;
}

std::optional<LadderStep> pickStep(const CameraLadder& ladder, int tile_h, const std::vector<int>& open_streams) {
  if (ladder.steps.empty()) return std::nullopt;
  auto it = std::find_if(ladder.steps.begin(), ladder.steps.end(),
                         [&](const LadderStep& s) { return s.height >= tile_h; });
  const LadderStep& want = it != ladder.steps.end() ? *it : ladder.steps.back();
  std::vector<int> open = open_streams;
  // 녹화 중이 아니어도 stream 0 은 팬아웃 대상으로 둔다(시청자가 있으면 라이브처럼 연다).
  const bool live0 = !ladder.records && std::find(open.begin(), open.end(), 0) != open.end();
  if (std::find(open.begin(), open.end(), 0) == open.end()) open.push_back(0);
  auto isOpen = [&](int stream) { return std::find(open.begin(), open.end(), stream) != open.end(); };
  const int live_open = static_cast<int>(open.size()) - 1 + (live0 ? 1 : 0);
  const int used = ladder.fixed_sessions + kTransitionReserve + ladder.peer_sessions + live_open;
  if (isOpen(want.stream) || used + 1 <= ladder.max_sessions) return want;
  const LadderStep* best = nullptr;
  for (const auto& s : ladder.steps) {
    if (!isOpen(s.stream)) continue;
    const int d = std::abs(s.height - want.height);
    if (!best || d < std::abs(best->height - want.height) ||
        (d == std::abs(best->height - want.height) && s.height > best->height))
      best = &s;
  }
  return best ? *best : want;
}

std::optional<CameraLadder> DbLadderSource::ladder(const std::string& camera_id) {
  auto cam = db::CameraRepo(db_).get(camera_id);
  if (!cam) return std::nullopt;
  int peers = 0;
  if (peers_) {
    const auto counts = peers_();
    if (auto it = counts.find(camera_id); it != counts.end()) peers = it->second;
  }
  return ladderOf(*cam, peers);
}

}  // namespace nvr::server::live
