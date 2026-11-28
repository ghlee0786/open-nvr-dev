// nvr-server --verify-install(PRD R22.12 업그레이드 5 · R21.8) — 설치 폴더의 매니페스트 서명과 파일을 검증한다. 설치판이
// 새 판을 깐 직후에 부르고 0 이 아니면 업그레이드를 되돌린다. 가짜 설치 폴더를 apps/nvr-sign 개발 키로 서명해 본다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <fstream>
#include <sstream>

#include <nlohmann/json.hpp>

#include "integrity/verify_install_command.h"
#include "support/test_support.h"

namespace fs = std::filesystem;
using nvr::integrity::Profile;
using nvr::server::integrity::runVerifyInstall;

namespace {

class VerifyInstall : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK) << kc_last_error();
    dir_ = tmp_.path() / "install";
    fs::create_directories(dir_);
    fs::copy_file(NVR_SIGN_EXE, dir_ / "nvr-server.exe");
    fs::copy_file(NVR_TEST_DLL_FILE, dir_ / "kcrypto.dll");
    fs::copy_file(NVR_TEST_DLL_FILE, dir_ / "avutil-60.dll");  // nvr-sign 의 기본 lgpl 규칙
    std::ofstream(dir_ / "kcrypto.dll.hmac", std::ios::binary) << std::string(64, '0');
  }

  void sign() {
    nvr::test::Process p(fs::path(NVR_SIGN_EXE),
                         {"--dir", nvr::test::utf8Path(dir_), "--key", NVR_DEV_SIGNING_KEY, "--channel", "dev"},
                         tmp_.path() / "sign.out");
    ASSERT_EQ(p.wait(60000), 0);
  }

  void flip(const fs::path& p) {
    std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
    ASSERT_TRUE(f);
    f.seekg(100);
    char c = 0;
    ASSERT_TRUE(f.get(c));
    f.seekp(100);
    f.put(static_cast<char>(c ^ 0x01));
  }

  int run(Profile profile, nlohmann::json* out = nullptr) {
    std::ostringstream os;
    const int rc = runVerifyInstall(dir_, nvr::integrity::Mode::Dev, profile, os);
    if (out) *out = nlohmann::json::parse(os.str(), nullptr, false);
    return rc;
  }

  nvr::test::TempDir tmp_;
  fs::path dir_;
};

}  // namespace

// 깨끗한 설치는 0 이고 결과(JSON)에 서명 통과가 있다.
TEST_F(VerifyInstall, CleanInstallIsZero) {
  sign();
  nlohmann::json j;
  EXPECT_EQ(run(Profile::Certified, &j), 0);
  ASSERT_TRUE(j.is_object()) << j;
  EXPECT_EQ(j["verdict"], "pass");
  EXPECT_TRUE(j["product"]["signature_ok"].get<bool>());
}

// 자기 파일이 바뀌면 어느 구성이든 1. LGPL 라이브러리만 바뀌면 standard 는 0(modified — 서버도 시작한다) · certified 는 1.
TEST_F(VerifyInstall, TamperedFilesFailByProfile) {
  sign();
  flip(dir_ / "avutil-60.dll");
  nlohmann::json j;
  EXPECT_EQ(run(Profile::Standard, &j), 0);
  EXPECT_EQ(j["verdict"], "modified");
  EXPECT_EQ(run(Profile::Certified, &j), 1);
  EXPECT_EQ(j["verdict"], "refuse");
  flip(dir_ / "nvr-server.exe");
  EXPECT_EQ(run(Profile::Standard, &j), 1);
}

// 설치판은 매니페스트를 늘 넣는다 — 없으면(덜 깐 폴더) 1.
TEST_F(VerifyInstall, MissingManifestIsOne) {
  nlohmann::json j;
  EXPECT_EQ(run(Profile::Standard, &j), 1);
  EXPECT_EQ(j["verdict"], "refuse");
}
