#include "app/doctor.h"

#include <kcrypto/kcrypto.h>

#include <iostream>
#include <sstream>

#include "app/diag_package.h"
#include "app/doctor_checks.h"
#include "app/service_host.h"
#include "nvrcore/edition.h"

namespace nvr::server::app {

namespace {

constexpr const char* kRdpKey = "remote_desktop";

// 콘솔(--doctor) 실행의 점검 입력 — 설정 · 파일 · kcrypto 에서 읽는다(점검 논리는 doctor_checks.cpp).
DoctorInput consoleInput(const Config& cfg) {
  const Edition& ed = Edition::current();
  DoctorInput in;
  in.console = true;
  in.service_account = serviceAccountName(ed);
  in.acl_plan = planFolderAcls(cfg, ed, diag::executableDir());
  in.tls_enabled = cfg.tls.enabled;
  in.test_mode = cfg.test_mode;
  in.test_passphrase = cfg.key_store.test_passphrase.has_value() || cfg.key_store.provider == "test-passphrase";
  in.bootstrap_password_in_config = !cfg.bootstrap_admin_password.empty();
  for (const auto& rel : bootstrapSecretFiles()) {
    std::error_code ec;
    if (std::filesystem::exists(cfg.data_dir / rel, ec)) in.leftover_files.push_back(rel);
  }
  in.kc_approved = kc_get_state() == KC_STATE_APPROVED;
  return in;
}

// /proc/net/tcp 표에서 수신 대기(상태 0A) 중인 원격 제어 포트를 찾는다. 줄 형식:
//   "  0: 00000000:0D3D 00000000:0000 0A …" — 둘째 칸이 지역 주소:포트(16진), 넷째 칸이 상태.
std::optional<int> listeningRemotePort(const std::string& table) {
  std::istringstream in(table);
  std::string line;
  std::getline(in, line);  // 머리줄
  while (std::getline(in, line)) {
    std::istringstream f(line);
    std::string sl, local, remote, st;
    if (!(f >> sl >> local >> remote >> st) || st != "0A") continue;
    const auto colon = local.rfind(':');
    if (colon == std::string::npos) continue;
    int port = 0;
    try {
      port = std::stoi(local.substr(colon + 1), nullptr, 16);
    } catch (const std::exception&) {
      continue;
    }
    if (port == 3389 || (port >= 5900 && port <= 5909)) return port;
  }
  return std::nullopt;
}

}  // namespace

RemoteDesktopState remoteDesktopFromRegistry(std::optional<uint32_t> policy, std::optional<uint32_t> control) {
  RemoteDesktopState s;
  s.applicable = true;
  if (policy) {
    s.enabled = *policy == 0;
    s.evidence = "정책 fDenyTSConnections=" + std::to_string(*policy);
  } else if (control) {
    s.enabled = *control == 0;
    s.evidence = "fDenyTSConnections=" + std::to_string(*control);
  } else {
    s.evidence = "fDenyTSConnections 를 읽지 못했다";
  }
  return s;
}

RemoteDesktopState remoteDesktopFromProcNetTcp(const std::string& tcp, const std::string& tcp6) {
  RemoteDesktopState s;
  s.applicable = true;
  if (tcp.empty() && tcp6.empty()) {
    s.evidence = "/proc/net/tcp 를 읽지 못했다";
    return s;
  }
  auto port = listeningRemotePort(tcp);
  if (!port) port = listeningRemotePort(tcp6);
  s.enabled = port.has_value();
  s.evidence = port ? "tcp " + std::to_string(*port) + " 수신 대기" : "RDP · VNC 포트 수신 대기 없음";
  return s;
}

DoctorItem judgeRemoteDesktop(const RemoteDesktopState& s, bool certified) {
  if (!s.applicable) return {kRdpKey, "ok", "원격 데스크톱: 이 플랫폼은 해당 없음"};
  if (!s.enabled) return {kRdpKey, "warn", "원격 데스크톱: 확인하지 못했다(" + s.evidence + ")"};
  if (!*s.enabled) return {kRdpKey, "ok", "원격 데스크톱: 꺼짐(" + s.evidence + ")"};
  return {kRdpKey, certified ? "fail" : "warn",
          "원격 데스크톱: 켜짐(" + s.evidence + ") — 서버 PC 의 원격 제어 연결을 끈다" +
              (certified ? "(인증 구성에서 금지)" : "")};
}

int runDoctorCommand(const Config& cfg, const std::vector<std::string>& args) {
  bool as_json = false;
  for (const auto& a : args) {
    if (a != "--json") {
      std::cerr << "usage: nvr-server --doctor [--json]\n";
      return 2;
    }
    as_json = true;
  }
  // R22.2 표 첫 묶음(계정 · 폴더 ACL · 금지 설정 · 남은 비밀 · 암호 모듈) 뒤에 원격 데스크톱(D5).
  auto probe = makeHostProbe();
  std::vector<DoctorItem> items = runDoctorChecks(consoleInput(cfg), *probe);
  items.push_back(judgeRemoteDesktop(probeRemoteDesktop(), cfg.product.profile == "certified"));
  bool failed = false;
  nlohmann::json out = {{"items", nlohmann::json::array()}};
  for (const auto& it : items) {
    failed = failed || it.result == "fail";
    out["items"].push_back({{"key", it.key}, {"result", it.result}, {"reason", it.reason}});
    if (!as_json) std::cout << "[" << it.result << "] " << it.key << " — " << it.reason << "\n";
  }
  if (as_json) std::cout << out.dump() << "\n";
  return failed ? 1 : 0;
}

void registerDoctorRoutes(api::ApiServer&, api::RouteContext&) {}

void doctorStartup(api::RouteContext&) {}

nlohmann::json doctorSnapshot(api::RouteContext&) { return nullptr; }

}  // namespace nvr::server::app
