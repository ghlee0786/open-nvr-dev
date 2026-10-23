// KWK 공급자 dpapi-machine(PRD R1.5, Windows 기본): KWK 를 CryptProtectData(머신 범위)로 감싼 블롭 <keys>/kwk.dpapi.
// 디스크 · 백업 사본을 다른 PC 로 가져가면 풀 수 없다. 같은 PC 의 로컬 관리자는 풀 수 있다(TPM 공급자는 2단계).
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

#include <kcrypto/secret_bytes.hpp>  // windows.h(WIN32_LEAN_AND_MEAN · NOMINMAX)

#include <wincrypt.h>
#include <dpapi.h>
#include <sddl.h>

#include "nvrstore/keys.h"

namespace nvr::store {

namespace {

constexpr size_t kKwkLen = 32;

[[noreturn]] void fail(const std::string& what) {
  throw std::runtime_error("keys(dpapi): " + what + " (GetLastError=" + std::to_string(GetLastError()) + ")");
}

std::filesystem::path blobPath(const KwkScope& s) { return s.keys_dir / "kwk.dpapi"; }

std::string entropyOf(const KwkScope& s) { return "nvr-kwk/2/" + s.node_id; }

// 블롭 파일의 DACL: SYSTEM 과 이 프로세스의 계정(서비스 계정)만, 상속 없음.
struct OwnerOnlyAcl {
  PSECURITY_DESCRIPTOR sd = nullptr;
  SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, FALSE};

  OwnerOnlyAcl() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) fail("OpenProcessToken 실패");
    DWORD n = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &n);
    std::string buf(n, '\0');
    LPWSTR sid = nullptr;
    const bool ok = GetTokenInformation(token, TokenUser, buf.data(), n, &n) &&
                    ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf.data())->User.Sid, &sid);
    CloseHandle(token);
    if (!ok) fail("현재 계정 SID 를 얻을 수 없다");
    const std::wstring sddl = std::wstring(L"D:P(A;;FA;;;SY)(A;;FA;;;") + sid + L")";
    LocalFree(sid);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &sd, nullptr))
      fail("보안 설명자를 만들 수 없다");
    sa.lpSecurityDescriptor = sd;
  }
  ~OwnerOnlyAcl() { LocalFree(sd); }
};

// 임시 이름에 (제한된 DACL 로) 쓰고 fsync 한 뒤 이름을 바꾼다.
void writeBlob(const std::filesystem::path& p, const DATA_BLOB& blob) {
  std::filesystem::create_directories(p.parent_path());
  std::filesystem::path tmp = p;
  tmp += ".tmp";
  OwnerOnlyAcl acl;
  HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, &acl.sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) fail("kwk.dpapi 를 만들 수 없다");
  DWORD n = 0;
  const bool ok = WriteFile(h, blob.pbData, blob.cbData, &n, nullptr) && n == blob.cbData && FlushFileBuffers(h);
  CloseHandle(h);
  if (!ok || !MoveFileExW(tmp.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    fail("kwk.dpapi 를 쓸 수 없다");
}

class DpapiKwkProvider : public IKwkProvider {
 public:
  std::string name() const override { return "dpapi-machine"; }

  kcrypto::SecretBytes create(const KwkScope& s, std::string& kdf) override {
    kdf.clear();
    kcrypto::SecretBytes kwk(kKwkLen);
    if (kc_random(kwk.data(), kwk.size()) != KC_OK) throw std::runtime_error("keys(dpapi): kc_random 실패");
    std::string ent = entropyOf(s);
    DATA_BLOB in{static_cast<DWORD>(kwk.size()), kwk.data()};
    DATA_BLOB entropy{static_cast<DWORD>(ent.size()), reinterpret_cast<BYTE*>(ent.data())};
    DATA_BLOB out{};
    if (!CryptProtectData(&in, L"nvr-kwk", &entropy, nullptr, nullptr,
                          CRYPTPROTECT_LOCAL_MACHINE | CRYPTPROTECT_UI_FORBIDDEN, &out))
      fail("CryptProtectData 실패");
    try {
      writeBlob(blobPath(s), out);
    } catch (...) {
      LocalFree(out.pbData);
      throw;
    }
    LocalFree(out.pbData);
    return kwk;
  }

  kcrypto::SecretBytes load(const KwkScope& s, const std::string&) override {
    std::ifstream f(blobPath(s), std::ios::binary);
    if (!f) throw std::runtime_error("keys(dpapi): kwk.dpapi 가 없다: " + blobPath(s).string());
    std::string data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::string ent = entropyOf(s);
    DATA_BLOB in{static_cast<DWORD>(data.size()), reinterpret_cast<BYTE*>(data.data())};
    DATA_BLOB entropy{static_cast<DWORD>(ent.size()), reinterpret_cast<BYTE*>(ent.data())};
    DATA_BLOB out{};
    if (!CryptUnprotectData(&in, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
      fail("CryptUnprotectData 실패 — 다른 PC 의 블롭이거나 node_id 가 다르다");
    kcrypto::SecretBytes kwk(out.pbData, out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    if (kwk.size() != kKwkLen) throw std::runtime_error("keys(dpapi): kwk.dpapi 의 KWK 길이가 32 가 아니다");
    return kwk;
  }

  void destroy(const KwkScope& s) override {
    const auto p = blobPath(s);
    std::error_code ec;
    const auto size = std::filesystem::file_size(p, ec);
    if (ec) return;
    {
      std::fstream f(p, std::ios::binary | std::ios::in | std::ios::out);
      const std::string zeros(static_cast<size_t>(size), '\0');
      f.write(zeros.data(), static_cast<std::streamsize>(zeros.size()));
    }
    std::filesystem::remove(p, ec);
  }
};

}  // namespace

std::unique_ptr<IKwkProvider> makeDpapiKwkProvider() { return std::make_unique<DpapiKwkProvider>(); }

}  // namespace nvr::store
