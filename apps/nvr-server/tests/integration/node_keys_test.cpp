// 1판 데이터 폴더의 첫 시작(PRD R1.5 · R8.11, 작업 목록 A1): 1판 서버가 KEK 로 직접 감싸 두던 감사 키(keys/audit.key) ·
// 미디어 티켓 키(cluster_state "media.ticket_key") · 카메라 비밀번호(AAD "nvr-cred|<id>")를 nvr-server 가 node_keys · CK
// 봉투로 옮기고 옛 파일 · 행을 지운다. 1판 체인은 그대로 검증되고, 다시 감싼 비밀번호로 카메라(RTSP 인증)가 붙는다.
// 1판 nvr.db 의 옛 감사 행은 audit.db 로 옮겨져 PRD 형식(seq · result · category)으로 조회된다(U-015 ⓐ1).
// 1판 폴더는 시험 프로세스가 1판 서버와 같은 방법으로 만든다 — 개발 빌드는 1판 그대로(옛 어댑터 openOrCreate 의
// 패스프레이즈 KEK · keys/kek.bin), 시험 모드가 없는 빌드는 서버가 쓸 플랫폼 KWK 공급자로 KEK 를 만든다.
#if defined(_MSC_VER)
#pragma warning(disable : 4996)  // 1판의 옛 API(KeyStore::openOrCreate · AuditLog(Database&, key))로 1판 폴더를 만든다
#elif defined(__GNUC__)
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#endif

#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <fstream>

#include "app/config.h"
#include "app/keys_platform.h"
#include "app/node_keys.h"
#include "auth/audit_log.h"
#include "db/repos.h"
#include "nvrcore/encoding.h"
#include "nvrcore/uuid.h"
#include "server_env.h"

using namespace itest;
namespace app = nvr::server::app;
namespace db = nvr::server::db;
using nvr::store::NodeKeyKind;

namespace {

std::vector<uint8_t> randomKey() {
  std::vector<uint8_t> k(32);
  kc_random(k.data(), k.size());
  return k;
}

std::vector<uint8_t> bytes(const std::string& s) { return {s.begin(), s.end()}; }

bool hasEvent(const std::vector<json>& lines, const std::string& event) {
  for (const auto& l : lines)
    if (l.value("event", "") == event) return true;
  return false;
}

}  // namespace

TEST(NodeKeysMigration, LegacyDataDirMovesNodeKeysAndCameraStillConnects) {
  if (!app::insecureDevBuild() && std::string(app::platformKwkProvider()) == "systemd-creds")
    GTEST_SKIP() << "시험 모드가 없는 Linux 빌드 — systemd-creds 자격(root)을 시험 프로세스가 만들 수 없다";
  ASSERT_EQ(kc_init(), KC_OK);
  const std::string cam_user = "viewer", cam_pw = "Cam!pass-2026";
  nvr::test::TestCameraOptions co;
  co.user = cam_user;
  co.password = cam_pw;
  nvr::test::TestCamera camera(co);

  nvr::test::TempDir tmp;
  ServerProcess srv(tmp.path() / "srv");
  const fs::path data = srv.dataDir();
  const fs::path config = tmp.path() / "srv" / "nvr-server.json";
  const auto audit_key = randomKey(), ticket_key = randomKey();
  const std::string cam_id = nvr::Uuid::generate().str();

  // ---- 1판 데이터 폴더
  {
    fs::create_directories(data / "keys");
    auto nvrdb = db::Database::open(data / "nvr.db");
    const std::string node_uuid = nvr::Uuid::generate().str();
    nvrdb->localSet("node.uuid", node_uuid);
    std::unique_ptr<nvr::store::IKwkProvider> provider;  // KeyStore 보다 오래 산다
    std::unique_ptr<nvr::store::KeyStore> ks;
    if (app::insecureDevBuild()) {
      ks = nvr::store::KeyStore::openOrCreate(data / "keys" / "kek.bin", kTestPassphrase, 1000);
    } else {
      provider = app::makePlatformKwkProvider();
      ks = nvr::store::KeyStore::open(data, *provider, node_uuid);
    }
    {
      nvr::server::auth::AuditLog audit(*nvrdb, audit_key);
      for (int i = 0; i < 3; ++i) audit.write("", "admin", "camera.update", "cam-" + std::to_string(i), "", "127.0.0.1");
    }
    const auto sealed = ks->wrap("nvr-audit-key", audit_key);
    std::ofstream(data / "keys" / "audit.key", std::ios::binary)
        .write(reinterpret_cast<const char*>(sealed.data()), static_cast<std::streamsize>(sealed.size()));
    nvrdb->localSet("media.ticket_key", nvr::base64Encode(ks->wrap("nvr-ticket-key", ticket_key)));
    const json cj = {{"id", cam_id},
                     {"name", "1판 카메라"},
                     {"host", "127.0.0.1"},
                     {"username", cam_user},
                     {"media_profiles",
                      {{{"token", "main"}, {"rtsp_uri", camera.mainUrl()}}, {{"token", "sub"}, {"rtsp_uri", camera.subUrl()}}}},
                     {"record_profile", "main"},
                     {"live_profile", "sub"}};
    db::CameraRepo(*nvrdb).put(cj.get<nvr::dto::Camera>(), ks->wrap("nvr-cred|" + cam_id, bytes(cam_pw)));
  }

  // ---- 첫 시작: 옮기고 지운 뒤, 다시 감싼 비밀번호로 RTSP 인증이 통한다.
  ASSERT_NO_THROW(srv.start());
  const std::string token = srv.login(kAdminUser, kAdminPw);
  ASSERT_FALSE(token.empty()) << srv.output();
  auto diag = [&] { return http(srv.apiPort(), "GET", "/api/v1/cameras/" + cam_id + "/diagnostics", token).body; };
  ASSERT_TRUE(waitUntil([&] { return diag()["channels"]["record"]["state"] == "streaming"; }, 30s))
      << diag().dump(1) << "\n" << srv.output();
  EXPECT_FALSE(fs::exists(data / "keys" / "audit.key"));
  const auto lines = srv.logLines();
  EXPECT_TRUE(hasEvent(lines, "keys.audit_key_migrated"));
  EXPECT_TRUE(hasEvent(lines, "keys.ticket_key_migrated"));
  EXPECT_TRUE(hasEvent(lines, "keys.camera_secrets_rewrapped"));
  EXPECT_TRUE(hasEvent(lines, "audit.legacy_migrated"));

  // ---- 옛 감사 행이 audit.db 로 옮겨졌다: 감사자 조회 · 검증 · 용량
  ASSERT_EQ(http(srv.apiPort(), "POST", "/api/v1/users", token,
                 {{"username", "aud-legacy"}, {"password", "Aud!passw0rd-1"}, {"roles", {"role-auditor"}}})
                .status,
            201);
  const std::string auditor = srv.login("aud-legacy", "Aud!passw0rd-1");
  ASSERT_FALSE(auditor.empty()) << srv.output();
  auto moved = http(srv.apiPort(), "GET", "/api/v1/audit?action=camera.update&sort=seq&order=asc", auditor);
  ASSERT_EQ(moved.status, 200) << moved.body.dump();
  ASSERT_EQ(moved.body.size(), 3u) << moved.body.dump(1);
  for (size_t i = 0; i < 3; ++i) {
    SCOPED_TRACE(i);
    const json& r = moved.body[i];
    EXPECT_EQ(r["seq"], i + 1);  // 옛 행이 새 체인의 맨 앞
    EXPECT_EQ(r["result"], "ok");
    EXPECT_EQ(r["category"], "config");
    EXPECT_EQ(r["target"], "cam-" + std::to_string(i));
    EXPECT_EQ(r["detail"]["legacy_id"], i + 1);
  }
  auto mark = http(srv.apiPort(), "GET", "/api/v1/audit?action=audit.migrate", auditor);
  ASSERT_EQ(mark.status, 200);
  ASSERT_EQ(mark.body.size(), 1u) << mark.body.dump(1);
  // 옛 표에는 1판 행 3 뒤에 시험 서버의 첫 시동 전 --import-cert(아직 옛 표에 쓰는 로컬 명령 — ⓐ2)가 남긴 행도 있다.
  // 모두 옮겨져 표지 행은 바로 그 뒤 — 옛 표 행 수와의 대조는 서버를 내린 뒤 아래에서.
  const int64_t legacy_rows = mark.body[0]["detail"]["legacy_rows"].get<int64_t>();
  EXPECT_GE(legacy_rows, 3);
  EXPECT_EQ(mark.body[0]["seq"], legacy_rows + 1);
  EXPECT_EQ(mark.body[0]["detail"]["legacy_last_id"], legacy_rows);
  EXPECT_EQ(mark.body[0]["detail"]["legacy_chain_ok"], true);
  auto verify = http(srv.apiPort(), "POST", "/api/v1/audit/verify", auditor, json::object());
  ASSERT_EQ(verify.status, 200);
  EXPECT_EQ(verify.body["ok"], true) << verify.body.dump();
  auto cap = http(srv.apiPort(), "GET", "/api/v1/audit/capacity", auditor);
  ASSERT_EQ(cap.status, 200);
  EXPECT_GT(cap.body.value("max_bytes", int64_t{0}), 0) << cap.body.dump();  // 옛 표 경로는 용량이 비어 있다
  EXPECT_GT(cap.body.value("used_bytes", int64_t{0}), 0);
  srv.kill();

  // ---- 서버와 같은 설정으로 다시 열어 옮긴 값을 본다.
  const app::Config cfg = app::loadConfig(config);
  auto opened = app::openKeys(cfg);
  EXPECT_EQ(opened.db->localGet("media.ticket_key"), "");
  const auto a = opened.keys->nodeKey(NodeKeyKind::Audit);
  EXPECT_TRUE(std::equal(audit_key.begin(), audit_key.end(), a.key.data()));
  const auto t = opened.keys->nodeKey(NodeKeyKind::Ticket, opened.node_uuid);
  EXPECT_TRUE(std::equal(ticket_key.begin(), ticket_key.end(), t.key.data()));
  // 1판 옛 표는 지우지 않고 더 쓰지도 않는다 — 1판 체인 그대로 검증된다(서버는 audit.db 에 쓴다).
  EXPECT_TRUE(nvr::server::auth::AuditLog(*opened.db, std::vector<uint8_t>(a.key.data(), a.key.data() + a.key.size()))
                  .verifyChain());
  EXPECT_EQ(opened.db->query("SELECT COUNT(*) AS n FROM audit")[0]["n"].get<int64_t>(), legacy_rows);  // 옛 표 전부 옮김
  const auto enc = db::CameraRepo(*opened.db).passwordEnc(cam_id);
  ASSERT_TRUE(enc);
  EXPECT_EQ((*enc)[0], 2);  // CK 봉투
  EXPECT_FALSE(opened.keys->unwrap("nvr-cred|" + cam_id, *enc));
  app::ConfigSecretBox box(*opened.keys);
  EXPECT_EQ(box.open("nvr-cred|" + cam_id, *enc), bytes(cam_pw));
}
