// 오류 코드 표 일치(PRD R12.3 · spare 22): sendError 는 표(dto::kErrorCodes) 밖의 code 를 internal 로 바꿔 보낸다 —
// 라우트가 새 코드를 쓰고 표에 더하지 않으면 조용히 500 이 된다(camera_failed · memo_required 에서 두 번). 그래서
// ① PRD 오류 표의 코드 = kErrorCodes(양쪽 모두), ② 서버 소스에서 오류 코드를 받는 자리(sendError 등)에 쓴 문자열
// 상수가 모두 kErrorCodes 에 있는지 본다. 변수로 넘기는 코드는 그 값을 만드는 자리(CameraFieldError{…} 등)를 본다.
#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>
#include <spdlog/sinks/base_sink.h>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "api/api_server.h"
#include "nvrcore/dto.h"
#include "nvrcore/log.h"

namespace fs = std::filesystem;

namespace {

std::string readText(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

fs::path prdPath() {
  for (const auto& e : fs::directory_iterator(fs::path(NVR_SOURCE_DIR) / "docs" / "prds")) {
    const auto name = e.path().filename().string();
    if (name.rfind("2026-10-23-nvr-", 0) == 0 && e.path().extension() == ".md") return e.path();
  }
  return {};
}

// PRD R12.3 오류 표의 첫 칸에 쓴 코드들(한 칸에 `a` · `b` 처럼 여럿일 수 있다)
std::set<std::string> prdCodes() {
  const auto text = readText(prdPath());
  const auto head = text.find("**R12.3 ");
  if (head == std::string::npos) return {};
  std::istringstream in(text.substr(head));
  std::string line;
  std::set<std::string> out;
  bool table = false;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("|", 0) != 0) {
      if (table) break;  // 표가 끝났다
      continue;
    }
    table = true;
    const auto cell = line.substr(1, line.find('|', 1) - 1);
    static const std::regex code("`([a-z][a-z0-9_]*)`");
    for (std::sregex_iterator it(cell.begin(), cell.end(), code), end; it != end; ++it) out.insert((*it)[1]);
  }
  return out;
}

// 주석을 지운다(문자열 · raw 문자열 안의 // 는 둔다)
std::string stripComments(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size();) {
    if (s.compare(i, 2, "R\"") == 0 && (i == 0 || !(std::isalnum(static_cast<unsigned char>(s[i - 1])) || s[i - 1] == '_'))) {
      const auto open = s.find('(', i + 2);
      const auto close = s.find(")" + s.substr(i + 2, open - i - 2) + "\"", open);
      const auto end = close == std::string::npos ? s.size() : close + (open - i - 2) + 2;
      out += s.substr(i, end - i);
      i = end;
    } else if (s[i] == '"' || s[i] == '\'') {
      const char q = s[i];
      size_t j = i + 1;
      while (j < s.size() && s[j] != q && s[j] != '\n') j += s[j] == '\\' ? 2 : 1;
      out += s.substr(i, j + 1 - i);
      i = j + 1;
    } else if (s.compare(i, 2, "//") == 0) {
      i = s.find('\n', i);
      if (i == std::string::npos) i = s.size();
    } else if (s.compare(i, 2, "/*") == 0) {
      const auto e = s.find("*/", i + 2);
      i = e == std::string::npos ? s.size() : e + 2;
    } else {
      out += s[i++];
    }
  }
  return out;
}

// pos 에서 시작하는 호출 · 중괄호 초기화의 인자들(괄호 · 문자열을 지켜 쉼표로 나눈다). pos 는 여는 ( 또는 { 바로 뒤.
std::vector<std::string> args(const std::string& s, size_t pos) {
  std::vector<std::string> out(1);
  int depth = 0;
  for (size_t i = pos; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '"') {
      size_t j = i + 1;
      while (j < s.size() && s[j] != '"') j += s[j] == '\\' ? 2 : 1;
      out.back() += s.substr(i, j + 1 - i);
      i = j;
      continue;
    }
    if (c == '(' || c == '{' || c == '[') ++depth;
    if (c == ')' || c == '}' || c == ']') {
      if (depth-- == 0) return out;
    }
    if (c == ',' && depth == 0) out.emplace_back();
    else out.back() += c;
  }
  return out;
}

struct Sink {
  const char* name;  // 호출 이름 + 여는 괄호
  size_t index;      // 오류 코드 인자의 자리
};

// 오류 코드를 받아 그대로 응답(REST · Media)에 싣는 자리
const Sink kSinks[] = {
    {"sendError(", 2},       {"sendFailure(", 1},     {"deny(", 5},        {"itemError(", 1},
    {"ExportError(", 1},     {"PolicyViolation(", 1}, {"CameraFieldError{", 0}, {"rejectHello(", 0},
    {"error(sid,", 1},
};

// 실행 시점 그물(리뷰2 7b22 MINOR ①): 소스 훑기가 못 보는 변수 경로(fail("xyz") 처럼 코드를 변수로 넘김)도
// 잡는다. sendError 는 표 밖 코드를 internal 로 바꾸며 api.unknown_error_code 를 로그에 남긴다 — 이 시험 실행
// 파일(nvrsrv_api_test)의 모든 시험에서 그 로그가 나오면 그 시험을 실패시킨다.
class UnknownCodeSink final : public spdlog::sinks::base_sink<std::mutex> {
 protected:
  void sink_it_(const spdlog::details::log_msg& msg) override {
    const std::string_view text(msg.payload.data(), msg.payload.size());
    if (text.find("\"api.unknown_error_code\"") != std::string_view::npos)
      ADD_FAILURE() << "오류 코드 표(kErrorCodes)에 없는 코드를 보냈다: " << text;
  }
  void flush_() override {}
};

class UnknownCodeNet final : public ::testing::Environment {
 public:
  void SetUp() override { nvr::log::get()->sinks().push_back(std::make_shared<UnknownCodeSink>()); }
};

[[maybe_unused]] auto* const g_unknown_code_net = ::testing::AddGlobalTestEnvironment(new UnknownCodeNet);

struct Use {
  std::string code, where;
};

std::vector<Use> sourceCodes() {
  std::vector<Use> out;
  static const std::regex literal("\"([^\"\\\\]*)\"");
  for (const auto& e : fs::recursive_directory_iterator(fs::path(NVR_SOURCE_DIR) / "apps" / "nvr-server" / "src")) {
    const auto ext = e.path().extension();
    if (ext != ".cpp" && ext != ".h") continue;
    const auto src = stripComments(readText(e.path()));
    for (const auto& sink : kSinks) {
      const std::string name = sink.name;
      for (auto p = src.find(name); p != std::string::npos; p = src.find(name, p + 1)) {
        if (p > 0 && (std::isalnum(static_cast<unsigned char>(src[p - 1])) || src[p - 1] == '_')) continue;
        const auto a = args(src, p + name.find_first_of("({") + 1);
        if (a.size() <= sink.index) continue;  // 선언 · 다른 모양
        const auto& arg = a[sink.index];
        for (std::sregex_iterator it(arg.begin(), arg.end(), literal), end; it != end; ++it)
          out.push_back({(*it)[1], e.path().filename().string() + " " + name});
      }
    }
  }
  return out;
}

}  // namespace

TEST(ErrorCodes, PrdTableMatchesRegistry) {
  ASSERT_FALSE(prdPath().empty()) << "PRD 파일을 못 찾았다";
  const auto prd = prdCodes();
  ASSERT_GT(prd.size(), 40u) << "PRD R12.3 표를 못 읽었다";
  const std::set<std::string> reg(std::begin(nvr::dto::kErrorCodes), std::end(nvr::dto::kErrorCodes));
  for (const auto& c : prd) EXPECT_TRUE(reg.count(c)) << "PRD 오류 표에만 있고 kErrorCodes 에 없다: " << c;
  for (const auto& c : reg) EXPECT_TRUE(prd.count(c)) << "kErrorCodes 에만 있고 PRD 오류 표에 없다: " << c;
}

TEST(ErrorCodes, EveryCodeTheServerSendsIsRegistered) {
  const auto uses = sourceCodes();
  // 훑개가 망가져 아무것도 못 찾으면 시험이 헛돈다 — 알려진 자리가 잡히는지 본다
  ASSERT_GT(uses.size(), 150u);
  for (const char* known : {"camera_failed", "out_of_camera_subnet", "login_failed", "sod_conflict", "revoked"})
    EXPECT_TRUE(std::any_of(uses.begin(), uses.end(), [&](const Use& u) { return u.code == known; })) << known;
  for (const auto& u : uses)
    EXPECT_TRUE(nvr::dto::isErrorCode(u.code)) << "오류 코드 표(kErrorCodes · PRD R12.3)에 없는 코드: \"" << u.code
                                               << "\" — " << u.where;
}

// 그물이 실제로 거는지 — 표 밖 코드는 internal 로 나가고 이 시험은 실패로 잡힌다
TEST(ErrorCodes, RuntimeNetFailsTestOnUnknownCode) {
  httplib::Response res;
  EXPECT_NONFATAL_FAILURE(nvr::server::api::sendError(res, 400, "no_such_code_xyz", "x"), "no_such_code_xyz");
  EXPECT_EQ(nlohmann::json::parse(res.body)["error"]["code"], "bad_request");
  httplib::Response ok;
  nvr::server::api::sendError(ok, 409, "conflict", "x");  // 표 안의 코드는 그물에 걸리지 않는다
  EXPECT_EQ(nlohmann::json::parse(ok.body)["error"]["code"], "conflict");
}
