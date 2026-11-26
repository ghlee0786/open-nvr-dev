#include "integrity/identity.h"

#include <kcrypto/kcrypto.h>
#include <nvr_buildinfo.h>
#include <openssl/crypto.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "integrity/integrity_monitor.h"
#include "nvrcore/encoding.h"

namespace nvr::server::integrity {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

fs::path modulePath(const void* addr) {
#ifdef _WIN32
  HMODULE h = nullptr;
  if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(addr), &h))
    return {};
  std::wstring buf(MAX_PATH, L'\0');
  for (;;) {
    const DWORD n = GetModuleFileNameW(h, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0) return {};
    if (n < buf.size()) return fs::path(buf.substr(0, n));
    buf.resize(buf.size() * 2);
  }
#else
  Dl_info info{};
  if (dladdr(addr, &info) == 0 || info.dli_fname == nullptr) return {};
  std::error_code ec;
  const fs::path p = fs::canonical(info.dli_fname, ec);
  return ec ? fs::path(info.dli_fname) : p;
#endif
}

fs::path executablePath() {
#ifdef _WIN32
  std::wstring buf(MAX_PATH, L'\0');
  for (;;) {
    const DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (n == 0) return {};
    if (n < buf.size()) return fs::path(buf.substr(0, n));
    buf.resize(buf.size() * 2);
  }
#else
  std::error_code ec;
  return fs::read_symlink("/proc/self/exe", ec);
#endif
}

std::string utf8(const fs::path& p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
}

// 파일의 SHA-256(hex). 읽지 못하거나 kcrypto 가 거부하면 null.
json fileSha256(const fs::path& p) {
  if (p.empty()) return nullptr;
  std::ifstream in(p, std::ios::binary);
  if (!in) return nullptr;
  const std::vector<uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  uint8_t d[32];
  if (kc_sha256(data.data(), data.size(), d) != KC_OK) return nullptr;
  return nvr::hexEncode(d);
}

// kc_module_info() = "kcrypto <모듈 버전> <빌드 식별자> …" 의 둘째 낱말
std::string kcryptoVersion() {
  const std::string info = kc_module_info();
  const size_t a = info.find(' ');
  if (a == std::string::npos) return info;
  const size_t b = info.find(' ', a + 1);
  return info.substr(a + 1, b == std::string::npos ? std::string::npos : b - a - 1);
}

json compute() {
  char build[16];
  std::snprintf(build, sizeof(build), "b%04d", NVR_BUILD_NUMBER);
  json binaries = json::array();
  const fs::path exe = executablePath();
  binaries.push_back({{"name", exe.empty() ? std::string("nvr-server") : utf8(exe.filename())},
                      {"version", NVR_PRODUCT_VERSION},
                      {"sha256", fileSha256(exe)}});
  // kcrypto 는 공유 라이브러리(모듈 경계)다 — 정적으로 묶인 구성이면 exe 와 같은 파일이라 따로 적지 않는다.
  const fs::path kc = modulePath(reinterpret_cast<const void*>(&kc_init));
  if (!kc.empty() && kc != exe)
    binaries.push_back({{"name", utf8(kc.filename())}, {"version", kcryptoVersion()}, {"sha256", fileSha256(kc)}});
  const fs::path manifest = IntegrityMonitor::findInstallDir() / "manifest.json";
  std::error_code ec;
  return {{"product", NVR_PRODUCT_NAME},
          {"version", NVR_PRODUCT_VERSION},
          {"build", build},
          {"commit", NVR_GIT_COMMIT},
          {"build_time_utc", NVR_BUILD_TIME_UTC},
          {"preset", NVR_BUILD_PRESET},
          {"binaries", binaries},
          {"manifest_sha256", fs::is_regular_file(manifest, ec) ? fileSha256(manifest) : json(nullptr)},
          {"openssl",
           {{"version_text", OpenSSL_version(OPENSSL_VERSION)},
            {"version_num", static_cast<uint64_t>(OpenSSL_version_num())}}},
          {"kcrypto", {{"module_info", kc_module_info()}}}};
}

}  // namespace

const json& productIdentity() {
  static const json identity = compute();
  return identity;
}

json publicIdentity() { return {{"product", NVR_PRODUCT_NAME}, {"version", NVR_PRODUCT_VERSION}}; }

}  // namespace nvr::server::integrity
