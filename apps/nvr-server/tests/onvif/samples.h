#pragma once
// 고정 샘플 XML 읽기 — data/<제조사>/<접두사>_<동작>.xml (접두사는 요청 봉투의 tds · trt · tr2 · tptz · timg · tev · tmd)
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace onvif_test {

inline std::filesystem::path dataDir() {
  return std::filesystem::path(NVR_SOURCE_DIR) / "apps" / "nvr-server" / "tests" / "onvif" / "data";
}

// 없으면 ""
inline std::string sample(const std::string& rel) {
  std::ifstream in(dataDir() / rel, std::ios::binary);
  std::ostringstream s;
  s << in.rdbuf();
  return s.str();
}

}  // namespace onvif_test
