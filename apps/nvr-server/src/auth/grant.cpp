#include "auth/grant.h"

#include <algorithm>

namespace nvr::server::auth {

namespace {

bool has(const std::vector<std::string>& v, std::string_view s) { return std::find(v.begin(), v.end(), s) != v.end(); }

}  // namespace

bool isMgmtPerm(std::string_view perm) {
  // export.approve · request.manage · layout.publish 는 업무 권한이다.
  static constexpr std::string_view kMgmt[] = {"system.config",  "user.manage",       "role.manage",
                                               "camera.manage",  "camera.discover",   "region.manage",
                                               "group.manage",   "storage.manage",    "event.rule.manage",
                                               "cluster.manage", "audit.view"};
  return std::find(std::begin(kMgmt), std::end(kMgmt), perm) != std::end(kMgmt);
}

bool hasMgmtPerm(const std::vector<std::string>& global) {
  return std::any_of(global.begin(), global.end(), [](const std::string& g) { return isMgmtPerm(g); });
}

bool auditOnly(const std::vector<std::string>& global) {
  if (!has(global, "audit.view")) return false;
  return std::none_of(global.begin(), global.end(),
                      [](const std::string& g) { return g != "audit.view" && isMgmtPerm(g); });
}

std::vector<std::string> globalUnion(const std::vector<nvr::dto::RoleProfile>& profiles) {
  std::vector<std::string> out;
  for (const auto& p : profiles)
    for (const auto& g : p.global)
      if (!has(out, g)) out.push_back(g);
  return out;
}

uint32_t allScopeBits(const std::vector<nvr::dto::RoleProfile>& profiles) {
  uint32_t allow = 0, deny = 0;
  for (const auto& p : profiles)
    for (const auto& r : p.camera_rules)
      if (r.scope == "all") {
        allow |= r.allow;
        deny |= r.deny;
      }
  return allow & ~deny;
}

bool sodConflict(const std::vector<nvr::dto::RoleProfile>& profiles) {
  const auto global = globalUnion(profiles);
  if (!has(global, "audit.view")) return false;
  if (global.size() > 1) return true;
  for (const auto& p : profiles)
    for (const auto& r : p.camera_rules)
      if (r.allow) return true;
  return false;
}

bool canGrant(const Principal& actor, const nvr::dto::RoleProfile& target) {
  for (const auto& g : target.global)
    if (!has(actor.global, g)) return false;
  const uint32_t bits = allScopeBits(actor.profiles);
  for (const auto& r : target.camera_rules)
    if (r.allow & ~bits) return false;
  return true;
}

bool canAssign(const Principal& actor, const std::vector<std::string>& before,
               const std::vector<nvr::dto::RoleProfile>& after) {
  const bool auditor_alone = after.size() == 1 && after[0].id == kAuditorRole && after[0].builtin;
  for (const auto& r : after) {
    if (has(before, r.id)) continue;  // 이미 있던 할당은 다시 따지지 않는다
    if (auditor_alone && has(actor.global, "user.manage")) continue;
    if (!canGrant(actor, r)) return false;
  }
  return true;
}

}  // namespace nvr::server::auth
