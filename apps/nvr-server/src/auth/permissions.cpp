#include <algorithm>
#include <limits>
#include <set>

#include "auth/auth.h"

namespace nvr::server::auth {

namespace {

constexpr int64_t kUsPerHour = int64_t{3600} * 1000000;

bool contains(const std::vector<std::string>& v, const std::string& s) {
  return std::find(v.begin(), v.end(), s) != v.end();
}

}  // namespace

PermissionEvaluator::Scope PermissionEvaluator::scopeOf(const std::string& camera_id, const Placement& w) {
  Scope s;
  auto cam = db_.query("SELECT region_id FROM cameras WHERE id=?", {camera_id});
  if (cam.empty()) return s;
  s.exists = true;
  // 지역 규칙은 하위 전체에 적용되므로, 카메라 쪽에서 보면 자기 지역과 그 조상 전부가 맞는 대상이다.
  std::set<std::string> seen;  // 순환이 들어와도 멈춘다
  auto region = w.region_id ? (w.region_id->empty() ? nlohmann::json(nullptr) : nlohmann::json(*w.region_id)) : cam[0]["region_id"];
  while (region.is_string() && seen.insert(region.get<std::string>()).second) {
    if (region.get<std::string>() != w.without_region) s.regions.push_back(region.get<std::string>());
    auto parent = db_.query("SELECT parent_id FROM regions WHERE id=?", {region});
    region = parent.empty() ? nlohmann::json(nullptr) : parent[0]["parent_id"];
  }
  // 그룹 규칙은 그 그룹과 하위 그룹 1단계(R8.3) — 카메라 쪽에서 보면 자기 그룹과 그 바로 위 그룹이 맞는 대상이다.
  for (const auto& g : db_.query("SELECT m.group_id, g.parent_id FROM group_members m LEFT JOIN \"groups\" g ON g.id=m.group_id "
                                 "WHERE m.camera_id=?",
                                 {camera_id})) {
    s.groups.push_back(g["group_id"].get<std::string>());
    if (g["parent_id"].is_string() && !g["parent_id"].get<std::string>().empty())
      s.groups.push_back(g["parent_id"].get<std::string>());
  }
  return s;
}

namespace {

bool ruleMatches(const dto::CameraRule& r, const std::string& camera_id, const std::vector<std::string>& regions,
                 const std::vector<std::string>& groups) {
  return r.scope == "all" || (r.scope == "region" && contains(regions, r.target)) ||
         (r.scope == "group" && contains(groups, r.target)) || (r.scope == "camera" && r.target == camera_id);
}

// 한 프로파일에서 카메라에 맞는 규칙들의 allow · deny
std::pair<uint32_t, uint32_t> profileBits(const dto::RoleProfile& p, const std::string& camera_id,
                                          const std::vector<std::string>& regions,
                                          const std::vector<std::string>& groups) {
  uint32_t allow = 0, deny = 0;
  for (const auto& r : p.camera_rules) {
    if (!ruleMatches(r, camera_id, regions, groups)) continue;
    allow |= r.allow;
    deny |= r.deny;
  }
  return {allow, deny};
}

}  // namespace

uint32_t PermissionEvaluator::cameraPerms(const Principal& p, const std::string& camera_id) {
  return cameraPermsIf(p, camera_id, {});
}

uint32_t PermissionEvaluator::cameraPermsIf(const Principal& p, const std::string& camera_id, const Placement& w) {
  auto s = scopeOf(camera_id, w);
  if (!s.exists) return 0;
  uint32_t allow = 0, deny = 0;
  for (const auto& prof : p.profiles) {
    auto [a, d] = profileBits(prof, camera_id, s.regions, s.groups);
    allow |= a;
    deny |= d;
  }
  // 녹음 · 청취가 잠긴(disabled · 알 수 없는 값) 카메라에는 AUDIO 가 효력이 없다(R8.10).
  auto audio = db_.query("SELECT audio_policy FROM cameras WHERE id=?", {camera_id});
  if (audio.empty() || (audio[0]["audio_policy"] != "live_only" && audio[0]["audio_policy"] != "live_and_record"))
    deny |= nvr::perm::AUDIO;
  return allow & ~deny & nvr::perm::ALL;
}

bool PermissionEvaluator::hasGlobal(const Principal& p, std::string_view perm) {
  return std::find(p.global.begin(), p.global.end(), perm) != p.global.end();
}

int64_t PermissionEvaluator::playbackFloorUs(const Principal& p, const std::string& camera_id, int64_t now_us) {
  if (!(cameraPerms(p, camera_id) & nvr::perm::PLAYBACK)) return std::numeric_limits<int64_t>::max();
  auto s = scopeOf(camera_id);
  int hours = 0;
  for (const auto& prof : p.profiles) {
    if (!(profileBits(prof, camera_id, s.regions, s.groups).first & nvr::perm::PLAYBACK)) continue;
    if (prof.playback_limit_hours <= 0) return std::numeric_limits<int64_t>::min();
    hours = std::max(hours, prof.playback_limit_hours);
  }
  return now_us - hours * kUsPerHour;
}

int64_t PermissionEvaluator::eventMediaFloorUs(const Principal& p, const std::string& camera_id, int64_t now_us) {
  const uint32_t perms = cameraPerms(p, camera_id);
  if (perms & nvr::perm::PLAYBACK) return playbackFloorUs(p, camera_id, now_us);
  if (!(perms & nvr::perm::EVENT)) return std::numeric_limits<int64_t>::max();
  auto s = scopeOf(camera_id);
  int hours = 0;
  for (const auto& prof : p.profiles) {
    if (!(profileBits(prof, camera_id, s.regions, s.groups).first & nvr::perm::EVENT)) continue;
    if (prof.event_media_hours <= 0) return std::numeric_limits<int64_t>::min();
    hours = std::max(hours, prof.event_media_hours);
  }
  return now_us - hours * kUsPerHour;
}

int PermissionEvaluator::ptzPriority(const Principal& p, const std::string& camera_id) {
  const auto s = scopeOf(camera_id);
  int best = 0;
  if (!s.exists) return best;
  for (const auto& prof : p.profiles)
    if (profileBits(prof, camera_id, s.regions, s.groups).first & nvr::perm::PTZ) best = std::max(best, prof.ptz_priority);
  return best;
}

std::vector<PermissionEvaluator::AppliedRule> PermissionEvaluator::matchingRules(const Principal& p,
                                                                                const std::string& camera_id) {
  std::vector<AppliedRule> out;
  const auto s = scopeOf(camera_id);
  if (!s.exists) return out;
  for (const auto& prof : p.profiles)
    for (const auto& r : prof.camera_rules)
      if (ruleMatches(r, camera_id, s.regions, s.groups)) out.push_back({prof.id, r});
  return out;
}

bool PermissionEvaluator::canPlayback(const Principal& p, const std::string& camera_id, int64_t ts_us,
                                      int64_t now_us) {
  return ts_us >= playbackFloorUs(p, camera_id, now_us);
}

}  // namespace nvr::server::auth
