// 자가 진단의 Linux 부분 — 원격 제어(xrdp · VNC)는 수신 대기 포트로 본다(서비스 관리자에 묻지 않는다).
#include <fstream>
#include <iterator>

#include "app/doctor.h"

namespace nvr::server::app {

namespace {

std::string readAll(const char* path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

}  // namespace

RemoteDesktopState probeRemoteDesktop() {
  return remoteDesktopFromProcNetTcp(readAll("/proc/net/tcp"), readAll("/proc/net/tcp6"));
}

}  // namespace nvr::server::app
