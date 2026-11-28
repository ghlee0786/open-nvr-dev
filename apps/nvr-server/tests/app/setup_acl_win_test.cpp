// --setup 의 데이터 폴더 권한(Windows, PRD R22.13 · R22.1): 첫 관리자 비밀번호 파일을 쓰기 전에 데이터 폴더를 부모 상속을 끊고
// Administrators · SYSTEM · 설치를 돌린 계정(그리고 서비스 계정이 이미 있으면 그 계정)만 남긴다 — ProgramData 의 Users 읽기를 물려받지 않게.
// 비밀번호 파일은 그 ACL 을 물려받는다. 뒤에 --install-service 가 같은 폴더를 Administrators · 서비스 계정으로 다시 건다.
#include <gtest/gtest.h>

#include <windows.h>

#include <aclapi.h>
#include <sddl.h>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <vector>

#include <nlohmann/json.hpp>

#include "app/setup_command.h"
#include "support/test_support.h"

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

std::vector<BYTE> wellKnown(WELL_KNOWN_SID_TYPE t) {
  std::vector<BYTE> sid(SECURITY_MAX_SID_SIZE);
  DWORD n = static_cast<DWORD>(sid.size());
  EXPECT_TRUE(CreateWellKnownSid(t, nullptr, sid.data(), &n));
  return sid;
}

// path 의 DACL: 상속을 끊었는가(PROTECTED) · 허용 항목의 SID 문자열
bool dacl(const fs::path& path, bool* is_protected, std::vector<std::string>* sids) {
  PACL acl = nullptr;
  PSECURITY_DESCRIPTOR sd = nullptr;
  if (GetNamedSecurityInfoW(path.wstring().c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &acl,
                            nullptr, &sd) != ERROR_SUCCESS)
    return false;
  SECURITY_DESCRIPTOR_CONTROL ctl = 0;
  DWORD rev = 0;
  GetSecurityDescriptorControl(sd, &ctl, &rev);
  *is_protected = (ctl & SE_DACL_PROTECTED) != 0;
  for (DWORD i = 0; acl && i < acl->AceCount; ++i) {
    void* ace = nullptr;
    if (!GetAce(acl, i, &ace)) continue;
    auto* h = static_cast<ACE_HEADER*>(ace);
    if (h->AceType != ACCESS_ALLOWED_ACE_TYPE) continue;
    LPWSTR s = nullptr;
    ConvertSidToStringSidW(&static_cast<ACCESS_ALLOWED_ACE*>(ace)->SidStart, &s);
    const std::wstring w = s;
    LocalFree(s);
    sids->push_back(std::string(w.begin(), w.end()));
  }
  LocalFree(sd);
  return true;
}

std::string selfSid() {
  HANDLE tok = nullptr;
  EXPECT_TRUE(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok));
  std::vector<BYTE> buf(256);
  DWORD n = 0;
  EXPECT_TRUE(GetTokenInformation(tok, TokenUser, buf.data(), static_cast<DWORD>(buf.size()), &n));
  CloseHandle(tok);
  LPWSTR s = nullptr;
  ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid, &s);
  const std::wstring w = s;
  LocalFree(s);
  return std::string(w.begin(), w.end());
}

std::string sidString(std::vector<BYTE> sid) {
  LPWSTR s = nullptr;
  ConvertSidToStringSidW(sid.data(), &s);
  const std::wstring w = s;
  LocalFree(s);
  return std::string(w.begin(), w.end());
}

}  // namespace

TEST(SetupAcl, DataDirAndPasswordFileAreAdminsAndSystemOnly) {
  nvr::test::TempDir tmp;
  const fs::path data = tmp.path() / "data", pw = tmp.path() / "pw.in";
  std::ofstream(pw, std::ios::binary) << "Setup#2026strong!";
  const auto u8 = [](const fs::path& p) {
    const auto s = p.u8string();
    return std::string(s.begin(), s.end());
  };
  const json values = {{"Scope", "InstallType,AdminUser,AdminPasswordFile"}, {"InstallType", "single"},
                       {"DataDir", u8(data)},                                 {"AdminUser", "opsadmin"},
                       {"AdminPasswordFile", u8(pw)}, {"AdminMustChange", "1"}};
  std::ofstream(tmp.path() / "answers.json", std::ios::binary) << values.dump();
  std::ostringstream out;
  ASSERT_EQ(nvr::server::app::runSetupCommand(tmp.path() / "nvr-server.json", tmp.path() / "answers.json", out), 0)
      << out.str();

  const std::string admins = sidString(wellKnown(WinBuiltinAdministratorsSid)), system = sidString(wellKnown(WinLocalSystemSid)),
                    self = selfSid();
  for (const fs::path& p : {data, data / "admin-password.txt"}) {
    SCOPED_TRACE(u8(p));
    bool prot = false;
    std::vector<std::string> sids;
    ASSERT_TRUE(dacl(p, &prot, &sids));
    if (p == data) EXPECT_TRUE(prot) << "부모(임시 폴더 · ProgramData) 상속을 끊지 않았다";
    ASSERT_FALSE(sids.empty());
    for (const auto& s : sids)
      EXPECT_TRUE(s == admins || s == system || s == self || s.rfind("S-1-5-80-", 0) == 0)  // S-1-5-80-* = NT SERVICE\…
          << "관리자 · SYSTEM · 설치한 계정 · 서비스 계정 밖의 항목: " << s;
    EXPECT_TRUE(std::find(sids.begin(), sids.end(), std::string("S-1-1-0")) == sids.end()) << "Everyone";
    EXPECT_TRUE(std::find(sids.begin(), sids.end(), std::string("S-1-5-32-545")) == sids.end()) << "Users";
  }
}
