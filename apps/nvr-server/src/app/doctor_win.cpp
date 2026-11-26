// 자가 진단의 Windows 부분 — 원격 데스크톱 켜짐은 fDenyTSConnections(그룹 정책 값이 있으면 그것)로 본다.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "app/doctor.h"

namespace nvr::server::app {

namespace {

std::optional<uint32_t> regDword(const wchar_t* key, const wchar_t* value) {
  DWORD v = 0, size = sizeof(v);
  if (RegGetValueW(HKEY_LOCAL_MACHINE, key, value, RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS)
    return std::nullopt;
  return static_cast<uint32_t>(v);
}

}  // namespace

RemoteDesktopState probeRemoteDesktop() {
  return remoteDesktopFromRegistry(
      regDword(L"SOFTWARE\\Policies\\Microsoft\\Windows NT\\Terminal Services", L"fDenyTSConnections"),
      regDword(L"SYSTEM\\CurrentControlSet\\Control\\Terminal Server", L"fDenyTSConnections"));
}

}  // namespace nvr::server::app
