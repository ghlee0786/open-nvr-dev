// 시험 모드 · 상태 응답(PRD R1.5 · R12.2, 작업 목록 A1): 시험 모드 구성을 받지 않는 빌드 · 구성은 nvr-server 가 키를 열기
// 전에 종료 코드 1 과 server.test_mode_refused 로 멈추고, /system/health 는 crypto · clock · test_mode 를 낸다.
#include <chrono>
#include <thread>

#include <gtest/gtest.h>

#include "server_env.h"

using namespace itest;

namespace {

bool hasEvent(const std::vector<json>& lines, const std::string& event) {
  for (const auto& l : lines)
    if (l.value("event", "") == event) return true;
  return false;
}

// 시험 모드가 아닌 구성 + test_passphrase. 개발 빌드는 test_mode 없이 test_passphrase 를 받지 않고, 운영 빌드는
// test_passphrase 자체를 받지 않는다 — 어느 빌드에서든 거부여야 한다.
json productionWithTestPassphrase() {
  return {{"test_mode", false}, {"key_store", {{"test_passphrase", kTestPassphrase}}}};
}

}  // namespace

TEST(TestMode, ProductionConfigWithTestPassphraseIsRefused) {
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv", productionWithTestPassphrase());
  nvr::test::Process p(fs::path(NVR_SERVER_EXE), {"--config", nvr::test::utf8Path(tmp.path() / "srv" / "nvr-server.json")},
                       tmp.path() / "refused.out");
  ASSERT_EQ(p.wait(120000).value_or(-1), 1);
  EXPECT_TRUE(hasEvent(srv.logLines(), "server.test_mode_refused"));
  // 키를 열기 전에 멈췄다 — 키 저장소를 만들지 않는다.
  EXPECT_FALSE(fs::exists(srv.dataDir() / "keys" / "keys.db"));
}

TEST(TestMode, KeysCommandIsRefusedToo) {
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv", productionWithTestPassphrase());
  nvr::test::Process p(fs::path(NVR_SERVER_EXE),
                       {"--config", nvr::test::utf8Path(tmp.path() / "srv" / "nvr-server.json"), "keys", "init"},
                       tmp.path() / "keys.out");
  ASSERT_EQ(p.wait(120000).value_or(-1), 1);
  EXPECT_TRUE(hasEvent(srv.logLines(), "server.test_mode_refused"));
  EXPECT_FALSE(fs::exists(srv.dataDir() / "keys" / "keys.db"));
}

#ifndef NVR_INSECURE_DEV
TEST(TestMode, ProductionBuildRefusesTestMode) {
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv", {{"test_mode", true}});
  nvr::test::Process p(fs::path(NVR_SERVER_EXE), {"--config", nvr::test::utf8Path(tmp.path() / "srv" / "nvr-server.json")},
                       tmp.path() / "refused.out");
  ASSERT_EQ(p.wait(120000).value_or(-1), 1);
  EXPECT_TRUE(hasEvent(srv.logLines(), "server.test_mode_refused"));
}
#endif

TEST(TestMode, HealthReportsCryptoClockAndTestMode) {
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv", {{"time", {{"ntp_servers", json::array()}}}});
  ASSERT_NO_THROW(srv.start());
  const std::string token = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(token.empty()) << srv.output();

  const auto h = http(srv.apiPort(), "GET", "/api/v1/system/health", token);
  ASSERT_EQ(h.status, 200) << h.body.dump();
  ASSERT_TRUE(h.body.contains("crypto")) << h.body.dump();
  EXPECT_EQ(h.body["crypto"]["state"], "APPROVED");
  EXPECT_TRUE(h.body["crypto"]["module_info"].is_string());
  EXPECT_FALSE(h.body["crypto"]["module_info"].get<std::string>().empty());
  // 시계 감시가 붙어 있다 — NTP 서버를 주지 않으면 재지 않고 synced 로 둔다.
  ASSERT_TRUE(h.body.contains("clock")) << h.body.dump();
  ASSERT_TRUE(h.body["clock"].is_object()) << h.body.dump();
  EXPECT_EQ(h.body["clock"]["synced"], true);
  ASSERT_TRUE(h.body.contains("test_mode"));
  EXPECT_EQ(h.body["test_mode"], testKeyStoreConfig().value("test_mode", false));
  if (h.body["test_mode"] == true) {
    EXPECT_TRUE(hasEvent(srv.logLines(), "security.test_mode"));
  }
}

// /system/health 볼륨(PRD R12 표 — S18 저장 카드): volumes[]{id, role, state, total_bytes, free_bytes}. 같은 권한(로그인)이고
// 경로 · 계정은 내지 않는다(볼륨 경로는 GET /storage/volumes — storage.manage).
TEST(TestMode, HealthReportsVolumesWithoutPaths) {
  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  ASSERT_NO_THROW(srv.start());
  const std::string token = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(token.empty()) << srv.output();
  // 공간은 작업 스레드가 재어 캐시에 둔다 — 뜬 직후에는 아직 null 일 수 있어 잴 때까지 기다린다
  auto h = http(srv.apiPort(), "GET", "/api/v1/system/health", token);
  for (int i = 0; i < 100; ++i) {
    if (h.status == 200 && h.body["volumes"].is_array() && !h.body["volumes"].empty() &&
        h.body["volumes"][0]["total_bytes"].is_number_integer())
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    h = http(srv.apiPort(), "GET", "/api/v1/system/health", token);
  }
  ASSERT_EQ(h.status, 200) << h.body.dump();
  ASSERT_TRUE(h.body["volumes"].is_array()) << h.body.dump();
  ASSERT_FALSE(h.body["volumes"].empty()) << h.body.dump();
  for (const auto& v : h.body["volumes"]) {
    EXPECT_TRUE(v["id"].is_number_integer()) << v.dump();
    EXPECT_EQ(v["role"], "record") << v.dump();
    EXPECT_EQ(v["state"], "active") << v.dump();
    ASSERT_TRUE(v["total_bytes"].is_number_integer()) << v.dump();
    ASSERT_TRUE(v["free_bytes"].is_number_integer()) << v.dump();
    EXPECT_GT(v["total_bytes"].get<int64_t>(), 0);
    EXPECT_LE(v["free_bytes"].get<int64_t>(), v["total_bytes"].get<int64_t>());
    EXPECT_TRUE(v["measured_us"].is_number_integer()) << v.dump();
    EXPECT_EQ(v.size(), 6u) << "정한 여섯 필드만: " << v.dump();
  }
  const std::string body = h.body.dump();
  for (const fs::path& p : {srv.dataDir(), tmp.path()}) {
    std::string s = nvr::test::utf8Path(p);
    std::string esc = json(s).dump();  // JSON 안의 역슬래시 꼴
    EXPECT_EQ(body.find(esc.substr(1, esc.size() - 2)), std::string::npos) << "health 에 경로: " << body;
  }
}
