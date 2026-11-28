// SSE config_changed · storage 판정 시험(PRD R12.4 · U-046 E2) — 무엇을 언제 누구에게 내는지.
#include <gtest/gtest.h>

#include <filesystem>
#include <optional>

#include "api/sse_events.h"

using nlohmann::json;
using namespace nvr::server;

// 설정 표(Database::configTables)가 바뀌면 {table, id}. 카메라 · 그룹 구성원(group_members)은 그 카메라 권한, 계정 · 역할은
// user.manage · system.config 에만, 레이아웃(layouts — PK user_id)은 그 사용자에게만, 그 밖의 설정 표는 로그인한 연결 모두(리뷰 0a1b MAJOR). 여러 열 PK 는 id 가 PK 객체다. 설정 표가 아니면 내지 않는다.
TEST(SseEvents, ConfigChangedForConfigTablesWithScope) {
  const auto cam = api::configChangedEvent({"cameras", "upsert", {{"id", "c1"}}});
  ASSERT_TRUE(cam);
  EXPECT_EQ(cam->data, (json{{"table", "cameras"}, {"id", "c1"}}));
  EXPECT_EQ(cam->scope.camera_id, std::optional<std::string>("c1"));
  EXPECT_TRUE(cam->scope.perms_any.empty());

  for (const char* t : {"users", "roles", "user_roles"}) {
    const auto e = api::configChangedEvent({t, "delete", {{"id", "x"}}});
    ASSERT_TRUE(e) << t;
    EXPECT_EQ(e->scope.perms_any, (std::vector<std::string>{"user.manage", "system.config"})) << t;
    EXPECT_FALSE(e->scope.camera_id) << t;
  }

  const auto members = api::configChangedEvent({"group_members", "upsert", {{"group_id", "g"}, {"camera_id", "c"}}});
  ASSERT_TRUE(members);
  EXPECT_EQ(members->data["id"], (json{{"group_id", "g"}, {"camera_id", "c"}}));
  EXPECT_EQ(members->scope.camera_id, std::optional<std::string>("c"));
  EXPECT_TRUE(members->scope.perms_any.empty());

  const auto layout = api::configChangedEvent({"layouts", "upsert", {{"user_id", "u1"}}});
  ASSERT_TRUE(layout);
  EXPECT_EQ(layout->data["id"], "u1");
  EXPECT_EQ(layout->scope.user_id, std::optional<std::string>("u1"));
  EXPECT_FALSE(layout->scope.camera_id);

  EXPECT_FALSE(api::configChangedEvent({"sessions", "upsert", {{"id", "s"}}}));
  EXPECT_FALSE(api::configChangedEvent({"audit_log", "upsert", {{"seq", 1}}}));
}

// 볼륨 행의 state · role 이 바뀌거나 남은 공간(free_pct, 정수 %)이 1 이상 바뀌면 {volume, role, state, free_pct}. 처음 본 행은
// 기준으로만 삼고(목록은 GET /storage/volumes 로 읽는다), 그 뒤 새로 생긴 볼륨은 낸다. 용량을 모르면 free_pct 는 null.
TEST(SseEvents, StorageNotifierReportsStateRoleAndFreeSpaceChanges) {
  std::optional<int> free = 40;
  api::StorageNotifier n([&](const std::filesystem::path& p) {
    EXPECT_EQ(p, std::filesystem::path("D:/vol0"));
    return free;
  });
  nvr::store::VolumeRow a;
  a.id = 1;
  a.path = "D:/vol0";
  a.role = "record";
  a.state = "active";
  EXPECT_TRUE(n.poll({a}).empty());
  EXPECT_TRUE(n.poll({a}).empty());

  a.state = "failed";
  auto ev = n.poll({a});
  ASSERT_EQ(ev.size(), 1u);
  EXPECT_EQ(ev[0], (json{{"volume", 1}, {"role", "record"}, {"state", "failed"}, {"free_pct", 40}}));
  EXPECT_TRUE(n.poll({a}).empty());

  free = 39;
  ev = n.poll({a});
  ASSERT_EQ(ev.size(), 1u);
  EXPECT_EQ(ev[0]["free_pct"], 39);

  a.role = "spare";
  ASSERT_EQ(n.poll({a}).size(), 1u);

  nvr::store::VolumeRow b = a;
  b.id = 2;
  b.path = "D:/vol0";
  free = std::nullopt;
  ev = n.poll({a, b});
  ASSERT_EQ(ev.size(), 2u);  // a 는 공간을 모르게 됨(39 → null), b 는 새 볼륨
  EXPECT_TRUE(ev[0]["free_pct"].is_null());
  EXPECT_EQ(ev[1]["volume"], 2);
}
