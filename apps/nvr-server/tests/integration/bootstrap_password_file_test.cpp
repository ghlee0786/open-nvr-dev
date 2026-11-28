// 첫 관리자 비밀번호 파일(PRD R22.13 · U-046 O20 --setup): 설치판의 --setup 이 <data>/admin-password.txt 로 넘긴 비밀번호로 서버가
// 첫 시동에 첫 관리자를 만들고 그 파일을 지운다. 비밀번호는 로그 · 서버 출력 · 감사 DB 에 남지 않는다.
#include <gtest/gtest.h>

#include <fstream>

#include "server_env.h"

using namespace itest;
namespace fs = std::filesystem;

namespace {

std::string slurpFile(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), {});
}

}  // namespace

TEST(BootstrapPasswordFile, FirstStartCreatesAdminDeletesTheFileAndLeavesNoTrace) {
  nvr::test::TempDir tmp;
  constexpr const char* kFilePw = "F1le!bootstrap-pass-73";
  // 설정 파일에는 비밀번호가 없다(--setup 이 만든 설정과 같다)
  ServerProcess srv(tmp.path() / "srv", {{"bootstrap_admin_password", ""}});
  fs::create_directories(srv.dataDir());
  std::ofstream(srv.dataDir() / "admin-password.txt", std::ios::binary) << kFilePw;
  srv.start();
  EXPECT_FALSE(srv.login(kAdminUser, kFilePw).empty()) << srv.output();
  EXPECT_FALSE(fs::exists(srv.dataDir() / "admin-password.txt")) << "첫 시동 뒤에도 비밀번호 파일이 남았다";
  srv.kill();

  std::vector<fs::path> files = {tmp.path() / "srv" / "server.out", tmp.path() / "srv" / "nvr-server.json"};
  for (const auto& e : fs::recursive_directory_iterator(srv.dataDir()))
    if (e.is_regular_file() && (e.path().filename().string().rfind("audit", 0) == 0 || e.path().extension() == ".jsonl" ||
                                e.path().extension() == ".log"))
      files.push_back(e.path());
  ASSERT_GE(files.size(), 3u);
  for (const auto& f : files)
    EXPECT_EQ(slurpFile(f).find(kFilePw), std::string::npos) << nvr::test::utf8Path(f) << " 에 비밀번호가 있다";
}
