// 사용자 · 권한 계산 시험 — 권한 맵 행(지역 트리 · 그룹 · 카메라) · 칸 순환 · 상속 · 거부 우선 · 여러 프로파일 합치기 · 변경 목록 · 권한 축소 판정.
#include <gtest/gtest.h>

#include "screens/roles/roles_logic.h"

using namespace nvr::client::screens::roles;
using nlohmann::json;

namespace {

// 0 전체 · 1 본관동 · 2 정문 · 3 정문 PTZ-01 · 4 후문 101호(이름순) · 5 별관동 · 6 로비(지역 없음) · 7 그룹 · 정문 감시
QList<MatrixRow> sampleRows() {
  const json regions = json::array({{{"id", "r1"}, {"parent_id", ""}, {"name", "본관동"}, {"sort", 0}},
                                    {{"id", "r2"}, {"parent_id", "r1"}, {"name", "정문"}, {"sort", 0}},
                                    {{"id", "r3"}, {"parent_id", nullptr}, {"name", "별관동"}, {"sort", 1}}});
  const json groups = json::array({{{"id", "g1"}, {"name", "정문 감시"}, {"members", {"a", "b"}}}});
  const json cameras = json::array({{{"id", "a"}, {"name", "정문 PTZ-01"}, {"region_id", "r2"}},
                                    {{"id", "b"}, {"name", "후문 101호"}, {"region_id", "r2"}},
                                    {{"id", "c"}, {"name", "로비"}, {"region_id", ""}}});
  return buildRows(regions, groups, cameras);
}

}  // namespace

TEST(RolesLogic, BuildsRowsFromRegionTreeGroupsAndCameras) {
  const auto rows = sampleRows();
  ASSERT_EQ(rows.size(), 8);
  EXPECT_EQ(rows[0].scope, QStringLiteral("all"));
  EXPECT_EQ(rows[1].label, QStringLiteral("본관동"));
  EXPECT_EQ(rows[2].label, QStringLiteral("정문"));
  EXPECT_EQ(rows[2].depth, 2);
  EXPECT_EQ(rows[3].target, QStringLiteral("a"));
  EXPECT_EQ(rows[3].depth, 3);
  EXPECT_EQ(rows[3].parents, (QList<int>{2, 1, 0, 7}));  // 가까운 지역부터 · 전체 · 소속 그룹
  EXPECT_EQ(rows[5].label, QStringLiteral("별관동"));
  EXPECT_EQ(rows[6].target, QStringLiteral("c"));
  EXPECT_EQ(rows[6].parents, (QList<int>{0}));
  EXPECT_EQ(rows[7].scope, QStringLiteral("group"));
  EXPECT_EQ(rows[7].label, QStringLiteral("그룹 · 정문 감시"));
}

TEST(RolesLogic, RegionCycleDoesNotHang) {
  const json regions = json::array({{{"id", "x"}, {"parent_id", "y"}, {"name", "X"}}, {{"id", "y"}, {"parent_id", "x"}, {"name", "Y"}}});
  const auto rows = buildRows(regions, json::array(), json::array());
  EXPECT_EQ(rows.size(), 1);  // 뿌리가 없는 고리는 행이 되지 않는다
}

TEST(RolesLogic, CycleGoesNoneAllowDenyNoneAndInherits) {
  const auto rows = sampleRows();
  RoleDraft r;
  cycleCell(r, rows[1], 0);  // 본관동 · 라이브 허용
  EXPECT_EQ(cellOf(r, rows, 1, 0).own, Mark::Allow);
  EXPECT_EQ(cellOf(r, rows, 3, 0).own, Mark::None);
  EXPECT_EQ(cellOf(r, rows, 3, 0).inherited, Mark::Allow);
  EXPECT_EQ(cellOf(r, rows, 5, 0).inherited, Mark::None);  // 별관동은 본관동 밑이 아니다
  cycleCell(r, rows[3], 0);
  EXPECT_EQ(cellOf(r, rows, 3, 0).own, Mark::Allow);
  cycleCell(r, rows[3], 0);
  EXPECT_EQ(cellOf(r, rows, 3, 0).own, Mark::Deny);
  cycleCell(r, rows[3], 0);
  EXPECT_EQ(cellOf(r, rows, 3, 0).own, Mark::None);
  ASSERT_EQ(r.rules.size(), 1);  // 빈 규칙은 지운다
  EXPECT_EQ(r.rules[0].scope, QStringLiteral("region"));
  EXPECT_EQ(r.rules[0].allow, 1u);
}

TEST(RolesLogic, DenyAlwaysWinsOverAllow) {
  const auto rows = sampleRows();
  RoleDraft r;
  r.rules << Rule{QStringLiteral("all"), QString(), permBit(0) | permBit(1), 0};
  r.rules << Rule{QStringLiteral("group"), QStringLiteral("g1"), 0, permBit(1)};
  r.rules << Rule{QStringLiteral("camera"), QStringLiteral("a"), permBit(1), 0};
  const Decision live = decide(r, rows, 3, 0);
  EXPECT_EQ(live.mark, Mark::Allow);
  EXPECT_EQ(live.source, 0);
  const Decision playback = decide(r, rows, 3, 1);
  EXPECT_EQ(playback.mark, Mark::Deny);  // 카메라 자체 허용보다 그룹 거부가 이긴다
  EXPECT_EQ(playback.source, 7);
  EXPECT_EQ(decide(r, rows, 6, 1).mark, Mark::Allow);  // 그룹 밖 카메라
}

TEST(RolesLogic, EffectiveMergesProfiles) {
  const auto rows = sampleRows();
  RoleDraft a, b, c;
  a.rules << Rule{QStringLiteral("all"), QString(), permBit(0), 0};
  b.rules << Rule{QStringLiteral("camera"), QStringLiteral("a"), 0, permBit(0)};
  c.rules << Rule{QStringLiteral("region"), QStringLiteral("r2"), permBit(2), 0};
  EXPECT_EQ(effective({a}, rows, 3, 0).mark, Mark::Allow);
  const Effective e = effective({a, b}, rows, 3, 0);
  EXPECT_EQ(e.mark, Mark::Deny);
  EXPECT_EQ(e.profile, 1);
  const Effective x = effective({a, c}, rows, 3, 2);
  EXPECT_EQ(x.mark, Mark::Allow);
  EXPECT_EQ(x.profile, 1);
  EXPECT_EQ(x.source, 2);
  EXPECT_EQ(effective({}, rows, 3, 0).mark, Mark::None);
}

TEST(RolesLogic, JsonRoundTripMergesDuplicateRules) {
  const json j = {{"id", "op"},
                  {"name", "정문 관제요원"},
                  {"builtin", false},
                  {"global", {"layout.publish", "camera.discover"}},
                  {"camera_rules",
                   {{{"scope", "all"}, {"target", "*"}, {"allow", 1}, {"deny", 0}},
                    {{"scope", "camera"}, {"target", "a"}, {"allow", 2}, {"deny", 0}},
                    {{"scope", "camera"}, {"target", "a"}, {"allow", 0}, {"deny", 8}}}},
                  {"playback_limit_hours", 72},
                  {"ptz_priority", 40},
                  {"session_limit", 1},
                  {"allowed_ips", {"10.0.1.0/24"}}};
  const RoleDraft r = roleFromJson(j);
  EXPECT_EQ(r.global, (QStringList{QStringLiteral("camera.discover"), QStringLiteral("layout.publish")}));
  ASSERT_EQ(r.rules.size(), 2);
  EXPECT_EQ(r.allowOf(QStringLiteral("camera"), QStringLiteral("a")), 2u);
  EXPECT_EQ(r.denyOf(QStringLiteral("camera"), QStringLiteral("a")), 8u);
  EXPECT_EQ(r.allowOf(QStringLiteral("all"), QString()), 1u);
  const json out = roleToJson(r);
  EXPECT_FALSE(out.contains("lock_mode"));
  EXPECT_EQ(out["camera_rules"].size(), 2u);
  EXPECT_EQ(out["playback_limit_hours"], 72);
  EXPECT_EQ(roleFromJson(out).rules, r.rules);
  // spare 12 · PRD R8.6: 프로파일에 잠금 정책 키가 실려 와도 읽지 않고 내보내지 않는다(전체 보안 정책)
  json with = j;
  with["lock_mode"] = "operation";
  with["idle_lock_minutes"] = 10;
  with["work_hours"] = "shift";
  const json again = roleToJson(roleFromJson(with));
  for (const char* key : {"lock_mode", "idle_lock_minutes", "work_hours"}) EXPECT_FALSE(again.contains(key)) << key;
  EXPECT_EQ(roleFromJson(with), r);
}

TEST(RolesLogic, DiffMarksReductions) {
  const auto rows = sampleRows();
  RoleDraft base;
  base.global = {QStringLiteral("camera.discover")};
  base.rules << Rule{QStringLiteral("all"), QString(), permBit(0), 0};
  RoleDraft grow = base;
  cycleCell(grow, rows[3], 2);  // 정문 PTZ-01 내보내기 허용
  grow.global << QStringLiteral("layout.publish");
  grow.global.sort();
  auto changes = diff(base, grow, rows);
  ASSERT_EQ(changes.size(), 2);
  EXPECT_FALSE(reduces(changes));
  EXPECT_EQ(changes[1].where, QStringLiteral("정문 PTZ-01 · 내보내기"));
  EXPECT_EQ(changes[1].from, QStringLiteral("없음"));
  EXPECT_EQ(changes[1].to, QStringLiteral("허용"));

  RoleDraft shrink = base;
  cycleCell(shrink, rows[0], 0);  // 허용 → 거부
  changes = diff(base, shrink, rows);
  ASSERT_EQ(changes.size(), 1);
  EXPECT_TRUE(changes[0].reduces);

  RoleDraft limit = base;
  limit.playback_limit_hours = 72;
  EXPECT_TRUE(reduces(diff(base, limit, rows)));
  RoleDraft loosen = limit;
  loosen.playback_limit_hours = 0;
  EXPECT_FALSE(reduces(diff(limit, loosen, rows)));
  RoleDraft revoke = base;
  revoke.global.clear();
  EXPECT_TRUE(reduces(diff(base, revoke, rows)));
  RoleDraft ips = base;
  ips.allowed_ips = splitIps(QStringLiteral("10.0.1.0/24, 10.0.2.5"));
  EXPECT_EQ(ips.allowed_ips.size(), 2);
  EXPECT_TRUE(reduces(diff(base, ips, rows)));
  EXPECT_TRUE(diff(base, base, rows).isEmpty());
}

TEST(RolesLogic, AuditorMeansAuditViewOnly) {
  RoleDraft auditor;
  auditor.global = {QStringLiteral("audit.view")};
  EXPECT_TRUE(auditor.isAuditor());
  RoleDraft sysadmin;
  sysadmin.global = {QStringLiteral("audit.view"), QStringLiteral("user.manage")};
  EXPECT_FALSE(sysadmin.isAuditor());
}
