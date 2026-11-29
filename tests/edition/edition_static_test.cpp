// 정적 검사(PRD R22.14 "이름은 한 곳에서"): 판 정보(libs/nvrcore 의 edition.*) 밖의 서버 · nvr-export · 공용 라이브러리
// 코드는 제품 폴더 이름(OpenNVR)과 판의 포트 숫자를 직접 쓰지 않는다 — 이름 · 포트는 nvr::Edition 에서만 꺼낸다.
// 주석은 설명으로 남길 수 있게 빼고 코드(문자열 리터럴 포함)만 본다. 시험 코드 · 클라이언트(다른 작업 몫)는 대상이 아니다.
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

// 주석을 지운 소스(줄 수는 그대로). 문자열 · 문자 리터럴 안의 "//" 는 주석이 아니다("tls://" 등).
std::string stripComments(const std::string& src) {
  std::string out;
  out.reserve(src.size());
  enum { Code, Line, Block, Str, Chr } st = Code;
  for (size_t i = 0; i < src.size(); ++i) {
    const char c = src[i];
    const char n = i + 1 < src.size() ? src[i + 1] : '\0';
    switch (st) {
      case Code:
        if (c == '/' && n == '/') {
          st = Line;
          ++i;
          continue;
        }
        if (c == '/' && n == '*') {
          st = Block;
          ++i;
          continue;
        }
        if (c == '"') st = Str;
        if (c == '\'') st = Chr;
        out += c;
        break;
      case Line:
        if (c == '\n') {
          st = Code;
          out += c;
        }
        break;
      case Block:
        if (c == '*' && n == '/') {
          st = Code;
          ++i;
        } else if (c == '\n') {
          out += c;
        }
        break;
      case Str:
      case Chr:
        out += c;
        if (c == '\\' && n != '\0') {
          out += n;
          ++i;
        } else if ((st == Str && c == '"') || (st == Chr && c == '\'') || c == '\n') {
          st = Code;
        }
        break;
    }
  }
  return out;
}

bool isSource(const fs::path& p) {
  const auto ext = p.extension().string();
  return ext == ".cpp" || ext == ".h" || ext == ".hpp" || ext == ".c";
}

std::vector<fs::path> sourcesUnder(const fs::path& dir) {
  std::vector<fs::path> files;
  if (!fs::exists(dir)) return files;
  for (const auto& e : fs::recursive_directory_iterator(dir))
    if (e.is_regular_file() && isSource(e.path())) files.push_back(e.path());
  return files;
}

}  // namespace

TEST(EditionStatic, StripCommentsKeepsStringLiterals) {
  EXPECT_EQ(stripComments("a // b\nc"), "a \nc");
  EXPECT_EQ(stripComments("x = \"tls://h:1\"; // y"), "x = \"tls://h:1\"; ");
  EXPECT_EQ(stripComments("a /* b\nc */ d"), "a \n d");
  EXPECT_EQ(stripComments("s = \"q\\\"//\"; c = '/';"), "s = \"q\\\"//\"; c = '/';");
}

TEST(EditionStatic, NoProductNameOrPortLiteralsOutsideEdition) {
  const fs::path root(u8"" NVR_SOURCE_DIR);
  std::vector<fs::path> files;
  for (const fs::path dir : {root / "apps" / "nvr-server" / "src", root / "apps" / "nvr-export" / "src"}) {
    const auto f = sourcesUnder(dir);
    files.insert(files.end(), f.begin(), f.end());
  }
  for (const auto& lib : fs::directory_iterator(root / "libs"))
    for (const char* sub : {"src", "include"}) {
      const auto f = sourcesUnder(lib.path() / sub);
      files.insert(files.end(), f.begin(), f.end());
    }
  ASSERT_GT(files.size(), 20u);

  // 판 정보 자신만 이름 · 포트를 가진다.
  const fs::path edition_h = root / "libs" / "nvrcore" / "include" / "nvrcore" / "edition.h";
  const fs::path edition_cpp = root / "libs" / "nvrcore" / "src" / "edition.cpp";
  // 판의 기본 포트(설치판 7443 · 7081 · 7444 · 평문 7080, 개발 판은 앞에 1)와 제품 폴더 이름(OpenNVR · OpenNVR-Dev · opennvr).
  const std::regex banned(R"((open-?nvr)|\b1?7(443|081|444|080)\b)", std::regex::icase);
  int checked = 0;
  for (const auto& f : files) {
    if (fs::equivalent(f, edition_h) || fs::equivalent(f, edition_cpp)) continue;
    std::ifstream in(f, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    std::istringstream code(stripComments(ss.str()));
    std::string line;
    for (int n = 1; std::getline(code, line); ++n)
      EXPECT_FALSE(std::regex_search(line, banned))
          << fs::relative(f, root).generic_string() << ":" << n << ": " << line;
    ++checked;
  }
  EXPECT_EQ(checked + 2, static_cast<int>(files.size()));  // edition.h · edition.cpp 만 빠진다
}

// 총괄 11-29 07:2x — Windows PowerShell 5.1 은 BOM 없는 .ps1 을 시스템 코드 페이지(cp949)로 읽는다. 한글 같은 ASCII 밖 글자가
// 든 스크립트가 BOM 없이 저장되면 주석 뒤 따옴표가 깨져 구문 분석이 실패한다(scripts/package-test.ps1 64 · 109행, 관리자 실행
// EXIT 1). scripts/ · installer/ 의 .ps1 은 ASCII 밖 글자가 있으면 UTF-8 BOM(EF BB BF)으로 시작해야 한다.
TEST(ScriptStatic, NonAsciiPowerShellScriptsStartWithUtf8Bom) {
  const fs::path root(u8"" NVR_SOURCE_DIR);
  int checked = 0;
  for (const char* dir : {"scripts", "installer"}) {
    if (!fs::exists(root / dir)) continue;
    for (const auto& e : fs::recursive_directory_iterator(root / dir)) {
      if (!e.is_regular_file() || e.path().extension() != ".ps1") continue;
      std::ifstream in(e.path(), std::ios::binary);
      const std::string body((std::istreambuf_iterator<char>(in)), {});
      ++checked;
      const bool non_ascii = std::any_of(body.begin(), body.end(), [](char c) { return static_cast<unsigned char>(c) > 0x7f; });
      if (!non_ascii) continue;
      EXPECT_EQ(body.rfind("\xEF\xBB\xBF", 0), 0u)
          << fs::relative(e.path(), root).generic_string() << ": ASCII 밖 글자가 있는데 UTF-8 BOM 이 없다";
    }
  }
  EXPECT_GT(checked, 10);
}

// 총괄 11-29 09:4x — 예약 작업(관리자)은 INNO_SETUP_DIR 없이 package-test 를 부른다. installer/build.ps1 이 F:\DevTools\InnoSetup6 만
// 보면 사용자 단위 설치(%LOCALAPPDATA%\Programs\Inno Setup 6)인 PC 에서 [0] 단계가 throw 한다. ISCC.exe 는
// INNO_SETUP_DIR → F:\DevTools\InnoSetup6 → LOCALAPPDATA\Programs → ProgramFiles(x86) → ProgramFiles 순서로 찾는다.
// 같은 찾기를 하는 installer/tests/run-tests.ps1 도 같다(총괄 09:5x).
TEST(ScriptStatic, InstallerBuildLooksForInnoSetupInStandardFolders) {
  const fs::path root(u8"" NVR_SOURCE_DIR);
  for (const char* rel : {"installer/build.ps1", "installer/tests/run-tests.ps1"}) {
    std::ifstream in(root / rel, std::ios::binary);
    ASSERT_TRUE(in) << rel << " 이 없다";
    const std::string body((std::istreambuf_iterator<char>(in)), {});
    size_t at = 0;
    for (const char* want : {"$env:INNO_SETUP_DIR", "F:\\DevTools\\InnoSetup6", "$env:LOCALAPPDATA \"Programs\\Inno Setup 6\"",
                             "${env:ProgramFiles(x86)} \"Inno Setup 6\"", "$env:ProgramFiles \"Inno Setup 6\""}) {
      const size_t pos = body.find(want, at);
      EXPECT_NE(pos, std::string::npos) << rel << " 에 " << want << " 가 (앞 후보 뒤에) 없다";
      if (pos != std::string::npos) at = pos;
    }
  }
}
