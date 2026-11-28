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
  // 설정 파일에는 비밀번호가 없다(--setup 이 만든 설정과 같다). 첫 로그인 때 바꾸게 한다(bootstrap.admin_must_change, 리뷰 dba1 M1).
  ServerProcess srv(tmp.path() / "srv", {{"bootstrap_admin_password", ""},
                                         {"bootstrap", {{"admin_username", kAdminUser}, {"admin_must_change", true}}}});
  fs::create_directories(srv.dataDir());
  // 메모장 · echo 로 만든 파일처럼 BOM · 끝 줄바꿈이 붙어도 검사(--validate-setup)와 같은 규칙으로 잘라 쓴다(리뷰 dba1 M2)
  std::ofstream(srv.dataDir() / "admin-password.txt", std::ios::binary) << "\xEF\xBB\xBF" << kFilePw << " \r\n";
  srv.start();
  json resp;
  EXPECT_FALSE(srv.login(kAdminUser, kFilePw, &resp).empty()) << srv.output();
  EXPECT_EQ(resp.value("must_change_password", false), true) << resp.dump();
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
