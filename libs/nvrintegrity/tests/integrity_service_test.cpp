// 제품 무결성 매니페스트(PRD R21.8 · 작업 목록 O6): exe · dll · 리소스 1바이트 변조 · 서명 변조 → 실패,
// 개발 키 서명은 strict 판정이 거부. 서명은 실제 도구(nvr-sign)로 만든다.
#include <gtest/gtest.h>

#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include <kcrypto/kcrypto.h>
#include <nvrcore/encoding.h>
#include <nvrintegrity/integrity_service.h>

namespace fs = std::filesystem;
using namespace nvr::integrity;

namespace {

// 시험 출시 키(PKCS#8 DER hex)와 그 공개키 — 실제 출시 키 대신 이 키를 믿는 서비스를 만들어 쓴다.
// 키 파일(.pem)은 저장소 커밋에서 걸러지므로(c14 1회차 실패 원인) 시험 소스에 두고 시험마다 임시 폴더에 쓴다.
constexpr char kTestReleaseKeyHex[] =
    "308187020100301306072a8648ce3d020106082a8648ce3d030107046d306b0201010420abe19ea807fcdb505caa7cd091453a66da655b"
    "6ccc0d6da5305e6be85b0e5305a14403420004df6b6a621fd6510451c448aa37a8dc780cf98f78f0fb62569b4d3a6385f6853b3e6a9c35"
    "ade4cd1e0b2b0dbc6704eeab0ef7233af7fd9792019e401893622d94";
constexpr char kTestReleasePubHex[] =
    "04df6b6a621fd6510451c448aa37a8dc780cf98f78f0fb62569b4d3a6385f6853b"
    "3e6a9c35ade4cd1e0b2b0dbc6704eeab0ef7233af7fd9792019e401893622d94";

const char* const kExe = "bin/nvr-server.exe";
const char* const kDll = "bin/kcrypto.dll";
const char* const kResource = "share/defaults/nvr-server.json";

int runSign(const std::string& args) {
  std::string cmd = std::string("\"") + NVR_SIGN_EXE + "\" " + args;
#ifdef _WIN32
  cmd = "\"" + cmd + "\"";  // cmd /c 가 바깥 따옴표를 벗긴다
#endif
  return std::system(cmd.c_str());
}

std::string q(const fs::path& p) { return "\"" + p.string() + "\""; }

void flipByte(const fs::path& p, std::streamoff at) {
  std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
  ASSERT_TRUE(f) << p;
  f.seekg(at);
  char c = 0;
  ASSERT_TRUE(f.get(c)) << p;
  f.seekp(at);
  f.put(static_cast<char>(c ^ 0x01));
}

bool mentions(const Report& r, const std::string& what) {
  for (const auto& f : r.failures)
    if (f.find(what) != std::string::npos) return true;
  return false;
}

std::string joined(const Report& r) {
  std::string s;
  for (const auto& f : r.failures) s += f + "\n";
  return s;
}

TrustedKey testReleaseKey() {
  TrustedKey k{KeyRole::Release, {}};
  const auto b = nvr::hexDecode(kTestReleasePubHex);
  std::copy(b->begin(), b->end(), k.pub.begin());
  return k;
}

TrustedKey devKey() {
  for (const auto& k : embeddedKeys())
    if (k.role == KeyRole::Dev) return k;
  ADD_FAILURE() << "내장 개발 키가 없다";
  return {};
}

class IntegrityTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() { ASSERT_EQ(kc_init(), KC_OK) << kc_last_error(); }

  void SetUp() override {
    static std::atomic<int> seq{0};
    root_ = fs::temp_directory_path() /
            ("nvrintegrity_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "_" +
             std::to_string(seq++) + "_" + ::testing::UnitTest::GetInstance()->current_test_info()->name());
    dir_ = root_ / "install";
    fs::remove_all(root_);
    fs::create_directories(dir_ / "bin");
    fs::create_directories(dir_ / "share/defaults");
    // 실제 PE 파일을 제품 파일 자리에 둔다.
    fs::copy_file(NVR_SIGN_EXE, dir_ / kExe);
    fs::copy_file(NVR_TEST_DLL_FILE, dir_ / kDll);
    std::ofstream(dir_ / kResource, std::ios::binary) << R"({"http_port": 8443, "tls": true})" << "\n";
    // 출시 키는 저장소 밖 경로만 받으므로 시험 출시 키를 임시 폴더에 쓴다.
    releaseKey_ = root_ / "release_key.hex";
    std::ofstream(releaseKey_, std::ios::binary) << kTestReleaseKeyHex << "\n";
  }
  void TearDown() override {
    std::error_code ec;
    fs::remove_all(root_, ec);
  }

  void signDev() { ASSERT_EQ(runSign("--dir " + q(dir_) + " --key " + q(NVR_DEV_SIGNING_KEY) + " --channel dev"), 0); }
  void signRelease() { ASSERT_EQ(runSign("--dir " + q(dir_) + " --key " + q(releaseKey_) + " --channel release"), 0); }

  fs::path root_, dir_, releaseKey_;
};

}  // namespace

TEST_F(IntegrityTest, DevSignedInstallVerifiesInDevMode) {
  signDev();
  const auto r = IntegrityService(embeddedKeys(), Mode::Dev).verifyInstall(dir_);
  EXPECT_TRUE(r.ok) << joined(r);
  EXPECT_TRUE(r.failures.empty());
}

// exe · dll · 리소스 어느 것이든 1바이트만 바뀌어도 그 파일을 짚어 실패한다. 되돌리면 다시 통과한다.
TEST_F(IntegrityTest, OneByteTamperOfExeDllResourceFails) {
  signDev();
  const IntegrityService svc(embeddedKeys(), Mode::Dev);
  for (const char* rel : {kExe, kDll, kResource}) {
    const std::streamoff at = static_cast<std::streamoff>(fs::file_size(dir_ / rel) / 2);
    flipByte(dir_ / rel, at);
    const auto r = svc.verifyInstall(dir_);
    EXPECT_FALSE(r.ok) << rel;
    EXPECT_TRUE(mentions(r, std::string(rel) + ": SHA-256 이 다르다")) << joined(r);
    EXPECT_EQ(r.failures.size(), 1u) << joined(r);
    flipByte(dir_ / rel, at);
    EXPECT_TRUE(svc.verifyInstall(dir_).ok) << rel;
  }
}

TEST_F(IntegrityTest, SignatureOrManifestTamperFails) {
  signDev();
  const IntegrityService svc(embeddedKeys(), Mode::Dev);
  for (const char* file : {kSignatureFile, kManifestFile}) {
    for (std::streamoff at : {std::streamoff{0}, std::streamoff{40}}) {
      flipByte(dir_ / file, at);
      const auto r = svc.verifyInstall(dir_);
      EXPECT_FALSE(r.ok) << file << " @" << at;
      EXPECT_TRUE(mentions(r, "서명이 믿는 키 어느 것과도 맞지 않는다")) << joined(r);
      flipByte(dir_ / file, at);
    }
  }
  EXPECT_TRUE(svc.verifyInstall(dir_).ok);

  fs::resize_file(dir_ / kSignatureFile, 63);
  EXPECT_FALSE(svc.verifyInstall(dir_).ok);
  fs::remove(dir_ / kSignatureFile);
  EXPECT_FALSE(svc.verifyInstall(dir_).ok);
}

TEST_F(IntegrityTest, MissingOrExtraFileFails) {
  signDev();
  const IntegrityService svc(embeddedKeys(), Mode::Dev);
  std::ofstream(dir_ / "bin/planted.dll", std::ios::binary) << "MZ";
  auto r = svc.verifyInstall(dir_);
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(mentions(r, "bin/planted.dll: 매니페스트에 없는 파일")) << joined(r);
  fs::remove(dir_ / "bin/planted.dll");

  fs::remove(dir_ / kResource);
  r = svc.verifyInstall(dir_);
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(mentions(r, std::string(kResource) + ": 없음")) << joined(r);
}

// 개발 키 서명 매니페스트는 strict 판정이 거부하고, 출시 키 서명은 받는다(PRD R21.8).
TEST_F(IntegrityTest, StrictModeRejectsDevKeySignature) {
  const std::vector<TrustedKey> keys = {testReleaseKey(), devKey()};
  signDev();
  auto r = IntegrityService(keys, Mode::Strict).verifyInstall(dir_);
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(mentions(r, "개발 키로 서명한 매니페스트")) << joined(r);
  EXPECT_TRUE(IntegrityService(keys, Mode::Dev).verifyInstall(dir_).ok);

  signRelease();
  r = IntegrityService(keys, Mode::Strict).verifyInstall(dir_);
  EXPECT_TRUE(r.ok) << joined(r);
  // 출시 키를 믿지 않는 서비스(내장 키만)는 시험 출시 키 서명을 받지 않는다.
  EXPECT_FALSE(IntegrityService(embeddedKeys(), Mode::Dev).verifyInstall(dir_).ok);
}

// 운영 생성자는 kc_module_info 의 strict · dev 를 따른다 — strict(Release) 빌드에서는 개발 키 서명을 거부한다.
TEST_F(IntegrityTest, DefaultServiceFollowsModuleInfo) {
#ifdef KC_STRICT_INTEGRITY
  EXPECT_EQ(modeFromModuleInfo(), Mode::Strict) << kc_module_info();
#else
  EXPECT_EQ(modeFromModuleInfo(), Mode::Dev) << kc_module_info();
#endif
  signDev();
  const auto r = IntegrityService().verifyInstall(dir_);
  EXPECT_EQ(r.ok, modeFromModuleInfo() == Mode::Dev) << joined(r);
}

TEST_F(IntegrityTest, ChannelAndVersionMustMatch) {
  const std::vector<TrustedKey> keys = {testReleaseKey(), devKey()};
  // 출시 키로 "dev" 라고 서명 — 키의 쓰임과 channel 이 다르다.
  ASSERT_EQ(runSign("--dir " + q(dir_) + " --key " + q(releaseKey_) + " --channel dev"), 0);
  auto r = IntegrityService(keys, Mode::Dev).verifyInstall(dir_);
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(mentions(r, "channel(dev)이 서명 키의 쓰임과 다르다")) << joined(r);

  ASSERT_EQ(runSign("--dir " + q(dir_) + " --key " + q(NVR_DEV_SIGNING_KEY) + " --channel dev --product-version 0.0.0-old"),
            0);
  r = IntegrityService(keys, Mode::Dev).verifyInstall(dir_);
  EXPECT_FALSE(r.ok);
  EXPECT_TRUE(mentions(r, "제품 버전(0.0.0-old)")) << joined(r);
}

// 출시 키는 저장소 밖에서만 받는다 — 저장소 안 경로(개발 키 파일)로 release 서명을 시도하면 도구가 거부한다.
TEST_F(IntegrityTest, SignToolRefusesReleaseKeyInsideRepository) {
  EXPECT_NE(runSign("--dir " + q(dir_) + " --key " + q(NVR_DEV_SIGNING_KEY) + " --channel release"), 0);
  EXPECT_FALSE(fs::exists(dir_ / kManifestFile));
}
