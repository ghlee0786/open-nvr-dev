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

CameraLadder ladderOf(const nvr::dto::Camera& cam) {
  CameraLadder l;
  for (const auto& p : cam.media_profiles) {
    if (!videoCodec(p.codec)) continue;
    l.steps.push_back({p.token, p.width, p.height, p.fps, p.bitrate_kbps, streamForProfile(cam, p.token)});
  }
  std::stable_sort(l.steps.begin(), l.steps.end(), [](const LadderStep& a, const LadderStep& b) {
    return a.height != b.height ? a.height < b.height : a.width < b.width;
  });
  if (cam.capabilities.is_object() && cam.capabilities.contains("max_sessions") &&
      cam.capabilities["max_sessions"].is_number_integer())
    l.max_sessions = std::max(1, cam.capabilities["max_sessions"].get<int>());
  return l;
}

std::optional<LadderStep> pickStep(const CameraLadder& ladder, int tile_h, const std::vector<int>& open_streams) {
  if (ladder.steps.empty()) return std::nullopt;
  auto it = std::find_if(ladder.steps.begin(), ladder.steps.end(),
                         [&](const LadderStep& s) { return s.height >= tile_h; });
  const LadderStep& want = it != ladder.steps.end() ? *it : ladder.steps.back();
  std::vector<int> open = open_streams;
  if (std::find(open.begin(), open.end(), 0) == open.end()) open.push_back(0);  // 녹화 채널은 언제나 열려 있다
  auto isOpen = [&](int stream) { return std::find(open.begin(), open.end(), stream) != open.end(); };
  if (isOpen(want.stream) || static_cast<int>(open.size()) < ladder.max_sessions) return want;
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
  return ladderOf(*cam);
}

}  // namespace nvr::server::live
