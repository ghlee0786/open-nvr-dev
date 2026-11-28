// --setup 의 데이터 폴더 잠금(Windows) — 부모 상속을 끊고 Administrators · SYSTEM · 설치를 돌린 계정(설치판에서는 승격한 관리자)
// (· 서비스 계정이 이미 있으면 그 계정 수정)만.
// 뒤에 --install-service 가 같은 폴더를 Administrators · 서비스 계정으로 다시 걸며(service_host planFolderAcls) 하위 파일에
// 물려준다. 그 사이에도 비밀번호 파일을 Users 가 읽을 수 없다.
#include "app/setup_command.h"

#include <windows.h>

#include <aclapi.h>

#include <vector>

#include "app/service_host.h"
#include "nvrcore/edition.h"

namespace nvr::server::app {

bool restrictDataDir(const std::filesystem::path& dir, std::string* why) {
  struct Entry {
    std::vector<BYTE> sid;
    DWORD mask;
  };
  std::vector<Entry> entries;
  for (const auto t : {WinBuiltinAdministratorsSid, WinLocalSystemSid}) {
    Entry e{std::vector<BYTE>(SECURITY_MAX_SID_SIZE), FILE_ALL_ACCESS};
    DWORD n = static_cast<DWORD>(e.sid.size());
    if (!CreateWellKnownSid(t, nullptr, e.sid.data(), &n)) {
      *why = "잘 알려진 SID 를 만들지 못했다";
      return false;
    }
    entries.push_back(std::move(e));
  }
  {  // 설치를 돌린 계정
    HANDLE tok = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok)) {
      std::vector<BYTE> buf(256);
      DWORD n = 0;
      if (GetTokenInformation(tok, TokenUser, buf.data(), static_cast<DWORD>(buf.size()), &n)) {
        const PSID sid = reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid;
        Entry e{std::vector<BYTE>(GetLengthSid(sid)), FILE_ALL_ACCESS};
        CopySid(static_cast<DWORD>(e.sid.size()), e.sid.data(), sid);
        entries.push_back(std::move(e));
      }
      CloseHandle(tok);
    }
  }
  {  // 다시 설치 — 서비스 계정이 이미 있으면 쓰기를 남긴다(없으면 --install-service 가 더한다)
    Entry e{std::vector<BYTE>(SECURITY_MAX_SID_SIZE), FILE_GENERIC_READ | FILE_GENERIC_WRITE | FILE_GENERIC_EXECUTE | DELETE};
    DWORD n = static_cast<DWORD>(e.sid.size());
    wchar_t domain[256];
    DWORD dn = 256;
    SID_NAME_USE use;
    const std::string acct = serviceAccountName(nvr::Edition::current());
    const std::wstring w(acct.begin(), acct.end());
    // 서비스가 아직 없으면 LookupAccountName 이 「NT SERVICE」 권한 자체(S-1-5-80, 하위 값 없음 — 모든 서비스)를 돌려줄 수 있다.
    // 그 서비스의 SID(S-1-5-80-<하위 값 5개>)일 때만 넣는다.
    if (!acct.empty() && LookupAccountNameW(nullptr, w.c_str(), e.sid.data(), &n, domain, &dn, &use) &&
        *GetSidSubAuthorityCount(e.sid.data()) > 1)
      entries.push_back(std::move(e));
  }
  std::vector<EXPLICIT_ACCESS_W> ea;
  for (auto& e : entries) {
    EXPLICIT_ACCESS_W x{};
    x.grfAccessPermissions = e.mask;
    x.grfAccessMode = SET_ACCESS;
    x.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
    x.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    x.Trustee.ptstrName = reinterpret_cast<LPWSTR>(e.sid.data());
    ea.push_back(x);
  }
  PACL acl = nullptr;
  if (SetEntriesInAclW(static_cast<ULONG>(ea.size()), ea.data(), nullptr, &acl) != ERROR_SUCCESS) {
    *why = "ACL 을 만들지 못했다";
    return false;
  }
  std::wstring path = dir.wstring();
  const DWORD rc = SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT,
                                         DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                         acl, nullptr);
  LocalFree(acl);
  if (rc != ERROR_SUCCESS) {
    *why = "데이터 폴더 ACL 을 걸지 못했다(Win32 오류 " + std::to_string(rc) + ")";
    return false;
  }
  return true;
}

}  // namespace nvr::server::app
