// 지역 · 그룹 계산 시험 — 트리 순서 · 하위 · 경로 · 순환 막기 · 카메라 수 · 미배치 · 끌어 옮기기 PUT · 삭제 계획 · 권한 규칙 수.
#include <gtest/gtest.h>

#include "screens/region_group/region_group_logic.h"

using namespace nvr::client::screens::region_group;
using nlohmann::json;

namespace {

// campus ─ main ─ gate ─ r101
//        │      └ lobby
//        └ park
// outer(최상위)
QList<Region> sample() {
  return regionsFromJson(json::array({
      {{"id", "campus"}, {"parent_id", nullptr}, {"name", "캠퍼스"}, {"sort", 0}},
      {{"id", "main"}, {"parent_id", "campus"}, {"name", "본관동"}, {"sort", 0}},
      {{"id", "park"}, {"parent_id", "campus"}, {"name", "주차장"}, {"sort", 1}},
      {{"id", "gate"}, {"parent_id", "main"}, {"name", "정문"}, {"sort", 0}},
      {{"id", "lobby"}, {"parent_id", "main"}, {"name", "1층 로비"}, {"sort", 1}},
      {{"id", "r101"}, {"parent_id", "gate"}, {"name", "101호"}, {"sort", 0}},
      {{"id", "outer"}, {"parent_id", ""}, {"name", "외곽"}, {"sort", 1}},
  }));
}

QList<Camera> cams() {
  return camerasFromJson(json::array({
      {{"id", "ptz"}, {"name", "정문 PTZ-01"}, {"region_id", "gate"}},
      {{"id", "bc1"}, {"name", "BulletCam1"}, {"region_id", "r101"}},
      {{"id", "p1"}, {"name", "주차 1"}, {"region_id", "park"}},
      {{"id", "u1"}, {"name", "미배치 1"}, {"region_id", nullptr}},
      {{"id", "u2"}, {"name", "사라진 지역"}, {"region_id", "gone"}},
  }));
}

}  // namespace

TEST(RegionGroupLogic, TreeOrderSubtreeAndPath) {
  const RegionIndex idx(sample());
  EXPECT_EQ(idx.children(QString()), (QStringList{"campus", "outer"}));
  EXPECT_EQ(idx.children("main"), (QStringList{"gate", "lobby"}));
  EXPECT_EQ(idx.subtree("main"), (QStringList{"main", "gate", "lobby", "r101"}));
  EXPECT_EQ(idx.pathNames("r101"), (QStringList{"캠퍼스", "본관동", "정문", "101호"}));
  // 없는 부모를 가리키는 지역은 최상위로
  const RegionIndex orphan(regionsFromJson(json::array({{{"id", "x"}, {"parent_id", "nope"}, {"name", "x"}}})));
  EXPECT_EQ(orphan.children(QString()), QStringList{"x"});
}

TEST(RegionGroupLogic, CanMoveRejectsCycles) {
  const RegionIndex idx(sample());
  EXPECT_TRUE(idx.canMove("gate", "park"));
  EXPECT_TRUE(idx.canMove("gate", QString()));
  EXPECT_FALSE(idx.canMove("main", "r101"));  // 자기 하위
  EXPECT_FALSE(idx.canMove("main", "main"));
  EXPECT_FALSE(idx.canMove("main", "nope"));
}

TEST(RegionGroupLogic, CameraCountsAndUnassigned) {
  const RegionIndex idx(sample());
  const QList<Camera> c = cams();
  EXPECT_EQ(directCameraCount(c, "gate"), 1);
  EXPECT_EQ(totalCameraCount(idx, c, "gate"), 2);
  EXPECT_EQ(totalCameraCount(idx, c, "campus"), 3);
  const QList<Camera> un = unassignedCameras(idx, c);
  ASSERT_EQ(un.size(), 2);
  EXPECT_EQ(un[0].id, "u1");
  EXPECT_EQ(un[1].id, "u2");
}

TEST(RegionGroupLogic, MoveRegionWritesOnlyChangedRows) {
  const RegionIndex idx(sample());
  // 같은 부모 안에서 순서만: lobby 를 gate 앞으로
  QList<Op> ops = moveRegionOps(idx, "lobby", "main", "gate");
  ASSERT_EQ(ops.size(), 2);
  EXPECT_EQ(ops[0].path, "/api/v1/regions/lobby");
  EXPECT_EQ(ops[0].body, (json{{"sort", 0}}));
  EXPECT_EQ(ops[1].path, "/api/v1/regions/gate");
  EXPECT_EQ(ops[1].body, (json{{"sort", 1}}));
  // 다른 부모 끝으로: gate → park(자식 없음) — sort 0 은 그대로, 부모만
  ops = moveRegionOps(idx, "gate", "park", QString());
  ASSERT_EQ(ops.size(), 1);
  EXPECT_EQ(ops[0].body, (json{{"parent_id", "park"}}));
  // 최상위 outer 앞으로 — park 은 sort 1 그대로 부모만, outer 는 뒤로 밀린다
  ops = moveRegionOps(idx, "park", QString(), "outer");
  ASSERT_EQ(ops.size(), 2);
  EXPECT_EQ(ops[0].path, "/api/v1/regions/park");
  EXPECT_EQ(ops[0].body, (json{{"parent_id", ""}}));
  EXPECT_EQ(ops[1].body, (json{{"sort", 2}}));
  // 하위로는 못 옮기고, 자리가 그대로면 요청 없음
  EXPECT_TRUE(moveRegionOps(idx, "main", "gate", QString()).isEmpty());
  EXPECT_TRUE(moveRegionOps(idx, "gate", "main", "lobby").isEmpty());
}

TEST(RegionGroupLogic, MoveGroupReorders) {
  const QList<Group> groups = groupsFromJson(json::array({
      {{"id", "g2"}, {"name", "주차"}, {"sort", 1}, {"members", {"p1"}}},
      {{"id", "g1"}, {"name", "정문"}, {"sort", 0}, {"members", json::array()}},
      {{"id", "g3"}, {"name", "야간"}, {"sort", 2}},
  }));
  ASSERT_EQ(groups[0].id, "g1");  // sort 순
  EXPECT_EQ(groups[1].members, QStringList{"p1"});
  const QList<Op> ops = moveGroupOps(groups, "g3", "g1");
  ASSERT_EQ(ops.size(), 3);
  EXPECT_EQ(ops[0].path, "/api/v1/groups/g3");
  EXPECT_EQ(ops[0].body, (json{{"sort", 0}}));
  EXPECT_TRUE(moveGroupOps(groups, "g1", "g2").isEmpty());
}

TEST(RegionGroupLogic, DeletePlanMovesContentsToParentFirst) {
  const RegionIndex idx(sample());
  const QList<Camera> c = cams();
  DeletePlan plan = deletePlan(idx, c, "gate");
  EXPECT_EQ(plan.parent, "main");
  EXPECT_EQ(plan.regions, QStringList{"r101"});
  EXPECT_EQ(plan.cameras, QStringList{"ptz"});
  EXPECT_EQ(plan.subtree_regions, 1);
  EXPECT_EQ(plan.subtree_cameras, 2);
  ASSERT_EQ(plan.ops.size(), 3);
  EXPECT_EQ(plan.ops[0].path, "/api/v1/regions/r101");
  EXPECT_EQ(plan.ops[0].body, (json{{"parent_id", "main"}, {"sort", 2}}));  // main 의 끝(gate · lobby 뒤)
  EXPECT_EQ(plan.ops[1].path, "/api/v1/cameras/ptz");
  EXPECT_EQ(plan.ops[1].body, (json{{"region_id", "main"}}));
  EXPECT_EQ(plan.ops[2].method, "DELETE");
  EXPECT_EQ(plan.ops[2].path, "/api/v1/regions/gate");
  EXPECT_TRUE(plan.ops[2].body.is_null());
  // 최상위를 지우면 카메라는 미배치("")
  plan = deletePlan(idx, c, "outer");
  ASSERT_EQ(plan.ops.size(), 1);
  plan = deletePlan(RegionIndex(regionsFromJson(json::array({{{"id", "solo"}, {"name", "solo"}}}))),
                    camerasFromJson(json::array({{{"id", "k"}, {"region_id", "solo"}}})), "solo");
  ASSERT_EQ(plan.ops.size(), 2);
  EXPECT_EQ(plan.ops[0].body, (json{{"region_id", ""}}));
}

TEST(RegionGroupLogic, RuleCount) {
  const json roles = json::array({
      {{"id", "op"}, {"camera_rules", {{{"scope", "region"}, {"target", "gate"}}, {{"scope", "group"}, {"target", "g1"}}}}},
      {{"id", "aud"}, {"camera_rules", {{{"scope", "region"}, {"target", "gate"}}, {{"scope", "all"}, {"target", ""}}}}},
  });
  EXPECT_EQ(ruleCount(roles, "region", "gate"), 2);
  EXPECT_EQ(ruleCount(roles, "group", "g1"), 1);
  EXPECT_EQ(ruleCount(roles, "region", "main"), 0);
  EXPECT_EQ(ruleCount(json(), "region", "gate"), 0);
}

TEST(RegionGroupLogic, RegionTypesAndOptionalFields) {
  EXPECT_EQ(regionTypeLabel(QStringLiteral("building")), QStringLiteral("건물"));
  EXPECT_EQ(regionTypeLabel(QStringLiteral("구역")), QStringLiteral("구역"));  // 한국어로 와도 그대로
  EXPECT_EQ(regionTypeCode(QStringLiteral("호실")), QStringLiteral("room"));
  EXPECT_EQ(regionTypeTone(QStringLiteral("사이트")), QStringLiteral("pu"));
  EXPECT_EQ(regionTypeTone(QStringLiteral("카메라")), QStringLiteral("tx3"));
  EXPECT_EQ(regionTypeCodes().size(), 5);
  const json with = json::array({{{"id", "a"}, {"name", "A"}, {"type", nullptr}}, {{"id", "b"}, {"name", "B"}, {"type", "floor"}}});
  EXPECT_TRUE(regionsHaveField(with, "type"));
  EXPECT_FALSE(regionsHaveField(with, "map_name"));
  const QList<Region> r = regionsFromJson(with);
  EXPECT_TRUE(r[0].type.isEmpty());
  EXPECT_EQ(r[1].type, QStringLiteral("floor"));
  const QList<Camera> c = camerasFromJson(json::array({{{"id", "c"}, {"state", "streaming"}, {"suggested_region_id", "b"}}}));
  EXPECT_TRUE(cameraOnline(c[0].state));
  EXPECT_FALSE(cameraOnline(QStringLiteral("offline")));
  EXPECT_EQ(c[0].suggested_region, QStringLiteral("b"));
  EXPECT_EQ(groupsFromJson(json::array({{{"id", "g"}, {"description", "정문 감시"}}}))[0].description, QStringLiteral("정문 감시"));
}

TEST(RegionGroupLogic, AccessPreviewParses) {
  const AccessPreview p = accessPreviewFromJson(
      {{"lose", {{{"user", "이관제"}, {"role", "관제요원"}, {"rule", "본관동 규칙"}}, "박야간"}}, {"gain", json::array()}, {"same", 5}});
  ASSERT_EQ(p.lose.size(), 2);
  EXPECT_EQ(p.lose[0].detail, QStringLiteral("관제요원 · 본관동 규칙"));
  EXPECT_EQ(p.lose[1].user, QStringLiteral("박야간"));
  EXPECT_TRUE(p.gain.isEmpty());
  EXPECT_EQ(p.same, 5);
  EXPECT_EQ(accessPreviewFromJson(json()).same, -1);
  EXPECT_EQ(p.lose_count, 2);  // 수가 없는 옛 응답은 목록 길이
  EXPECT_FALSE(p.names_hidden);
  // spare 14 · 401e: 이름 목록 권한(user.manage · role.manage)이 없으면 빈 목록 · names_hidden — 수는 lose_count · gain_count
  const AccessPreview h = accessPreviewFromJson({{"lose_count", 3}, {"gain_count", 1}, {"same", 4}, {"names_hidden", true},
                                                {"lose", json::array()}, {"gain", json::array()}});
  EXPECT_TRUE(h.names_hidden);
  EXPECT_EQ(h.lose_count, 3);
  EXPECT_EQ(h.gain_count, 1);
  EXPECT_TRUE(h.lose.isEmpty());
}
// [다른 지역으로] 의 처음 옮길 곳 — 가장 위에서 형제가 있는 첫 단계의 다음 형제(캔버스 BulletCam1 → 별관동)
TEST(RegionGroupLogic, DefaultMoveTargetPicksNearestSiblingBranch) {
  const RegionIndex two_roots(sample());
  EXPECT_EQ(defaultMoveTarget(two_roots, "r101", ""), QStringLiteral("outer"));  // 캠퍼스 · 외곽 두 최상위
  EXPECT_EQ(defaultMoveTarget(two_roots, "outer", ""), QStringLiteral("campus"));  // 끝이면 앞 형제
  QList<Region> one_root = sample();
  one_root.removeIf([](const Region& r) { return r.id == QLatin1String("outer"); });
  const RegionIndex canvas(one_root);
  EXPECT_EQ(defaultMoveTarget(canvas, "r101", ""), QStringLiteral("park"));  // 캠퍼스 › 본관동 → 다음 건물(주차장)
  EXPECT_EQ(defaultMoveTarget(canvas, "lobby", ""), QStringLiteral("park"));
  // 미배치 카메라는 fallback(고른 지역), 없는 지역이면 ""
  EXPECT_EQ(defaultMoveTarget(canvas, "", "gate"), QStringLiteral("gate"));
  EXPECT_EQ(defaultMoveTarget(canvas, "", "gone"), QString());
  // 형제가 하나도 없으면 미배치("")
  const RegionIndex single(regionsFromJson(json::array({{{"id", "a"}, {"parent_id", nullptr}, {"name", "A"}}})));
  EXPECT_EQ(defaultMoveTarget(single, "a", ""), QString());
}

// 저장 실패로 남은 변경을 서버 JSON 위에 덮는다(변경 유지)
TEST(RegionGroupLogic, ApplyOpsOverlaysFailedChanges) {
  json regions = json::array({{{"id", "a"}, {"name", "A"}, {"parent_id", nullptr}}, {{"id", "b"}, {"name", "B"}, {"parent_id", nullptr}}});
  json cameras = json::array({{{"id", "c1"}, {"name", "C1"}, {"region_id", nullptr}}});
  json groups = json::array({{{"id", "g1"}, {"name", "G1"}, {"members", json::array()}}, {{"id", "g2"}, {"name", "G2"}}});
  const QList<Op> ops{
      Op{"PUT", "/api/v1/regions/b", json{{"parent_id", "a"}, {"sort", 0}}},
      Op{"PUT", "/api/v1/cameras/c1", json{{"region_id", "b"}}},
      Op{"PUT", "/api/v1/groups/g1/members", json{{"members", {"c1"}}}},
      Op{"PUT", "/api/v1/groups/g1", json{{"name", "G1x"}}},
      Op{"DELETE", "/api/v1/groups/g2", json{{"reason", "x"}}},
      Op{"POST", "/api/v1/regions", json{{"name", "새 지역"}}},  // 서버 id 가 없어 덮지 않는다
      Op{"PUT", "/api/v1/regions/none", json{{"name", "없음"}}},  // 없는 대상은 건너뛴다
  };
  applyOps(ops, &regions, &cameras, &groups);
  EXPECT_EQ(regions.size(), 2u);
  EXPECT_EQ(regions[1]["parent_id"], "a");
  EXPECT_EQ(cameras[0]["region_id"], "b");
  EXPECT_EQ(groups.size(), 1u);
  EXPECT_EQ(groups[0]["members"], json::array({"c1"}));
  EXPECT_EQ(groups[0]["name"], "G1x");
  applyOps({Op{"DELETE", "/api/v1/regions/a", json()}}, &regions, &cameras, &groups);
  ASSERT_EQ(regions.size(), 1u);
  EXPECT_EQ(regions[0]["id"], "b");
}
