#include <gtest/gtest.h>

#include "db/repos.h"
#include "support/test_support.h"

using nlohmann::json;
using namespace nvr::server::db;
namespace dto = nvr::dto;

namespace {

class ReposTest : public ::testing::Test {
 protected:
  nvr::test::TempDir dir_;
  std::unique_ptr<Database> db_ = Database::open(dir_.path() / "nvr.db");
};

dto::Camera sampleCamera() {
  dto::Camera c;
  c.id = "0b0e9f7c-4a8e-4f5e-9d1a-000000000001";
  c.name = "정문 BulletCam1";
  c.host = "192.168.0.10";
  c.onvif_profiles = {"S", "T"};
  c.services = {{"device", "http://192.168.0.10/onvif/device_service"}};
  c.capabilities = {{"ptz", true}};
  c.media_profiles = {dto::MediaProfile{"p0", "main", "h264", 1920, 1080, 30, 4096, 30, "rtsp://x/main", ""}};
  c.recording.segment_seconds = 6;
  c.recording.cipher_suite = "LEA256-GCM";
  c.rtsp_cache = {{"sdp", "v=0"}};
  c.geo_lat = 37.5;
  c.password = "입력 전용";
  c.effective_perms = 9;
  c.groups = {"g"};
  return c;
}

TEST_F(ReposTest, CameraJsonColumnsRoundTrip) {
  CameraRepo repo(*db_);
  auto c = sampleCamera();
  repo.put(c, std::vector<uint8_t>{1, 2, 3});

  auto row = db_->query("SELECT * FROM cameras")[0];
  EXPECT_EQ(row["onvif_profiles"], "[\"S\",\"T\"]");
  EXPECT_TRUE(row["description"].is_null());  // "" 은 NULL
  EXPECT_EQ(json::parse(row["recording"].get<std::string>())["cipher_suite"], "LEA256-GCM");
  EXPECT_FALSE(row.contains("password"));

  auto got = repo.get(c.id);
  ASSERT_TRUE(got);
  EXPECT_EQ(got->name, c.name);
  EXPECT_EQ(got->onvif_profiles, c.onvif_profiles);
  EXPECT_EQ(got->services, c.services);
  EXPECT_EQ(got->capabilities, c.capabilities);
  ASSERT_EQ(got->media_profiles.size(), 1u);
  EXPECT_EQ(got->media_profiles[0].rtsp_uri, "rtsp://x/main");
  EXPECT_EQ(got->recording.segment_seconds, 6);
  EXPECT_EQ(got->rtsp_cache, c.rtsp_cache);
  EXPECT_EQ(got->geo_lat, 37.5);
  EXPECT_FALSE(got->map_x.has_value());
  EXPECT_TRUE(got->password.empty());
  EXPECT_EQ(got->effective_perms, 0u);
  EXPECT_GT(got->created_us, 0);
  EXPECT_EQ(*repo.passwordEnc(c.id), (std::vector<uint8_t>{1, 2, 3}));

  // password_enc 를 주지 않으면 그대로, created_us 도 그대로
  auto created = got->created_us;
  c.name = "새 이름";
  repo.put(c, std::nullopt);
  EXPECT_EQ(repo.get(c.id)->name, "새 이름");
  EXPECT_EQ(repo.get(c.id)->created_us, created);
  EXPECT_EQ(*repo.passwordEnc(c.id), (std::vector<uint8_t>{1, 2, 3}));

  repo.updateFields(c.id, {{"probe_state", "ok"}, {"rtsp_cache", {{"k", 1}}}, {"time_offset_ms", -1500}});
  got = repo.get(c.id);
  EXPECT_EQ(got->probe_state, "ok");
  EXPECT_EQ(got->rtsp_cache, json({{"k", 1}}));
  EXPECT_EQ(got->time_offset_ms, -1500);
  EXPECT_EQ(got->name, "새 이름");
  EXPECT_EQ(repo.list().size(), 1u);
}

// 카메라 보안 열(0301): audio_basis 는 JSON 열, allow_basic_auth 는 0/1, max_sessions 는 NULL 이 될 수 있다.
TEST_F(ReposTest, CameraSecurityColumnsRoundTrip) {
  CameraRepo repo(*db_);
  auto c = sampleCamera();
  c.site_type = "non_public";
  c.audio_policy = "live_and_record";
  c.audio_basis = {{"ground", "law"}, {"doc_ref", "L-1"}, {"reason", "법정 녹음"}};
  c.max_sessions = 2;
  c.allow_basic_auth = true;
  c.identity_state = "mismatch";
  repo.put(c, std::nullopt);
  auto row = db_->query("SELECT * FROM cameras")[0];
  EXPECT_EQ(json::parse(row["audio_basis"].get<std::string>()), c.audio_basis);
  EXPECT_EQ(row["allow_basic_auth"], 1);
  EXPECT_EQ(row["max_sessions"], 2);
  auto got = repo.get(c.id);
  ASSERT_TRUE(got);
  EXPECT_EQ(got->site_type, "non_public");
  EXPECT_EQ(got->audio_policy, "live_and_record");
  EXPECT_EQ(got->audio_basis, c.audio_basis);
  EXPECT_EQ(got->max_sessions, 2);
  EXPECT_TRUE(got->allow_basic_auth);
  EXPECT_EQ(got->identity_state, "mismatch");

  // 기본값으로 되돌리면 열도 기본값 · NULL
  c = sampleCamera();
  repo.put(c, std::nullopt);
  row = db_->query("SELECT * FROM cameras")[0];
  EXPECT_TRUE(row["audio_basis"].is_null());
  EXPECT_TRUE(row["max_sessions"].is_null());
  EXPECT_EQ(row["allow_basic_auth"], 0);
  got = repo.get(c.id);
  EXPECT_FALSE(got->allow_basic_auth);
  EXPECT_FALSE(got->max_sessions.has_value());
  EXPECT_EQ(got->audio_policy, "disabled");
}

TEST_F(ReposTest, CameraRemoveAlsoDropsGroupMembership) {
  CameraRepo cams(*db_);
  GroupRepo groups(*db_);
  auto c = sampleCamera();
  cams.put(c, std::nullopt);
  groups.put({"g1", "그룹1", 0, {}});
  groups.setMembers("g1", {c.id, "other"});
  EXPECT_EQ(groups.groupsOf(c.id), std::vector<std::string>{"g1"});
  cams.remove(c.id);
  EXPECT_FALSE(cams.get(c.id));
  EXPECT_EQ(groups.get("g1")->members, std::vector<std::string>{"other"});
}

TEST_F(ReposTest, RegionDescendantsIncludeSelfAndWholeSubtree) {
  RegionRepo repo(*db_);
  repo.put({"a", "", "본관동", 0});
  repo.put({"b", "a", "정문", 0});
  repo.put({"c", "b", "101호", 0});
  repo.put({"d", "", "별관", 0});
  auto ds = repo.descendants("a");
  std::sort(ds.begin(), ds.end());
  EXPECT_EQ(ds, (std::vector<std::string>{"a", "b", "c"}));
  EXPECT_EQ(repo.descendants("c"), std::vector<std::string>{"c"});
  EXPECT_EQ(repo.get("b")->parent_id, "a");
  EXPECT_TRUE(db_->query("SELECT parent_id FROM regions WHERE id='a'")[0]["parent_id"].is_null());
  repo.remove("d");
  EXPECT_EQ(repo.list().size(), 3u);
}

TEST_F(ReposTest, GroupMembersKeepOrder) {
  GroupRepo repo(*db_);
  repo.put({"g", "그룹", 1, {}});
  repo.setMembers("g", {"c3", "c1", "c2"});
  EXPECT_EQ(repo.get("g")->members, (std::vector<std::string>{"c3", "c1", "c2"}));
  repo.setMembers("g", {"c2"});
  EXPECT_EQ(repo.list()[0].members, std::vector<std::string>{"c2"});
  repo.remove("g");
  EXPECT_FALSE(repo.get("g"));
  EXPECT_TRUE(db_->query("SELECT * FROM group_members").empty());
}

TEST_F(ReposTest, UsersRolesAndLayouts) {
  UserRepo users(*db_);
  RoleRepo roles(*db_);
  EXPECT_TRUE(users.empty());
  dto::User u{"u1", "kim", "김", {"role-monitor", "role-operator"}, true, true, ""};
  users.put(u, "pbkdf2-sha256$1$AA==$AA==");
  EXPECT_FALSE(users.empty());
  EXPECT_EQ(users.findByUsername("kim")->roles, (std::vector<std::string>{"role-monitor", "role-operator"}));
  EXPECT_TRUE(users.get("u1")->must_change_password);
  EXPECT_EQ(users.passwordHash("u1"), "pbkdf2-sha256$1$AA==$AA==");
  u.roles = {"role-monitor"};
  users.put(u, std::nullopt);
  EXPECT_EQ(users.get("u1")->roles, std::vector<std::string>{"role-monitor"});
  EXPECT_EQ(users.passwordHash("u1"), "pbkdf2-sha256$1$AA==$AA==");
  users.setPassword("u1", "new", false);
  EXPECT_FALSE(users.get("u1")->must_change_password);

  auto monitor = roles.get("role-monitor");
  ASSERT_TRUE(monitor);
  EXPECT_TRUE(monitor->builtin);
  ASSERT_EQ(monitor->camera_rules.size(), 1u);
  EXPECT_EQ(monitor->camera_rules[0].allow, nvr::perm::LIVE | nvr::perm::PTZ | nvr::perm::EVENT);
  // 직무 분리 — 시스템관리자는 감사 조회만 뺀 전부, 보안관리자는 사용자 · 프로파일 관리만
  std::vector<std::string> sysadmin;
  for (const auto& g : nvr::perm::kGlobalAll)
    if (g != "audit.view") sysadmin.push_back(g);
  EXPECT_EQ(roles.get("role-sysadmin")->global, sysadmin);
  EXPECT_EQ(roles.get("role-secadmin")->global, (std::vector<std::string>{"user.manage", "role.manage"}));
  EXPECT_EQ(db_->localGet("pending_audit.builtin_roles"), "");  // 새 DB 는 바꾼 것이 없다
  dto::RoleProfile custom;
  custom.id = "r-x";
  custom.name = "정문 관제요원";
  custom.playback_limit_hours = 72;
  roles.put(custom);
  EXPECT_EQ(roles.get("r-x")->playback_limit_hours, 72);
  roles.remove("role-monitor");
  EXPECT_TRUE(users.get("u1")->roles.empty());
  users.remove("u1");
  EXPECT_FALSE(users.get("u1"));

  LayoutRepo layouts(*db_);
  EXPECT_FALSE(layouts.get("u1"));
  auto l1 = layouts.put("u1", {{"live", {{"active_tab", "t1"}}}}, 0);
  ASSERT_TRUE(l1);
  EXPECT_EQ(l1->version, 1);
  EXPECT_EQ(layouts.get("u1")->json["live"]["active_tab"], "t1");
  EXPECT_EQ(layouts.get("u1")->json["version"], 1);
  EXPECT_FALSE(layouts.put("u1", json::object(), 0));  // 옛 판
  EXPECT_EQ(layouts.put("u1", json::object(), 1)->version, 2);
  EXPECT_EQ(layouts.put("u1", json::object(), std::nullopt)->version, 3);
}

TEST_F(ReposTest, SettingsHoldJsonAndSeedLoopbackTerminals) {
  SettingsRepo settings(*db_);
  EXPECT_FALSE(settings.get("nope"));
  settings.put("perm_epoch", 7);
  EXPECT_EQ(settings.get("perm_epoch"), json(7));
  settings.put("security_policy", {{"work_idle_s", 300}});
  EXPECT_EQ((*settings.get("security_policy"))["work_idle_s"], 300);
  EXPECT_EQ(db_->lastSeq(), 2);  // 복제 대상이라 oplog 에 남는다
  auto terminals = settings.get("mgmt_terminals");
  ASSERT_TRUE(terminals && terminals->is_array());
  EXPECT_EQ((*terminals)[0]["ip"], "127.0.0.1");
}

}  // namespace
