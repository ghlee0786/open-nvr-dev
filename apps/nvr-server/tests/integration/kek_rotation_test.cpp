// KEK 교체를 끝까지(PUT /keys/kek → 에스크로 → PUT /keys/kek) 한 뒤 다시 시작해도 서버가 뜬다(PRD R1.5): keys.db 밖에서
// KEK 로 직접 감싼 TLS 개인 키(<data>/tls/*.pem)도 새 KEK 로 옮겨져 있어 TLS 로 로그인되고, 노드 키(감사 · 티켓)와
// CK 봉투의 카메라 비밀번호가 풀려 카메라(RTSP 인증)가 붙는다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include "app/config.h"
#include "app/node_keys.h"
#include "server_env.h"

using namespace itest;
namespace app = nvr::server::app;

namespace {

constexpr const char* kRecovery = "복구 패스프레이즈는 스무 자를 넘겨야 한다";

TEST(KekRotationServer, FinishedRotationRestartsWithTlsNodeKeysAndCameraSecrets) {
  ASSERT_EQ(kc_init(), KC_OK);
  nvr::test::TestCameraOptions co;
  co.user = "viewer";
  co.password = "Cam!pass-2026";
  nvr::test::TestCamera camera(co);

  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  const fs::path config = tmp.path() / "srv" / "nvr-server.json";
  ASSERT_NO_THROW(srv.start());
  std::string token = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(token.empty()) << srv.output();
  auto cam = http(srv.apiPort(), "POST", "/api/v1/cameras", token,
                  {{"name", "교체 카메라"},
                   {"host", "127.0.0.1"},
                   {"username", co.user},
                   {"password", co.password},
                   {"media_profiles",
                    {{{"token", "main"}, {"rtsp_uri", camera.mainUrl()}}, {{"token", "sub"}, {"rtsp_uri", camera.subUrl()}}}},
                   {"record_profile", "main"},
                   {"live_profile", "sub"}});
  ASSERT_EQ(cam.status, 201) << cam.body.dump();
  const std::string cam_id = cam.body["id"];

  // 1단계: 새 KEK 로 다시 감싸고 에스크로가 없어 멈춘다.
  auto r = http(srv.apiPort(), "PUT", "/api/v1/keys/kek", token, {{"password", kAdminPw}, {"reason", "정기 교체"}});
  ASSERT_EQ(r.status, 200) << r.body.dump();
  EXPECT_EQ(r.body["state"], "escrow_required");
  srv.kill();

  // 로컬 콘솔의 에스크로 내보내기(nvr-server keys escrow-export 와 같은 API).
  const app::Config cfg = app::loadConfig(config);
  std::string old_kek, new_kek;
  {
    auto opened = app::openKeys(cfg);
    new_kek = opened.keys->kekId();
    old_kek = opened.keys->kekRotation().old_kek_id;
    opened.keys->exportEscrow(tmp.path(), kRecovery, 1000);
  }
  ASSERT_FALSE(old_kek.empty());

  // 2단계: 마무리 — 옛 KEK 는 retired 로 가고 파일이 지워진다.
  ASSERT_NO_THROW(srv.start());
  token = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(token.empty()) << srv.output();
  r = http(srv.apiPort(), "PUT", "/api/v1/keys/kek", token, {{"password", kAdminPw}, {"reason", "정기 교체"}});
  ASSERT_EQ(r.status, 200) << r.body.dump();
  EXPECT_EQ(r.body["state"], "done");
  srv.kill();
  EXPECT_FALSE(fs::exists(srv.dataDir() / "keys" / (old_kek + ".bin")));

  // 다시 시작: TLS 개인 키 · 감사 키가 풀려 뜨고, TLS 로 로그인되고, 카메라 비밀번호로 RTSP 인증이 통한다.
  ASSERT_NO_THROW(srv.start()) << srv.output();
  token = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(token.empty()) << srv.output();
  auto diag = [&] { return http(srv.apiPort(), "GET", "/api/v1/cameras/" + cam_id + "/diagnostics", token).body; };
  EXPECT_TRUE(waitUntil([&] { return diag()["channels"]["record"]["state"] == "streaming"; }, 30s))
      << diag().dump(1) << "\n" << srv.output();
  auto keys = http(srv.apiPort(), "GET", "/api/v1/keys", token).body;
  ASSERT_EQ(keys["kek"].size(), 2u) << keys.dump();
  EXPECT_EQ(keys["kek"][0]["state"], "retired");
  EXPECT_EQ(keys["kek"][1]["id"], new_kek);
  EXPECT_EQ(keys["kek"][1]["state"], "active");
  srv.kill();
}

}  // namespace
