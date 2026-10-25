// 진단 패키지 만드는 논리(PRD R22.3 · 작업 목록 O14): 제외 패턴 표가 데이터 폴더의 실제 배치에 맞고, zip 이 되읽히고,
// 로그는 최근 7일만 · 한 번 더 마스킹되고, 설정 · 카메라 목록에 비밀이 없고, 비밀번호 형식이 왕복하는지.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <chrono>
#include <fstream>

#include "app/diag_package.h"
#include "support/test_support.h"

namespace fs = std::filesystem;
namespace diag = nvr::server::app::diag;
using nlohmann::json;

namespace {

void writeFile(const fs::path& p, const std::string& s) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << s;
}

const diag::Entry* find(const std::vector<diag::Entry>& v, const std::string& path) {
  for (const auto& e : v)
    if (e.path == path) return &e;
  return nullptr;
}

class DiagPackage : public ::testing::Test {
 protected:
  void SetUp() override { ASSERT_EQ(kc_init(), KC_OK); }
};

}  // namespace

TEST_F(DiagPackage, GlobFollowsSegmentRules) {
  EXPECT_TRUE(diag::globMatch("**/keys/**", "keys/keys.db"));
  EXPECT_TRUE(diag::globMatch("**/keys/**", "data/keys/sub/x"));
  EXPECT_TRUE(diag::globMatch("**/*.nvb", "a.nvb"));
  EXPECT_TRUE(diag::globMatch("**/*.nvb", "vol0/cam/2026/1.NVB"));
  EXPECT_TRUE(diag::globMatch("nvr-*.spdx.json", "nvr-0.1.0-b0042.spdx.json"));
  EXPECT_FALSE(diag::globMatch("*.db", "a/b.db"));  // '*' 는 '/' 를 넘지 않는다
  EXPECT_FALSE(diag::globMatch("**/keys/**", "monkeys.json"));
  EXPECT_FALSE(diag::globMatch("**/kek-*.bin", "kek.bin"));
}

TEST_F(DiagPackage, ExcludeTableCoversTheDataLayout) {
  // 서버 데이터 폴더(<data>)의 실제 이름들 — 어느 깊이에 있어도 걸린다.
  for (const char* p : {"keys/keys.db", "keys/keys.db-wal", "keys/kek-2f1c.bin", "keys/kwk.dpapi", "keys/escrow-1.json",
                        "backup/keys-20261025.nkb", "escrow/kek-escrow.bin", "kek.bin", "keys/kek.bin", "keys/audit.key",
                        "audit.key", "nvr.db", "nvr.db-wal", "nvr.db-shm", "recindex.db", "events.db", "audit.db",
                        "vol0/cam1/20261025/00001.nvb", "snapshots/a.jpg", "cam-snapshot.jpg", "exports/x/clip.mp4",
                        "clip.nvmx", "users.json", "password_hashes.txt", "tls/active.pem", "tls/staged.pem",
                        "tls/server.key", "sessions.json", "data\\keys\\keys.db"})
    EXPECT_NE(diag::excludedBy(p), nullptr) << p;
  // 패키지가 쓰는 이름은 걸리지 않는다.
  for (const char* p : {"manifest.json", "status/health.json", "status/doctor.json", "status/selftest.json", "config.json",
                        "cameras.json", "logs/nvr-server.jsonl", "logs/nvr-server.1.jsonl",
                        "release/configuration.json", "release/configuration.md", "release/nvr-0.1.0-b0042.spdx.json"})
    EXPECT_EQ(diag::excludedBy(p), nullptr) << p;
}

TEST_F(DiagPackage, BuildsReadableZipWithManifestRecentMaskedLogsAndReleaseFiles) {
  nvr::test::TempDir tmp;
  const fs::path logs = tmp.path() / "logs", rel = tmp.path() / "bin";
  writeFile(logs / "nvr-server.jsonl", "{\"msg\":\"connect rtsp://cam:L0gS3cret@10.0.0.5/main\"}\n");
  writeFile(logs / "nvr-server.1.jsonl", "old line\n");
  fs::last_write_time(logs / "nvr-server.1.jsonl", fs::file_time_type::clock::now() - std::chrono::hours(24 * 8));
  writeFile(logs / "users.jsonl", "제외 표에 걸린다\n");
  writeFile(logs / "nvr.db", "로그 확장자가 아니다\n");
  writeFile(rel / "configuration.json", "{}");
  writeFile(rel / "nvr-0.1.0-b0042.spdx.json", "{\"spdxVersion\":\"SPDX-2.3\"}");
  writeFile(rel / "kcrypto.dll", "형상 표 · SBOM 이 아니다");

  diag::Inputs in;
  in.health = {{"role", "active"}};
  in.doctor = nullptr;
  in.selftest = diag::selftestJson();
  in.config = {{"bind", "127.0.0.1"}};
  in.cameras = json::array();
  in.log_dir = logs;
  in.release_dirs = {rel};
  in.created_us = 1'792'000'000'000'000;
  const auto pkg = diag::build(in);

  const auto entries = diag::readZip(pkg.zip);
  ASSERT_TRUE(entries.has_value());
  ASSERT_EQ(entries->size(), pkg.entries.size());
  std::vector<std::string> names;
  for (const auto& e : *entries) names.push_back(e.path);
  EXPECT_EQ(names, (std::vector<std::string>{"manifest.json", "status/health.json", "status/doctor.json",
                                             "status/selftest.json", "config.json", "cameras.json",
                                             "logs/nvr-server.jsonl", "release/configuration.json",
                                             "release/nvr-0.1.0-b0042.spdx.json"}));
  const auto* log = find(*entries, "logs/nvr-server.jsonl");
  ASSERT_NE(log, nullptr);
  EXPECT_EQ(log->data.find("L0gS3cret"), std::string::npos) << log->data;
  EXPECT_NE(log->data.find("10.0.0.5/main"), std::string::npos) << log->data;
  EXPECT_EQ(json::parse(find(*entries, "status/doctor.json")->data), nullptr);
  const auto selftest = json::parse(find(*entries, "status/selftest.json")->data);
  ASSERT_FALSE(selftest.empty());
  for (const auto& it : selftest) EXPECT_EQ(it["result"], "pass") << it.dump();

  const auto manifest = json::parse(entries->front().data);
  ASSERT_EQ(manifest["files"].size(), entries->size() - 1);
  for (size_t i = 1; i < entries->size(); ++i) {
    EXPECT_EQ(manifest["files"][i - 1]["path"], (*entries)[i].path);
    EXPECT_EQ(manifest["files"][i - 1]["sha256"], diag::sha256Hex((*entries)[i].data));
  }
}

TEST_F(DiagPackage, ConfigAndCamerasCarryNoSecrets) {
  nvr::server::app::Config cfg;
  cfg.data_dir = "D:/nvr";
  cfg.bootstrap_admin_password = "B00tstrap!pw";
  cfg.cluster.secret = "clu5ter-secret";
  cfg.cluster.peers = {"https://peer:P33rPw@10.0.0.2:7443"};
  cfg.key_store.provider = "test-passphrase";
  cfg.key_store.test_passphrase = "시험 패스프레이즈";
  const std::string c = diag::configJson(cfg).dump();
  for (const char* s : {"B00tstrap!pw", "clu5ter-secret", "P33rPw", "시험 패스프레이즈"})
    EXPECT_EQ(c.find(s), std::string::npos) << s << " — " << c;
  EXPECT_NE(c.find("test-passphrase"), std::string::npos);  // 공급자 이름은 비밀이 아니다

  nvr::dto::Camera cam;
  cam.id = "cam-1";
  cam.host = "10.0.0.5";
  cam.username = "admin";
  cam.password = "C4mPw!";
  cam.onvif_url = "http://admin:C4mPw!@10.0.0.5/onvif/device_service";
  cam.model = "DX-1000";
  cam.firmware = "1.2.3";
  nvr::dto::MediaProfile p;
  p.token = "main";
  p.rtsp_uri = "rtsp://admin:C4mPw!@10.0.0.5:554/main";
  cam.media_profiles = {p};
  const auto cams = diag::camerasJson({cam});
  const std::string s = cams.dump();
  EXPECT_EQ(s.find("C4mPw!"), std::string::npos) << s;
  EXPECT_FALSE(cams[0].contains("username"));
  EXPECT_EQ(cams[0]["model"], "DX-1000");
  EXPECT_EQ(cams[0]["firmware"], "1.2.3");
  EXPECT_EQ(cams[0]["media_profiles"][0]["rtsp_uri"], "rtsp://10.0.0.5:554/main");
}

TEST_F(DiagPackage, ZipRoundTripsAndRejectsCorruption) {
  const std::vector<diag::Entry> in = {{"a.txt", "hello"}, {"폴더/빈.json", ""}};
  const std::string zip = diag::writeZip(in, 0);
  const auto out = diag::readZip(zip);
  ASSERT_TRUE(out.has_value());
  ASSERT_EQ(out->size(), 2u);
  EXPECT_EQ((*out)[0].data, "hello");
  EXPECT_EQ((*out)[1].path, "폴더/빈.json");
  EXPECT_TRUE(diag::readZip(diag::writeZip({}, 0)).has_value());

  std::string bad = zip;
  bad[30 + 5] ^= 1;  // 첫 항목 데이터 — CRC 가 맞지 않는다
  EXPECT_FALSE(diag::readZip(bad).has_value());
  EXPECT_FALSE(diag::readZip("not a zip").has_value());
}

TEST_F(DiagPackage, EncryptedPackageOpensOnlyWithPasswordAndIntactBytes) {
  const std::string plain = diag::writeZip({{"a.txt", "진단"}}, 0);
  const std::string blob = diag::encrypt(plain, "Pkg!pw", 1000);
  ASSERT_EQ(blob.size(), plain.size() + 41 + 16);
  EXPECT_EQ(blob.substr(0, 8), diag::kEncryptedMagic);
  EXPECT_EQ(blob.find("진단"), std::string::npos);
  EXPECT_EQ(diag::decrypt(blob, "Pkg!pw"), plain);
  EXPECT_FALSE(diag::decrypt(blob, "pkg!pw").has_value());
  std::string tampered = blob;
  tampered[10] ^= 1;  // 헤더(반복 수)도 AAD 라 막힌다
  EXPECT_FALSE(diag::decrypt(tampered, "Pkg!pw").has_value());
  tampered = blob;
  tampered[45] ^= 1;
  EXPECT_FALSE(diag::decrypt(tampered, "Pkg!pw").has_value());
  EXPECT_FALSE(diag::decrypt("NVRDIAG1", "Pkg!pw").has_value());
}
