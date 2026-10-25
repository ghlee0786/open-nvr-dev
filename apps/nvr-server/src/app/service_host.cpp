#include "app/service_host.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <system_error>

#include "app/watchdog.h"
#include "auth/audit_log.h"
#include "nvrcore/dto.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "nvrstore/event_index.h"
#include "record/paths.h"

namespace nvr::server::app {

namespace fs = std::filesystem;
using nlohmann::json;

namespace {

// 수명 훅 상태 — 훅은 runServer 의 주 스레드에서만 차례로 불린다.
struct HostState {
  std::unique_ptr<Watchdog> watchdog;
  fs::path marker;
  std::chrono::milliseconds limit = kWatchdogLimit;
  std::function<void()> on_stall;
};

HostState& state() {
  static HostState s;
  return s;
}

// "https://[::1]:7444/x" · "https://user@10.0.0.2:7444" → 호스트 부분.
std::string hostOf(std::string url) {
  if (auto p = url.find("://"); p != std::string::npos) url.erase(0, p + 3);
  url = url.substr(0, url.find_first_of("/?#"));
  if (auto at = url.rfind('@'); at != std::string::npos) url.erase(0, at + 1);
  if (!url.empty() && url.front() == '[') return url.substr(1, url.find(']') - 1);
  return url.substr(0, url.find(':'));
}

bool ipv4Literal(const std::string& s) {
  int parts = 0;
  size_t i = 0;
  while (i <= s.size()) {
    size_t j = s.find('.', i);
    if (j == std::string::npos) j = s.size();
    const std::string part = s.substr(i, j - i);
    if (part.empty() || part.size() > 3 || !std::all_of(part.begin(), part.end(), [](unsigned char c) {
          return std::isdigit(c) != 0;
        }) || std::stoi(part) > 255)
      return false;
    ++parts;
    i = j + 1;
  }
  return parts == 4;
}

bool ipv6Literal(const std::string& s) {
  return s.find(':') != std::string::npos && std::all_of(s.begin(), s.end(), [](unsigned char c) {
           return std::isxdigit(c) != 0 || c == ':' || c == '.';
         });
}

void writeMarker(const fs::path& marker) {
  std::ofstream f(marker, std::ios::binary | std::ios::trunc);
  f << json{{"started_us", nvr::nowUs()}}.dump();
}

// 표지가 남아 있으면 앞 실행이 정상 종료(serviceStopping)에 이르지 못한 것이다 — 비정상 종료 · 와치독 종료 ·
// 서비스 관리자의 강제 종료 · 전원 끊김. 감사(보안 분류)와 이벤트로 남긴다.
void recordUncleanShutdown(api::RouteContext& ctx, const fs::path& marker) {
  json previous;
  {
    std::ifstream f(marker, std::ios::binary);
    previous = json::parse(std::string(std::istreambuf_iterator<char>(f), {}), nullptr, false);
    if (previous.is_discarded()) previous = nullptr;
  }
  const json detail = {{"previous_run", previous}};
  nvr::log::json({{"level", "warn"}, {"event", "system.unclean_shutdown"}, {"previous_run", previous}});
  try {
    if (ctx.audit) {
      auth::AuditEvent ae;
      ae.action = "system.unclean_shutdown";
      ae.result = "failed";
      ae.reason = "run_marker_left";
      ae.detail = detail;
      ctx.audit->write(ae);
    }
    if (ctx.events) {
      nvr::dto::Event ev;
      ev.id = nvr::Uuid::generate().str();
      ev.type = "system.unclean_shutdown";
      ev.severity = 3;
      ev.start_us = nvr::nowUs();
      ev.source = "server";
      ev.data = detail;
      ctx.events->insert(ev);
    }
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "system.unclean_shutdown_record_failed"}, {"error", e.what()}});
  }
}

}  // namespace

std::string serviceAccountName(const Edition& ed) { return "NT SERVICE\\" + ed.serviceName(); }

std::vector<std::string> expectedFirewallRuleNames(const Edition& ed) {
  const std::string p = ed.productName();
  return {p + " REST (TLS)", p + " Media (TLS)", p + " Peer (mTLS)"};
}

FirewallPlan planFirewallRules(const Config& cfg, const Edition& ed, const std::vector<std::string>& client_cidrs,
                               const fs::path& program) {
  const auto names = expectedFirewallRuleNames(ed);
  FirewallPlan plan;
  // 대역을 받지 못하면 모든 주소가 아니라 로컬 서브넷으로 좁힌다(Windows 방화벽 키워드).
  const std::vector<std::string> clients = client_cidrs.empty() ? std::vector<std::string>{"LocalSubnet"} : client_cidrs;
  auto rule = [&](const std::string& name, uint16_t port, std::vector<std::string> remote) {
    FirewallRule r;
    r.name = name;
    r.local_ports = std::to_string(port);
    r.remote_addresses = std::move(remote);
    r.program = program;
    plan.rules.push_back(std::move(r));
  };
  rule(names[0], cfg.api_port, clients);
  rule(names[1], cfg.media_port, clients);

  // 단일 구성(피어 · 증인 없음)은 노드 간 포트를 열지 않는다(R21.5).
  std::vector<std::string> nodes = cfg.cluster.peers;
  if (!cfg.cluster.witness.empty()) nodes.push_back(cfg.cluster.witness);
  std::vector<std::string> ips;
  for (const auto& url : nodes) {
    const std::string host = hostOf(url);
    if (!ipv4Literal(host) && !ipv6Literal(host)) {
      plan.errors.push_back("피어 · 증인 주소 '" + url + "' 의 호스트가 IP 가 아니다 — 노드 간 규칙은 IP 로만 만든다");
      continue;
    }
    if (std::find(ips.begin(), ips.end(), host) == ips.end()) ips.push_back(host);
  }
  if (!ips.empty()) rule(names[2], cfg.peer_port, std::move(ips));
  return plan;
}

std::vector<FolderAclPlan> planFolderAcls(const Config& cfg, const Edition& ed, const fs::path& program_dir) {
  const std::string svc = serviceAccountName(ed);
  const std::string admins = "Administrators", system = "SYSTEM";
  const fs::path logs = cfg.log_dir.empty() ? ed.logDirFor(cfg.data_dir) : cfg.log_dir;
  return {
      {program_dir, admins, {{admins, "full"}, {svc, "read_execute"}}},
      {cfg.data_dir, admins, {{admins, "full"}, {svc, "modify"}}},
      // Administrators 는 항목 없이 소유자로만 둔다 — 키를 읽지는 못하고 소유권으로 ACL 을 되살릴 수만 있다.
      {cfg.data_dir / "keys", admins, {{svc, "modify"}, {system, "full"}}},
      {logs, admins, {{svc, "modify"}, {admins, "read"}}},
  };
}

void setWatchdogForTest(std::chrono::milliseconds limit, std::function<void()> on_stall) {
  state().limit = limit;
  state().on_stall = std::move(on_stall);
}

int runServiceCommand(const Config& cfg, const std::string& verb, const std::vector<std::string>& args) {
  if (verb == "--install-service") return service_platform::install(cfg, args);
  if (verb == "--uninstall-service") return service_platform::uninstall(cfg);
  std::cerr << "nvr-server " << verb << ": unsupported\n";
  return 2;
}

int servicePreflight(const Config& cfg, IHostProbe& probe) {
  (void)cfg;
  const HostAccount acc = probe.account();
  if (acc.local_system) {
    nvr::log::json({{"level", "critical"},
                    {"event", "server.localsystem_refused"},
                    {"account", acc.name},
                    {"expected", serviceAccountName(Edition::current())}});
    return 1;
  }
  return 0;
}

int servicePreflight(const Config& cfg) {
  // 서비스 관리자에 먼저 붙는다 — 거부로 끝나도 서비스 관리자가 "응답 없음" 대신 실패 종료로 보게.
  service_platform::attach(Edition::current());
  return servicePreflight(cfg, *makeHostProbe());
}

void serviceStarted(api::RouteContext& ctx) {
  HostState& s = state();
  if (ctx.config) {
    s.marker = ctx.config->data_dir / kRunMarkerFile;
    std::error_code ec;
    if (fs::exists(s.marker, ec)) recordUncleanShutdown(ctx, s.marker);
    writeMarker(s.marker);
  }
  std::function<void()> on_stall = s.on_stall;
  if (!on_stall)
    on_stall = [limit = s.limit] {
      nvr::log::json({{"level", "critical"}, {"event", "server.watchdog_stall"}, {"limit_ms", limit.count()}});
      nvr::log::get()->flush();
      service_platform::exitWithoutDump(3);
    };
  s.watchdog = std::make_unique<Watchdog>(s.limit, std::move(on_stall));
  service_platform::reportRunning();
}

void serviceTick() {
  if (auto& wd = state().watchdog) wd->beat();
}

void serviceStopping() {
  HostState& s = state();
  service_platform::reportStopping();
  s.watchdog.reset();
  if (!s.marker.empty()) {
    std::error_code ec;
    fs::remove(s.marker, ec);
    if (ec)
      nvr::log::json({{"level", "error"},
                      {"event", "server.run_marker_remove_failed"},
                      {"path", record::utf8Path(s.marker)},
                      {"error", ec.message()}});
    s.marker.clear();
  }
}

}  // namespace nvr::server::app
