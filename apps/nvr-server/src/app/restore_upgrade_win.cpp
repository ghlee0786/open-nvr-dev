// --restore-upgrade 의 서비스 조작(Windows) — 서비스 관리자로 정지 · 시작하고, 서비스 등록의 실행 파일 경로에서 프로그램 폴더를 찾는다.
#include "app/restore_upgrade.h"

#include <windows.h>

#include <chrono>
#include <thread>
#include <vector>

#include "nvrcore/edition.h"

namespace nvr::server::app {

namespace {

struct Sc {
  SC_HANDLE h = nullptr;
  explicit Sc(SC_HANDLE x) : h(x) {}
  ~Sc() {
    if (h) CloseServiceHandle(h);
  }
};

std::wstring serviceName() {
  const std::string n = nvr::Edition::current().serviceName();
  return std::wstring(n.begin(), n.end());
}

bool waitState(SC_HANDLE svc, DWORD want) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(90);
  SERVICE_STATUS ss{};
  while (std::chrono::steady_clock::now() < end) {
    if (!QueryServiceStatus(svc, &ss)) return false;
    if (ss.dwCurrentState == want) return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
  }
  return false;
}

}  // namespace

RestoreServiceOps platformRestoreOps() {
  RestoreServiceOps o;
  o.stop = [] {
    Sc scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!scm.h) return false;
    Sc svc(OpenServiceW(scm.h, serviceName().c_str(), SERVICE_STOP | SERVICE_QUERY_STATUS));
    if (!svc.h) return GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST;
    SERVICE_STATUS ss{};
    if (QueryServiceStatus(svc.h, &ss) && ss.dwCurrentState == SERVICE_STOPPED) return true;
    ControlService(svc.h, SERVICE_CONTROL_STOP, &ss);
    return waitState(svc.h, SERVICE_STOPPED);
  };
  o.start = [] {
    Sc scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!scm.h) return false;
    Sc svc(OpenServiceW(scm.h, serviceName().c_str(), SERVICE_START | SERVICE_QUERY_STATUS));
    if (!svc.h) return false;
    if (!StartServiceW(svc.h, 0, nullptr) && GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) return false;
    return waitState(svc.h, SERVICE_RUNNING);
  };
  o.program_dir = []() -> std::filesystem::path {
    Sc scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    if (!scm.h) return {};
    Sc svc(OpenServiceW(scm.h, serviceName().c_str(), SERVICE_QUERY_CONFIG));
    if (!svc.h) return {};
    DWORD need = 0;
    QueryServiceConfigW(svc.h, nullptr, 0, &need);
    std::vector<BYTE> buf(need);
    auto* qc = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(buf.data());
    if (!QueryServiceConfigW(svc.h, qc, need, &need) || !qc->lpBinaryPathName) return {};
    std::wstring bin = qc->lpBinaryPathName;  // "C:\…\nvr-server.exe" --service …
    if (!bin.empty() && bin[0] == L'"') bin = bin.substr(1, bin.find(L'"', 1) - 1);
    else bin = bin.substr(0, bin.find(L' '));
    return std::filesystem::path(bin).parent_path();
  };
  return o;
}

}  // namespace nvr::server::app
