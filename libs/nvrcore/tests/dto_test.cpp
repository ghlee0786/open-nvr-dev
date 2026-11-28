#include <gtest/gtest.h>

#include <set>
#include <string_view>

#include "nvrcore/dto.h"

using namespace nvr;
using nlohmann::json;

TEST(Dto, CameraRoundTrip) {
  dto::Camera c;
  c.id = "123e4567-e89b-12d3-a456-426614174000";
  c.name = "정문 카메라";
  c.enabled = false;
  c.region_id = "r1";
  c.host = "10.0.0.5";
  c.http_port = 8080;
  c.username = "admin";
  c.password = "secret";
  c.vendor = "ACME";
  c.onvif_profiles = {"S", "T"};
  c.services = {{"media", "http://10.0.0.5/onvif/media"}};
  c.capabilities = {{"ptz", true}};
  dto::MediaProfile mp;
  mp.token = "main";
  mp.codec = "h265";
  mp.width = 1920;
  mp.height = 1080;
  mp.fps = 29.97;
  mp.bitrate_kbps = 4096;
  mp.gov = 30;
  mp.rtsp_uri = "rtsp://10.0.0.5/main";
  c.media_profiles = {mp};
  c.record_profile = "main";
  c.live_profile = "sub";
  c.recording.mode = "event";
  c.recording.schedule = {{"tz", "Asia/Seoul"}};
  c.recording.segment_seconds = 6;
  c.recording.cipher_suite = "LEA256-GCM";
  c.rtsp_cache = {{"sdp", "v=0"}};
  c.time_offset_ms = -1500;
  c.probe_state = "ok";
  c.probed_us = 1792713600000000;
  c.geo_lat = 37.5;
  c.map_id = "m1";
  c.map_x = 0.25;
  c.created_us = 1;
  c.updated_us = 2;
  c.effective_perms = perm::LIVE | perm::PLAYBACK;
  c.groups = {"g1"};

  json j = c;
  EXPECT_EQ(j["password"], "secret");
  EXPECT_TRUE(j["geo_lng"].is_null());
  EXPECT_EQ(j["recording"]["segment_seconds"], 6);
  EXPECT_EQ(j["media_profiles"][0]["codec"], "h265");

  auto back = j.get<dto::Camera>();
  EXPECT_EQ(json(back), j);
  EXPECT_EQ(back.name, c.name);
  EXPECT_EQ(back.geo_lat, 37.5);
  EXPECT_FALSE(back.geo_lng.has_value());
  EXPECT_EQ(back.map_id, "m1");
  EXPECT_EQ(back.media_profiles.at(0).fps, 29.97);
  EXPECT_EQ(back.recording.cipher_suite, "LEA256-GCM");

  // 비밀번호가 비어 있으면 출력에 키가 없다.
  back.password.clear();
  EXPECT_FALSE(json(back).contains("password"));
}

TEST(Dto, CameraDefaultsMissingNullAndUnknownKeys) {
  json j = {{"id", "c1"}, {"name", "n"}, {"host", "h"}, {"description", nullptr}, {"vendor", nullptr},
            {"future_field", 42},
            {"recording", {{"mode", "off"}}}};
  auto c = j.get<dto::Camera>();
  EXPECT_EQ(c.id, "c1");
  EXPECT_EQ(c.description, "");
  EXPECT_TRUE(c.enabled);
  EXPECT_EQ(c.http_port, 80);
  EXPECT_EQ(c.rtsp_transport, "tcp");
  EXPECT_EQ(c.recording.mode, "off");
  EXPECT_EQ(c.recording.segment_seconds, 4);
  EXPECT_EQ(c.recording.retention_days, 30);
  EXPECT_EQ(c.recording.cipher_suite, "ARIA256-GCM");
  EXPECT_TRUE(c.recording.schedule.is_null());
  EXPECT_TRUE(c.services.is_null());
  EXPECT_FALSE(c.map_x.has_value());
  EXPECT_EQ(c.time_offset_ms, 0);
  // 카메라 보안 필드의 기본값(R8.10 · R15 · R20.2)
  EXPECT_EQ(c.site_type, "public");
  EXPECT_EQ(c.audio_policy, "disabled");
  EXPECT_TRUE(c.audio_basis.is_null());
  EXPECT_FALSE(c.max_sessions.has_value());
  EXPECT_FALSE(c.allow_basic_auth);
  EXPECT_EQ(c.identity_state, "ok");
  // 카메라 구간 TLS(V10): 기본 tofu · 지문 없음
  EXPECT_EQ(c.tls_trust, "tofu");
  EXPECT_TRUE(c.tls_fingerprint.empty());
}

// 카메라 보안 필드는 오가고, 녹화 설정의 옛 record_audio 는 읽지도 쓰지도 않는다(R6 · R8.10).
TEST(Dto, CameraSecurityFieldsAndRecordAudioDropped) {
  json j = {{"id", "c1"},
            {"site_type", "non_public"},
            {"audio_policy", "live_only"},
            {"audio_basis", {{"ground", "consent"}, {"doc_ref", "D-1"}, {"reason", "상담실"}}},
            {"max_sessions", 2},
            {"allow_basic_auth", true},
            {"identity_state", "mismatch"},
            {"recording", {{"mode", "event"}, {"record_audio", true}}}};
  auto c = j.get<dto::Camera>();
  EXPECT_EQ(c.site_type, "non_public");
  EXPECT_EQ(c.audio_policy, "live_only");
  EXPECT_EQ(c.audio_basis["doc_ref"], "D-1");
  EXPECT_EQ(c.max_sessions, 2);
  EXPECT_TRUE(c.allow_basic_auth);
  EXPECT_EQ(c.identity_state, "mismatch");
  EXPECT_EQ(c.recording.mode, "event");
  const json out = c;
  EXPECT_FALSE(out["recording"].contains("record_audio"));
  EXPECT_EQ(out["max_sessions"], 2);
  EXPECT_EQ(out["audio_basis"], j["audio_basis"]);
  EXPECT_EQ(out.get<dto::Camera>().allow_basic_auth, true);
  EXPECT_TRUE(json(dto::Camera{})["max_sessions"].is_null());
}

TEST(Dto, RoleProfileRoundTrip) {
  dto::RoleProfile r;
  r.id = "role-gate";
  r.name = "정문 관제요원";
  r.global = {"camera.discover"};
  r.camera_rules = {{"region", "reg-1", 75, 0}, {"camera", "cam-1", 0, perm::PLAYBACK}};
  r.playback_limit_hours = 72;
  r.session_limit = 1;
  r.allowed_ips = {"10.0.0.0/8"};
  json j = r;
  EXPECT_EQ(j["camera_rules"][1]["deny"], 2);
  EXPECT_EQ(j["ptz_priority"], 50);
  auto back = j.get<dto::RoleProfile>();
  EXPECT_EQ(json(back), j);
  EXPECT_EQ(back.camera_rules.size(), 2u);
  EXPECT_EQ(back.camera_rules[0].allow, 75u);

  // PRD R8.3 예시 JSON 을 읽는다.
  auto prd = json::parse(R"({"id":"x","name":"n","builtin":false,"global":["camera.discover"],
    "camera_rules":[{"scope":"all","target":"","allow":1023,"deny":0}],"playback_limit_hours":0})")
                 .get<dto::RoleProfile>();
  EXPECT_EQ(prd.camera_rules[0].scope, "all");
  EXPECT_EQ(prd.camera_rules[0].allow, perm::ALL);
  EXPECT_EQ(prd.ptz_priority, 50);
}

TEST(Dto, LoginResponseRoundTrip) {
  dto::LoginResponse r;
  r.token = std::string(64, 'a');
  r.user.id = "u1";
  r.user.username = "admin";
  r.user.display_name = "관리자";
  r.user.roles = {"role-sysadmin"};
  r.permissions = perm::kGlobalAll;
  r.cluster.nodes = {{"node-a", "http://127.0.0.1:7080", "tcp://127.0.0.1:7081", "active"},
                     {"node-b", "http://127.0.0.1:7090", "tcp://127.0.0.1:7091", "standby"}};
  r.must_change_password = true;
  r.session = {"mgmt", 600, "screen", 1795000000000000};
  r.password_expired = true;
  r.site.name = "관제센터 A";
  json j = r;
  EXPECT_EQ(j["site"], json({{"name", "관제센터 A"}}));
  EXPECT_EQ(j["cluster"]["nodes"][1]["role"], "standby");
  EXPECT_EQ(j["user"]["username"], "admin");
  EXPECT_FALSE(j["user"].contains("password"));
  EXPECT_EQ(j["permissions"].size(), 14u);
  EXPECT_EQ(j["session"], json({{"kind", "mgmt"}, {"idle_s", 600}, {"lock_mode", "screen"}, {"absolute_until_us", 1795000000000000}}));
  EXPECT_TRUE(j["password_expired"]);
  auto back = j.get<dto::LoginResponse>();
  EXPECT_EQ(json(back), j);
  EXPECT_TRUE(back.must_change_password);
  EXPECT_EQ(back.cluster.nodes[0].media, "tcp://127.0.0.1:7081");
  EXPECT_EQ(back.site.name, "관제센터 A");
  // site 가 없는 옛 서버 응답도 읽는다(이름은 빈 문자열)
  j.erase("site");
  EXPECT_EQ(j.get<dto::LoginResponse>().site.name, "");
}

TEST(Dto, OtherTypesAndErrorJson) {
  dto::Event e{"e1", "c1", "camera.offline", 2, 10, 20, "ingest", {{"reason", "timeout"}}, "", "", "", 0};
  EXPECT_EQ(json(e).get<dto::Event>().data["reason"], "timeout");
  dto::Group g{"g1", "Group1", 3, {"c1", "c2"}};
  EXPECT_EQ(json(json(g).get<dto::Group>()), json(g));
  dto::Region rg{"r2", "r1", "정문", 1};
  EXPECT_EQ(json(rg)["parent_id"], "r1");
  auto lr = json::parse(R"({"user":"admin","password":"pw"})").get<dto::LoginRequest>();
  EXPECT_EQ(lr.password, "pw");
  EXPECT_FALSE(lr.force);
  EXPECT_TRUE(json::parse(R"({"user":"a","password":"b","force":true})").get<dto::LoginRequest>().force);
  auto u = json::parse(R"({"username":"bob","password":"pw1"})").get<dto::User>();
  EXPECT_EQ(u.password, "pw1");
  EXPECT_TRUE(u.enabled);
  EXPECT_EQ(dto::errorJson("forbidden", "권한 없음"),
            json::parse(R"({"error":{"code":"forbidden","message":"권한 없음"}})"));
}

// 오류 형식 — details 는 있을 때만 넣고, code 는 오류 코드 표의 값만 참이다.
TEST(Dto, ErrorJsonDetailsAndCodeTable) {
  EXPECT_EQ(dto::errorJson("payload_too_large", "큼", {{"limit", 1048576}}),
            json::parse(R"({"error":{"code":"payload_too_large","message":"큼","details":{"limit":1048576}}})"));
  EXPECT_FALSE(dto::errorJson("internal", "x", json::object())["error"].contains("details"));
  for (const char* c : {"bad_request", "payload_too_large", "rate_limited", "session_locked", "account_locked",
                        "replication_pending", "not_active", "internal", "stream_limit", "timeout", "camera_failed",
                        "memo_required", "format_not_allowed", "signature_invalid"})
    EXPECT_TRUE(dto::isErrorCode(c)) << c;
  for (const char* c : {"", "forbidden_range", "mask_not_supported", "unsupported_format", "Bad_Request"})
    EXPECT_FALSE(dto::isErrorCode(c)) << c;
  // 표의 이름 수는 고정 수로 단언하지 않는다 — ErrorCodes.PrdTableMatchesRegistry(nvrsrv_api_test)가 PRD R12.3 표와 양쪽으로 맞춘다
  // 같은 이름이 두 번 들어가지 않는다(레인 병합에서 같은 코드를 각자 더할 때 — 리뷰2 7b22 MINOR ③)
  EXPECT_EQ(std::set<std::string_view>(std::begin(dto::kErrorCodes), std::end(dto::kErrorCodes)).size(),
            std::size(dto::kErrorCodes));
}
