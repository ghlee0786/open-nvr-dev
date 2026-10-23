#pragma once
// rec_files.path 는 UTF-8 이다. Windows 의 path::string() 은 ANSI 코드 페이지라 한글 경로가 깨지므로 이것으로 바꾼다.
#include <filesystem>
#include <string>

namespace nvr::server::record {

inline std::string utf8Path(const std::filesystem::path& p) {
  const auto u = p.u8string();
  return std::string(u.begin(), u.end());
}

inline std::filesystem::path fromUtf8(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }

}  // namespace nvr::server::record
