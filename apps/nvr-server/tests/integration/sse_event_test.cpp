// U-021: 실서버가 저장한 이벤트를 SSE event 로 낸다(PRD R12.4) — 시험 카메라를 등록하면 녹화 채널이 붙으며 camera.online 이
// 저장되고, 그 카메라 권한이 있는 구독자는 event 를 받는다. 그 전에는 서버 src 에 event 발행이 하나도 없어 실서버에서 알람
// 콘솔 · 순환 멈춤 · 실시간이 동작하지 않았다.
#include <gtest/gtest.h>

#include <atomic>
#include <mutex>
#include <thread>

#include "server_env.h"

using namespace itest;

TEST(SseEventServer, StoredCameraEventReachesSseSubscriber) {
  nvr::test::TestCamera camera(nvr::test::TestCameraOptions{});
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  ASSERT_NO_THROW(srv.start());
  std::string token;
  ASSERT_TRUE(waitUntil([&] { return !(token = srv.login(kAdminUser, kAdminPw)).empty(); }, 30s)) << srv.output();

  // SSE 구독(카메라 등록 전) — 받은 본문을 모아 둔다.
  std::mutex mu;
  std::string body;
  std::atomic<bool> stop{false};
  std::thread reader([&] {
    httplib::SSLClient cli("127.0.0.1", srv.apiPort());
    cli.set_ca_cert_path(nvr::test::utf8Path(testCert().cert));
    cli.set_read_timeout(60);
    cli.Get("/api/v1/events/stream", httplib::Headers{{"Authorization", "Bearer " + token}, {"Accept", "text/event-stream"}},
            [&](const char* data, size_t n) {
              std::lock_guard lk(mu);
              body.append(data, n);
              return !stop.load();
            });
  });
  auto received = [&] {
    std::lock_guard lk(mu);
    return body;
  };
  ASSERT_TRUE(waitUntil([&] { return received().find(": keepalive") != std::string::npos; }, 15s)) << received();

  auto cam = http(srv.apiPort(), "POST", "/api/v1/cameras", token,
                  {{"name", "SSE 카메라"},
                   {"host", "127.0.0.1"},
                   {"media_profiles", {{{"token", "main"}, {"rtsp_uri", camera.mainUrl()}}}},
                   {"record_profile", "main"},
                   {"live_profile", "main"}});
  ASSERT_EQ(cam.status, 201) << cam.body.dump();
  const std::string cam_id = cam.body["id"];
  const bool got = waitUntil(
      [&] {
        const auto b = received();
        return b.find("event: event") != std::string::npos && b.find("\"camera.online\"") != std::string::npos &&
               b.find(cam_id) != std::string::npos;
      },
      60s);
  stop = true;
  srv.kill();
  reader.join();
  EXPECT_TRUE(got) << received() << "\n" << srv.output();
}
