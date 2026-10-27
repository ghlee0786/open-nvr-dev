// 완료 기준 5 — 권한 프로파일(지역 하위 상속 · deny 우선 · 재생 시간 제한)을 서버 프로세스의 REST · Media 양쪽에서 본다.
#include <gtest/gtest.h>

#include <map>

#include "nvrcore/dto.h"
#include "nvrcore/time.h"
#include "server_env.h"

using namespace itest;
namespace perm = nvr::perm;

TEST(Permissions, RegionInheritanceDenyAndPlaybackLimitOnRestAndMedia) {
  nvr::test::TestCamera camera(nvr::test::TestCameraOptions{});
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  ASSERT_NO_THROW(srv.start());
  const uint16_t port = srv.apiPort();
  const std::string admin = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(admin.empty()) << srv.output();
  auto post = [&](const std::string& path, const json& body) {
    auto r = http(port, "POST", path, admin, body);
    EXPECT_EQ(r.status, 201) << path << " " << r.body.dump();
    return r.body.value("id", "");
  };

  // 본관동 > 정문, 별관. 카메라 A(정문 — 실제 시험 카메라) · B(본관동) · C(별관). 녹화는 끈다(라이브만 본다).
  const std::string root = post("/api/v1/regions", {{"name", "본관동"}});
  const std::string gate = post("/api/v1/regions", {{"name", "정문"}, {"parent_id", root}});
  const std::string annex = post("/api/v1/regions", {{"name", "별관"}});
  auto addCamera = [&](const std::string& name, const std::string& region, bool real) {
    json c = {{"name", name}, {"host", "127.0.0.1"}, {"region_id", region}, {"recording", {{"mode", "off"}}}};
    if (real) {
      c["media_profiles"] = {{{"token", "main"}, {"rtsp_uri", camera.mainUrl()}},
                             {{"token", "sub"}, {"rtsp_uri", camera.subUrl()}}};
      c["record_profile"] = "main";
      c["live_profile"] = "sub";
    }
    return post("/api/v1/cameras", c);
  };
  const std::string cam_a = addCamera("정문 카메라", gate, true);
  const std::string cam_b = addCamera("본관동 카메라", root, false);
  const std::string cam_c = addCamera("별관 카메라", annex, false);

  // 본관동(하위 포함) LIVE|PLAYBACK, 카메라 B 는 PLAYBACK 거부, 재생은 1시간 이내만
  const std::string role = post("/api/v1/roles", {{"name", "정문 관제"},
                                                  {"camera_rules",
                                                   {{{"scope", "region"}, {"target", root}, {"allow", perm::LIVE | perm::PLAYBACK}, {"deny", 0}},
                                                    {{"scope", "camera"}, {"target", cam_b}, {"allow", 0}, {"deny", perm::PLAYBACK}}}},
                                                  {"playback_limit_hours", 1}});
  const std::string kGuardPw = "Guard1!pass";
  post("/api/v1/users", {{"username", "guard1"}, {"display_name", "관제요원"}, {"password", kGuardPw}, {"roles", {role}}});
  const std::string user = srv.login("guard1", kGuardPw);
  ASSERT_FALSE(user.empty());

  // ---- REST
  auto list = http(port, "GET", "/api/v1/cameras", user);
  ASSERT_EQ(list.status, 200) << list.body.dump();
  std::map<std::string, uint32_t> eff;
  for (const auto& c : list.body) eff[c["id"].get<std::string>()] = c["effective_perms"].get<uint32_t>();
  EXPECT_EQ(eff.size(), 2u) << list.body.dump();  // C 는 보이지 않는다
  EXPECT_EQ(eff[cam_a], perm::LIVE | perm::PLAYBACK);  // 상위 지역 규칙을 하위가 물려받는다
  EXPECT_EQ(eff[cam_b], perm::LIVE);                   // deny 가 이긴다
  EXPECT_EQ(http(port, "GET", "/api/v1/cameras/" + cam_c, user).status, 404);

  const int64_t now = nvr::nowUs();
  auto timeline = [&](const std::string& cams) {
    return http(port, "GET",
                "/api/v1/recordings/timeline?cameras=" + cams + "&from=" + std::to_string(now - 3 * 3600 * kSec) +
                    "&to=" + std::to_string(now),
                user);
  };
  auto denied = timeline(cam_b);
  EXPECT_EQ(denied.status, 403);
  EXPECT_EQ(denied.code(), "forbidden");
  EXPECT_EQ(timeline(cam_c).status, 403);
  auto filtered = timeline(cam_a + "," + cam_b + "," + cam_c);
  ASSERT_EQ(filtered.status, 200) << filtered.body.dump();
  ASSERT_EQ(filtered.body["cameras"].size(), 1u);
  EXPECT_EQ(filtered.body["cameras"][0]["id"], cam_a);
  EXPECT_EQ(http(port, "GET", "/api/v1/recordings/calendar?camera=" + cam_b + "&month=2026-10", user).status, 403);
  // 관리 라우트는 전역 권한이 없으면 403
  EXPECT_EQ(http(port, "POST", "/api/v1/regions", user, {{"name", "x"}}).status, 403);

  // ---- Media
  MediaClient mc(srv.mediaPort());
  ASSERT_TRUE(mc.hello(user));
  mc.send(proto::MsgType::OpenPlayback, {{"stream_id", 1}, {"cameras", {cam_b}}, {"start_us", now - 600 * kSec}});
  EXPECT_EQ(mc.errorCode(1), "forbidden");
  mc.send(proto::MsgType::OpenPlayback, {{"stream_id", 2}, {"cameras", {cam_c}}, {"start_us", now - 600 * kSec}});
  EXPECT_EQ(mc.errorCode(2), "forbidden");
  mc.send(proto::MsgType::OpenPlayback, {{"stream_id", 3}, {"cameras", {cam_a}}, {"start_us", now - 2 * 3600 * kSec}});
  EXPECT_EQ(mc.errorCode(3), "playback_limit");
  mc.send(proto::MsgType::OpenLive, {{"stream_id", 4}, {"camera", cam_c}, {"stream", "sub"}});
  EXPECT_EQ(mc.errorCode(4), "forbidden");

  mc.send(proto::MsgType::OpenLive, {{"stream_id", 5}, {"camera", cam_a}, {"stream", "sub"}});
  auto info = mc.next(
      [](const proto::Message& m) {
        return isType(m, proto::MsgType::StreamInfo, 5) || m.header.type == proto::MsgType::Error;
      },
      30s);
  ASSERT_TRUE(info);
  ASSERT_EQ(info->header.type, proto::MsgType::StreamInfo) << info->json().dump();
  auto frame = mc.next([](const proto::Message& m) { return isType(m, proto::MsgType::Frame, 5); }, 30s);
  ASSERT_TRUE(frame);
  EXPECT_TRUE(frameOf(*frame)->key());
}
