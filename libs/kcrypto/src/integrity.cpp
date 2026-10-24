// 무결성 시험(PRD R1.2 · R17.1): 자기 모듈 파일(kcrypto.dll / libkcrypto.so)의 HMAC-SHA256 을
// 빌드 후 단계가 옆에 둔 "<모듈 파일>.hmac"(16진수)과 비교한다.
#include <fstream>
#include <string>

#include <kcrypto/detail/bytes.hpp>

#include "integrity_mac.h"
#include "internal.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace kcrypto::internal {
namespace {

// 이 함수가 들어 있는 모듈(실행 파일이 아니라 kcrypto 공유 라이브러리)의 경로.
std::filesystem::path modulePath() {
#ifdef _WIN32
  HMODULE self = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&modulePath), &self))
    return {};
  std::wstring buf(MAX_PATH, L'\0');
  for (;;) {
    const DWORD n = GetModuleFileNameW(self, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0) return {};
    if (n < buf.size()) {
      buf.resize(n);
      return std::filesystem::path(buf);
    }
    buf.resize(buf.size() * 2);
  }
#else
  Dl_info info{};
  if (dladdr(reinterpret_cast<void*>(&modulePath), &info) == 0 || info.dli_fname == nullptr) return {};
  return std::filesystem::path(info.dli_fname);
#endif
}

}  // namespace

bool integrityMatches(std::string& why) {
  const std::filesystem::path self = modulePath();
  if (self.empty()) {
    why = "무결성 시험: 모듈 파일 경로를 찾지 못했다";
    return false;
  }
  std::filesystem::path hmacFile = self;
  hmacFile += ".hmac";
  std::string expected;
  {
    std::ifstream f(hmacFile);
    if (!(f >> expected)) {
      why = "무결성 시험: 기준값 파일이 없다(" + hmacFile.filename().string() + ")";
      return false;
    }
  }
  uint8_t mac[32];
  if (!fileHmacSha256(self, mac)) {
    why = "무결성 시험: 모듈 파일을 읽지 못했다";
    return false;
  }
  const bool ok = toHex(mac, sizeof(mac)) == expected;
  secureZero(mac, sizeof(mac));
  if (!ok) why = "무결성 시험: 모듈 HMAC-SHA256 불일치";
  return ok;
}

}  // namespace kcrypto::internal
