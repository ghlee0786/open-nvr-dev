// nvr-server --validate-setup 을 설치 관리자처럼 자식 프로세스로 부른다(installer/common/code.iss ExeValidate):
// 설정 파일 · 키 저장소 없이 돌고, 결과 · 표준 출력 · 표준 오류 어디에도 비밀번호 파일 내용이 없다.
#include <gtest/gtest.h>

#include <fstream>
#include <map>
#include <nlohmann/json.hpp>

#include "support/test_support.h"

namespace fs = std::filesystem;
using nvr::test::utf8Path;

namespace {

void writeFile(const fs::path& p, std::string_view text) {
  std::ofstream f(p, std::ios::binary);
  f << text;
}

std::string readFile(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

struct ExeRun {
  int code = -1;
  std::string result, output;
};

ExeRun runExe(const fs::path& dir, const std::map<std::string, std::string>& values, const std::string& tag) {
  const fs::path in = dir / (tag + "-values.json"), out = dir / (tag + "-result.json"), log = dir / (tag + ".log");
  writeFile(in, nlohmann::json(values).dump());
  nvr::test::Process p(NVR_SERVER_EXE, {"--validate-setup", utf8Path(in), "--out", utf8Path(out)}, log);
  ExeRun r;
  r.code = p.wait(120000).value_or(-1);
  if (fs::exists(out)) r.result = readFile(out);
  r.output = readFile(log);
  return r;
}

}  // namespace

TEST(ValidateSetupExe, ChildProcessResultAndNoSecretLeak) {
  nvr::test::TempDir dir;
  const std::string good = "Nvr#Install9x", bad = "Nvr#Abc9xyQ";
  writeFile(dir.path() / "good.pw", good);
  writeFile(dir.path() / "bad.pw", bad);
  std::map<std::string, std::string> v = {{"AdminUser", "admin"},
                                          {"AdminMustChange", "1"},
                                          {"AdminPasswordFile", utf8Path(dir.path() / "good.pw")},
                                          {"LogLevel", "debug"},
                                          {"Upgrade", "0"},
                                          {"Scope", "AdminUser,LogLevel"}};

  const ExeRun ok = runExe(dir.path(), v, "ok");
  EXPECT_EQ(ok.code, 0) << ok.output << ok.result;
  const auto items = nlohmann::json::parse(ok.result).at("items");
  bool warned = false;
  for (const auto& i : items) warned = warned || (i.at("key") == "LogLevel" && i.at("result") == "warn");
  EXPECT_TRUE(warned) << ok.result;

  v["AdminPasswordFile"] = utf8Path(dir.path() / "bad.pw");
  const ExeRun fail = runExe(dir.path(), v, "fail");
  EXPECT_EQ(fail.code, 1) << fail.output << fail.result;
  bool pw_error = false;
  const auto fail_json = nlohmann::json::parse(fail.result);
  for (const auto& i : fail_json.at("items"))
    pw_error = pw_error || (i.at("key") == "AdminPassword" && i.at("result") == "error");
  EXPECT_TRUE(pw_error) << fail.result;

  for (const ExeRun* r : {&ok, &fail}) {
    EXPECT_EQ(r->result.find(good), std::string::npos);
    EXPECT_EQ(r->result.find(bad), std::string::npos);
    EXPECT_EQ(r->output.find(good), std::string::npos);
    EXPECT_EQ(r->output.find(bad), std::string::npos);
  }

  // 인자 오류는 2 이고 결과 파일을 만들지 않는다(설치 관리자는 그때 기본 검사로 대신한다).
  const fs::path out = dir.path() / "never.json";
  nvr::test::Process p(NVR_SERVER_EXE, {"--validate-setup", utf8Path(dir.path() / "ok-values.json"), "-o", utf8Path(out)},
                       dir.path() / "usage.log");
  EXPECT_EQ(p.wait(120000).value_or(-1), 2);
  EXPECT_FALSE(fs::exists(out));
}
