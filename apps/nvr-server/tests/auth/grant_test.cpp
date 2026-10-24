// 직무 분리 · 부여 상한 판정
#include <gtest/gtest.h>

#include "auth/grant.h"

using namespace nvr::server;
namespace dto = nvr::dto;
namespace perm = nvr::perm;

namespace {

dto::RoleProfile role(std::string id, std::vector<std::string> global, uint32_t all_bits = 0, bool builtin = false) {
  dto::RoleProfile r;
  r.id = std::move(id);
  r.name = r.id;
  r.builtin = builtin;
  r.global = std::move(global);
  if (all_bits) r.camera_rules.push_back({"all", "", all_bits, 0});
  return r;
}

auth::Principal actor(std::vector<dto::RoleProfile> profiles) {
  auth::Principal p;
  p.global = auth::globalUnion(profiles);
  p.profiles = std::move(profiles);
  return p;
}

TEST(Grant, AuditViewMustStandAlone) {
  EXPECT_FALSE(auth::sodConflict({role("a", {"audit.view"})}));
  EXPECT_TRUE(auth::sodConflict({role("a", {"audit.view", "user.manage"})}));
  EXPECT_TRUE(auth::sodConflict({role("a", {"audit.view"}), role("b", {}, perm::LIVE)}));  // 프로파일을 넘어 합친다
  EXPECT_FALSE(auth::sodConflict({role("a", {"user.manage"}), role("b", {}, perm::LIVE)}));
}

TEST(Grant, CeilingIsActorGlobalAndAllScopeBits) {
  const auto secadmin = actor({role("sec", {"user.manage", "role.manage"})});
  EXPECT_TRUE(auth::canGrant(secadmin, role("x", {"user.manage"})));
  EXPECT_FALSE(auth::canGrant(secadmin, role("x", {"system.config"})));
  EXPECT_FALSE(auth::canGrant(secadmin, role("x", {}, perm::LIVE)));  // 영상 비트가 없다

  auto op = role("op", {}, perm::LIVE | perm::PLAYBACK);
  op.camera_rules.push_back({"all", "", 0, perm::PLAYBACK});  // scope:all deny 는 뺀다
  const auto oper = actor({op, role("um", {"user.manage"})});
  EXPECT_TRUE(auth::canGrant(oper, role("x", {}, perm::LIVE)));
  EXPECT_FALSE(auth::canGrant(oper, role("x", {}, perm::PLAYBACK)));
}

TEST(Grant, AuditorAloneIsTheOnlyException) {
  const auto secadmin = actor({role("sec", {"user.manage", "role.manage"})});
  const auto auditor = role(auth::kAuditorRole, {"audit.view"}, 0, true);
  EXPECT_TRUE(auth::canAssign(secadmin, {}, {auditor}));
  EXPECT_FALSE(auth::canAssign(secadmin, {}, {auditor, role("um", {"user.manage"})}));  // 다른 프로파일과 함께는 아니다
  EXPECT_FALSE(auth::canAssign(actor({role("r", {"role.manage"})}), {}, {auditor}));   // user.manage 가 있어야 한다
  EXPECT_FALSE(auth::canAssign(secadmin, {}, {role(auth::kSysadminRole, perm::kGlobalAll, perm::ALL, true)}));
  // 이미 있던 할당은 다시 따지지 않는다.
  EXPECT_TRUE(auth::canAssign(secadmin, {"big"}, {role("big", {"system.config"})}));
}

TEST(Grant, ManagementPermissions) {
  EXPECT_TRUE(auth::hasMgmtPerm({"layout.publish", "camera.discover"}));
  EXPECT_FALSE(auth::hasMgmtPerm({"export.approve", "request.manage", "layout.publish"}));
  EXPECT_TRUE(auth::auditOnly({"audit.view", "layout.publish"}));
  EXPECT_FALSE(auth::auditOnly({"audit.view", "user.manage"}));
}

}  // namespace
