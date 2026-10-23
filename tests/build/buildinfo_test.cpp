// 빌드 정보(작업 목록 O1, PRD R21.1 · R21.3): nvr_buildinfo.h 매크로 · exe 의 VERSIONINFO = 헤더 값.
#include <nvr_buildinfo.h>

#include <gtest/gtest.h>

#include <cstdio>
#include <filesystem>
#include <regex>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

// 매크로가 하나라도 빠지면 컴파일이 멈춘다.
#if !defined(NVR_PRODUCT_NAME) || !defined(NVR_PRODUCT_VERSION) || !defined(NVR_BUILD_NUMBER) || \
    !defined(NVR_GIT_COMMIT) || !defined(NVR_BUILD_TIME_UTC) || !defined(NVR_BUILD_PRESET) ||  \
    !defined(NVR_PROTO_VERSION)
#error "nvr_buildinfo.h 에 계약의 매크로가 모두 있어야 한다"
#endif
static_assert(NVR_PROTO_VERSION == 1);
static_assert(NVR_BUILD_NUMBER >= 0 && NVR_BUILD_NUMBER <= 65535);

TEST(BuildInfo, MacroValues) {
  EXPECT_STRNE(NVR_PRODUCT_NAME, "");
  EXPECT_TRUE(std::regex_match(NVR_PRODUCT_VERSION, std::regex(R"(\d+\.\d+\.\d+)"))) << NVR_PRODUCT_VERSION;
  EXPECT_TRUE(std::regex_match(NVR_GIT_COMMIT, std::regex("[0-9a-f]{40}|unknown"))) << NVR_GIT_COMMIT;
  EXPECT_TRUE(std::regex_match(NVR_BUILD_TIME_UTC, std::regex(R"(\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z)")))
      << NVR_BUILD_TIME_UTC;
  EXPECT_TRUE(std::regex_match(NVR_BUILD_PRESET, std::regex("none|dev|release|fuzz"))) << NVR_BUILD_PRESET;
}

#ifdef _WIN32
namespace {

struct FileVersion {
  unsigned file[4]{};
  unsigned product[4]{};
  std::wstring product_name;
  std::wstring product_version;
};

std::wstring widen(const char* s) { return std::wstring(s, s + std::char_traits<char>::length(s)); }

// GetFileVersionInfo 로 실행 파일의 VERSIONINFO 를 읽는다. 리소스가 없으면 실패를 남기고 false.
bool readVersion(const std::filesystem::path& exe, FileVersion& out) {
  DWORD handle = 0;
  DWORD size = GetFileVersionInfoSizeW(exe.c_str(), &handle);
  if (size == 0) {
    ADD_FAILURE() << "VERSIONINFO 없음: " << exe.string() << " (오류 " << GetLastError() << ")";
    return false;
  }
  std::vector<unsigned char> buf(size);
  if (!GetFileVersionInfoW(exe.c_str(), 0, size, buf.data())) {
    ADD_FAILURE() << "GetFileVersionInfoW 실패: " << exe.string();
    return false;
  }
  VS_FIXEDFILEINFO* fixed = nullptr;
  UINT len = 0;
  if (!VerQueryValueW(buf.data(), L"\\", reinterpret_cast<void**>(&fixed), &len) || !fixed) {
    ADD_FAILURE() << "VS_FIXEDFILEINFO 없음: " << exe.string();
    return false;
  }
  out.file[0] = HIWORD(fixed->dwFileVersionMS);
  out.file[1] = LOWORD(fixed->dwFileVersionMS);
  out.file[2] = HIWORD(fixed->dwFileVersionLS);
  out.file[3] = LOWORD(fixed->dwFileVersionLS);
  out.product[0] = HIWORD(fixed->dwProductVersionMS);
  out.product[1] = LOWORD(fixed->dwProductVersionMS);
  out.product[2] = HIWORD(fixed->dwProductVersionLS);
  out.product[3] = LOWORD(fixed->dwProductVersionLS);
  auto str = [&](const wchar_t* key) {
    wchar_t* v = nullptr;
    UINT n = 0;
    std::wstring path = std::wstring(L"\\StringFileInfo\\040904b0\\") + key;
    if (VerQueryValueW(buf.data(), path.c_str(), reinterpret_cast<void**>(&v), &n) && v && n > 0) return std::wstring(v);
    return std::wstring();
  };
  out.product_name = str(L"ProductName");
  out.product_version = str(L"ProductVersion");
  return true;
}

void expectMatchesHeader(const std::filesystem::path& exe) {
  FileVersion v;
  if (!readVersion(exe, v)) return;
  unsigned want[4]{};
  ASSERT_EQ(std::sscanf(NVR_PRODUCT_VERSION, "%u.%u.%u", &want[0], &want[1], &want[2]), 3);
  want[3] = NVR_BUILD_NUMBER;
  for (int i = 0; i < 4; ++i) {
    EXPECT_EQ(v.file[i], want[i]) << exe.string() << " FILEVERSION 칸 " << i;
    EXPECT_EQ(v.product[i], want[i]) << exe.string() << " PRODUCTVERSION 칸 " << i;
  }
  EXPECT_EQ(v.product_name, widen(NVR_PRODUCT_NAME)) << exe.string();
  EXPECT_EQ(v.product_version, widen(NVR_PRODUCT_VERSION)) << exe.string();
}

}  // namespace

TEST(BuildInfo, ServerResourceVersionMatchesHeader) {
#ifdef NVR_SERVER_EXE
  std::filesystem::path exe(NVR_SERVER_EXE);
  ASSERT_TRUE(std::filesystem::exists(exe)) << exe.string();
  expectMatchesHeader(exe);
#else
  GTEST_SKIP() << "nvr-server 대상이 없는 구성";
#endif
}

// 지연 호출이 nvr-server 만이 아니라 모든 exe 에 붙였는지 — 이 시험 실행 파일 자신으로 확인한다.
TEST(BuildInfo, OwnResourceVersionMatchesHeader) {
  wchar_t self[MAX_PATH];
  ASSERT_GT(GetModuleFileNameW(nullptr, self, MAX_PATH), 0u);
  expectMatchesHeader(self);
}
#endif
