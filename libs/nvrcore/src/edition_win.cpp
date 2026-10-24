#include <cstdlib>
#include <filesystem>
#include <string>

namespace nvr::detail {

std::filesystem::path envPath(const char* name) {
  // getenv 는 ANSI 코드 페이지로 주므로 넓은 문자로 읽는다(%LOCALAPPDATA% 의 사용자 이름이 한글일 수 있다).
  std::wstring wname;
  for (const char* p = name; *p; ++p) wname.push_back(static_cast<wchar_t>(*p));
  const wchar_t* v = _wgetenv(wname.c_str());
  return v ? std::filesystem::path(v) : std::filesystem::path();
}

}  // namespace nvr::detail
