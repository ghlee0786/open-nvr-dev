#include "app/validate_setup.h"

#include <fstream>
#include <iostream>
#include <map>
#include <nlohmann/json.hpp>

#include "app/setup_checks.h"
#include "record/paths.h"

namespace nvr::server::app {

namespace {

int usage(const char* why) {
  std::cerr << "nvr-server --validate-setup: " << why << "\n"
            << "usage: nvr-server --validate-setup <값 JSON> --out <결과 JSON>\n";
  return 2;
}

}  // namespace

// 인자 · 입력 오류는 결과 파일을 만들지 않고 2 — 설치 관리자는 결과 파일이 없으면 기본 검사로 대신한다.
// 결과는 계약 그대로 {"items":[{"key","result","reason"}]}(UTF-8), error 항목이 하나라도 있으면 1, 아니면 0.
int runValidateSetup(const std::vector<std::string>& raw_args) {
  const auto args = utf8ValidateArgs(raw_args);
  if (args.size() != 3 || args[1] != "--out" || args[0].empty() || args[2].empty())
    return usage("인자가 맞지 않는다");

  std::map<std::string, std::string> values;
  try {
    std::ifstream in(record::fromUtf8(args[0]), std::ios::binary);
    if (!in) return usage("값 JSON 을 열지 못했다");
    const auto j = nlohmann::json::parse(in);
    if (!j.is_object()) return usage("값 JSON 은 객체여야 한다");
    for (const auto& [k, v] : j.items()) {
      if (v.is_string())
        values[k] = v.get<std::string>();
      else if (v.is_number() || v.is_boolean())
        values[k] = v.dump();
      else if (!v.is_null())
        return usage("값 JSON 의 값은 문자열이어야 한다");
    }
  } catch (const nlohmann::json::exception&) {
    return usage("값 JSON 을 읽지 못했다");
  }

  const auto items = checkSetup(values);
  nlohmann::json out = {{"items", nlohmann::json::array()}};
  bool failed = false;
  for (const auto& i : items) {
    out["items"].push_back({{"key", i.key}, {"result", i.result}, {"reason", i.reason}});
    failed = failed || i.result == "error";
  }
  const std::filesystem::path out_path = record::fromUtf8(args[2]);
  {
    std::ofstream f(out_path, std::ios::binary | std::ios::trunc);
    f << out.dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << "\n";
    if (!f.good()) {
      f.close();
      std::error_code ec;
      std::filesystem::remove(out_path, ec);
      return usage("결과 JSON 을 쓰지 못했다");
    }
  }
  return failed ? 1 : 0;
}

}  // namespace nvr::server::app
