#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <limits>

#include "auth/auth.h"
#include "db/repos.h"
#include "nvrcore/time.h"
#include "support/test_support.h"

using namespace nvr::server;
namespace dto = nvr::dto;
namespace perm = nvr::perm;

namespace {

constexpr int64_t kHour = int64_t{3600} * 1000000;

dto::RoleProfile profile(std::vector<dto::CameraRule> rules, int playback_limit_hours = 0) {
  dto::RoleProfile p;
  p.id = "p";
  p.camera_rules = std::move(rules);
  p.playback_limit_hours = playback_limit_hours;
  return p;
}

auth::Principal principal(std::vector<dto::RoleProfile> profiles) {
  auth::Principal p;
  p.user_id = "u";
  p.profiles = std::move(profiles);
  return p;
}

// 지역 트리 A > B > C 와 D, 카메라 cam_c(C) · cam_d(D), 그룹 g = {cam_d}. 두 카메라는 녹음 · 청취를 켠
// 비공개 장소라 AUDIO 비트가 규칙대로 나온다(잠긴 카메라는 DisabledAudioPolicyDropsAudioBit).
class PermissionTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    db::RegionRepo regions(*db_);
    regions.put({"A", "", "본관동", 0});
    regions.put({"B", "A", "정문", 0});
    regions.put({"C", "B", "101호", 0});
    regions.put({"D", "", "별관", 0});
    db::CameraRepo cams(*db_);
    for (auto [id, region] : {std::pair{"cam_c", "C"}, std::pair{"cam_d", "D"}}) {
      dto::Camera c;
      c.id = id;
      c.name = id;
      c.host = "h";
      c.region_id = region;
      c.site_type = "non_public";
      c.audio_policy = "live_and_record";
      cams.put(c, std::nullopt);
    }
    db::GroupRepo groups(*db_);
    groups.put({"g", "그룹", 0, {}});
    groups.setMembers("g", {"cam_d"});
  }

  nvr::test::TempDir dir_;
  std::unique_ptr<db::Database> db_ = db::Database::open(dir_.path() / "nvr.db");
  auth::PermissionEvaluator eval_{*db_};
};

TEST_F(PermissionTest, RegionRuleOnAncestorIsInheritedByDescendantCameras) {
  auto p = principal({profile({{"region", "A", perm::LIVE | perm::PLAYBACK, 0}})});
  EXPECT_EQ(eval_.cameraPerms(p, "cam_c"), perm::LIVE | perm::PLAYBACK);
  EXPECT_EQ(eval_.cameraPerms(p, "cam_d"), 0u);
  auto onC = principal({profile({{"region", "C", perm::LIVE, 0}})});
  EXPECT_EQ(eval_.cameraPerms(onC, "cam_c"), perm::LIVE);
  auto onB = principal({profile({{"region", "B", perm::LIVE, 0}})});
  EXPECT_EQ(eval_.cameraPerms(onB, "cam_c"), perm::LIVE);
  EXPECT_EQ(eval_.cameraPerms(p, "없는 카메라"), 0u);
}

TEST_F(PermissionTest, CameraDenyBeatsRegionAllow) {
  // PRD R8.3 예시: 본관동 LIVE|PLAYBACK|PTZ|EVENT(75), 이 카메라는 재생 금지
  auto p = principal({profile({{"region", "A", 75, 0}, {"camera", "cam_c", 0, perm::PLAYBACK}})});
  EXPECT_EQ(eval_.cameraPerms(p, "cam_c"), perm::LIVE | perm::PTZ | perm::EVENT);
  EXPECT_FALSE(eval_.canPlayback(p, "cam_c", nvr::nowUs(), nvr::nowUs()));
}

TEST_F(PermissionTest, ProfilesAreOredAndDenyAlwaysWins) {
  auto p = principal({
      profile({{"region", "A", perm::LIVE | perm::PLAYBACK, 0}}),
      profile({{"all", "", perm::PTZ | perm::EVENT, 0}, {"camera", "cam_c", 0, perm::LIVE}}),
  });
  EXPECT_EQ(eval_.cameraPerms(p, "cam_c"), perm::PLAYBACK | perm::PTZ | perm::EVENT);
  EXPECT_EQ(eval_.cameraPerms(p, "cam_d"), perm::PTZ | perm::EVENT);
  // deny 는 다른 프로파일의 allow 도 이긴다.
  auto q = principal({profile({{"all", "", perm::ALL, 0}}), profile({{"group", "g", 0, perm::ALL}})});
  EXPECT_EQ(eval_.cameraPerms(q, "cam_d"), 0u);
  EXPECT_EQ(eval_.cameraPerms(q, "cam_c"), perm::ALL);
}

TEST_F(PermissionTest, GroupRuleAppliesToMembers) {
  auto p = principal({profile({{"group", "g", perm::LIVE, 0}})});
  EXPECT_EQ(eval_.cameraPerms(p, "cam_d"), perm::LIVE);
  EXPECT_EQ(eval_.cameraPerms(p, "cam_c"), 0u);
}

// 그룹 범위는 그 그룹과 하위 그룹 1단계(R8.3): gp ⊃ g(cam_d) ⊃ gg(cam_c — 저장소로 억지로 만든 둘째 단계).
// gp 규칙은 g 의 구성원에 닿고 gg 에는 닿지 않는다. g 규칙은 자기 하위 gg 에 닿는다. 상위 그룹 거부도 하위 그룹 구성원에 닿는다.
TEST_F(PermissionTest, GroupRuleCoversOneLevelOfSubgroups) {
  db::GroupRepo groups(*db_);
  groups.put({"gp", "상위", 0, {}});
  groups.put({"g", "그룹", 0, {}, "gp"});
  groups.put({"gg", "손자", 0, {}, "g"});
  groups.setMembers("gg", {"cam_c"});
  auto top = principal({profile({{"group", "gp", perm::LIVE, 0}})});
  EXPECT_EQ(eval_.cameraPerms(top, "cam_d"), perm::LIVE);  // 하위 그룹 g 의 구성원
  EXPECT_EQ(eval_.cameraPerms(top, "cam_c"), 0u);          // 두 단계 아래
  auto child = principal({profile({{"group", "g", perm::LIVE, 0}})});
  EXPECT_EQ(eval_.cameraPerms(child, "cam_d"), perm::LIVE);
  EXPECT_EQ(eval_.cameraPerms(child, "cam_c"), perm::LIVE);  // 자기 하위 1단계
  auto deny = principal({profile({{"all", "", perm::LIVE, 0}, {"group", "gp", 0, perm::LIVE}})});
  EXPECT_EQ(eval_.cameraPerms(deny, "cam_d"), 0u);
  EXPECT_EQ(eval_.cameraPerms(deny, "cam_c"), perm::LIVE);
}

// 가정한 배치(S11 access-preview): 지역을 바꿔 보거나 조상 사슬에서 한 지역을 빼 본다 — DB 는 그대로.
TEST_F(PermissionTest, CameraPermsIfEvaluatesHypotheticalPlacement) {
  auto p = principal({profile({{"region", "A", perm::LIVE, 0}})});
  EXPECT_EQ(eval_.cameraPerms(p, "cam_d"), 0u);
  EXPECT_EQ(eval_.cameraPermsIf(p, "cam_d", {std::string("C"), {}}), perm::LIVE);  // A 아래로 옮기면 보인다
  EXPECT_EQ(eval_.cameraPermsIf(p, "cam_c", {std::string(""), {}}), 0u);           // 지역 없음
  EXPECT_EQ(eval_.cameraPermsIf(p, "cam_c", {std::nullopt, "A"}), 0u);             // A 를 지우면 못 본다
  EXPECT_EQ(eval_.cameraPermsIf(p, "cam_c", {std::nullopt, "B"}), perm::LIVE);     // B 를 지워도 A 는 남는다
  EXPECT_EQ(eval_.cameraPerms(p, "cam_c"), perm::LIVE);                            // 실제 배치는 그대로
}

TEST_F(PermissionTest, PlaybackLimitHours) {
  int64_t now = nvr::nowUs();
  auto limited = principal({profile({{"all", "", perm::LIVE | perm::PLAYBACK, 0}}, 72)});
  EXPECT_FALSE(eval_.canPlayback(limited, "cam_c", now - 73 * kHour, now));
  EXPECT_TRUE(eval_.canPlayback(limited, "cam_c", now - 71 * kHour, now));
  EXPECT_EQ(eval_.playbackFloorUs(limited, "cam_c", now), now - 72 * kHour);

  // 무제한(0) 프로파일이 같은 카메라의 재생을 허용하면 무제한이다.
  auto mixed = principal({profile({{"all", "", perm::PLAYBACK, 0}}, 72), profile({{"region", "A", perm::PLAYBACK, 0}}, 0)});
  EXPECT_TRUE(eval_.canPlayback(mixed, "cam_c", now - 73 * kHour, now));
  EXPECT_EQ(eval_.playbackFloorUs(mixed, "cam_c", now), std::numeric_limits<int64_t>::min());
  // cam_d 에는 무제한 프로파일이 재생을 주지 않으므로 72시간 제한이 남는다.
  EXPECT_FALSE(eval_.canPlayback(mixed, "cam_d", now - 73 * kHour, now));
  EXPECT_TRUE(eval_.canPlayback(mixed, "cam_d", now - 71 * kHour, now));

  // 재생을 주지 않는 무제한 프로파일(관제요원)은 제한을 풀지 않는다.
  auto with_monitor =
      principal({profile({{"all", "", perm::PLAYBACK, 0}}, 72), profile({{"all", "", perm::LIVE | perm::PTZ, 0}}, 0)});
  EXPECT_FALSE(eval_.canPlayback(with_monitor, "cam_c", now - 73 * kHour, now));

  // 여러 제한 가운데 가장 긴 것
  auto longest = principal({profile({{"all", "", perm::PLAYBACK, 0}}, 24), profile({{"all", "", perm::PLAYBACK, 0}}, 72)});
  EXPECT_TRUE(eval_.canPlayback(longest, "cam_c", now - 71 * kHour, now));

  auto none = principal({profile({{"all", "", perm::LIVE, 0}})});
  EXPECT_FALSE(eval_.canPlayback(none, "cam_c", now, now));
  EXPECT_EQ(eval_.playbackFloorUs(none, "cam_c", now), std::numeric_limits<int64_t>::max());
}

// 녹음 · 청취가 잠긴(disabled, 기본) 카메라에는 어떤 규칙도 AUDIO 를 주지 못한다(R8.10).
TEST_F(PermissionTest, DisabledAudioPolicyDropsAudioBit) {
  db::CameraRepo cams(*db_);
  dto::Camera c;
  c.id = "cam_e";
  c.name = "cam_e";
  c.host = "h";
  cams.put(c, std::nullopt);
  auto p = principal({profile({{"all", "", perm::ALL, 0}})});
  EXPECT_EQ(eval_.cameraPerms(p, "cam_e"), perm::ALL & ~perm::AUDIO);
  EXPECT_EQ(eval_.cameraPerms(p, "cam_c"), perm::ALL);
  c.site_type = "non_public";
  c.audio_policy = "live_only";
  cams.put(c, std::nullopt);
  EXPECT_EQ(eval_.cameraPerms(p, "cam_e"), perm::ALL);
}

TEST_F(PermissionTest, BuiltinProfilesAndGlobal) {
  db::RoleRepo roles(*db_);
  auto monitor = principal({*roles.get("role-monitor")});
  EXPECT_EQ(eval_.cameraPerms(monitor, "cam_c"), perm::LIVE | perm::PTZ | perm::EVENT);
  auto secadmin = principal({*roles.get("role-secadmin")});
  EXPECT_EQ(eval_.cameraPerms(secadmin, "cam_c"), 0u);
  secadmin.global = roles.get("role-secadmin")->global;
  EXPECT_TRUE(eval_.hasGlobal(secadmin, "user.manage"));
  EXPECT_FALSE(eval_.hasGlobal(secadmin, "camera.manage"));
  auto sys = principal({*roles.get("role-sysadmin")});
  EXPECT_EQ(eval_.cameraPerms(sys, "cam_d"), perm::ALL);
}

}  // namespace
