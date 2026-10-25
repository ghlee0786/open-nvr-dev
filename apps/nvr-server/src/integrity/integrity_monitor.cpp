#include "integrity/integrity_monitor.h"

#include <stdexcept>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include "auth/audit_log.h"
#include "nvrcore/edition.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"

namespace nvr::server::integrity {

namespace fs = std::filesystem;
using nlohmann::json;
using nvr::integrity::Verdict;
using namespace std::chrono_literals;

namespace {

std::string utf8(const fs::path& p) {
  const auto s = p.u8string();
  return std::string(s.begin(), s.end());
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

const char* scopeName(nvr::integrity::Scope s) { return s == nvr::integrity::Scope::Lgpl ? "lgpl" : "own"; }

// 감사 · 로그용 — 바뀐 파일과 두 해시
json issuesJson(const nvr::integrity::Report& r) {
  json a = json::array();
  for (const auto& i : r.issues)
    a.push_back({{"path", i.path},
                 {"scope", scopeName(i.scope)},
                 {"kind", i.kind},
                 {"expected_sha256", i.expected_sha256},
                 {"actual_sha256", i.actual_sha256}});
  return a;
}

}  // namespace

json toJson(const IntegrityStatus& s) {
  json issues = json::array();
  for (const auto& i : s.product.issues) issues.push_back({{"path", i.path}, {"scope", scopeName(i.scope)}, {"kind", i.kind}});
  return {{"ok", s.ok},
          {"configuration", s.configuration},
          {"profile", std::string(nvr::integrity::profileName(s.profile))},
          {"product", {{"ok", s.product.ok}, {"signature_ok", s.product.signature_ok}, {"issues", issues}}},
          {"config", {{"ok", s.config.ok}, {"mismatched", s.config.mismatched}}},
          {"checked_us", s.checked_us}};
}

IntegrityMonitor::IntegrityMonitor(Options opts, ConfigMacGuard* config, auth::AuditLog* audit)
    : opts_(std::move(opts)), config_(config), audit_(audit) {
  if (opts_.install_dir.empty()) opts_.install_dir = findInstallDir();
  if (!opts_.mode) opts_.mode = defaultMode();
  if (!opts_.require_manifest) opts_.require_manifest = !nvr::Edition::current().isDev();
}

IntegrityMonitor::~IntegrityMonitor() { stop(); }

fs::path IntegrityMonitor::findInstallDir() {
  const fs::path dir = executablePath().parent_path();
  // Linux 패키지는 bin/ 아래에 실행 파일을 두고 매니페스트는 그 위(설치 루트)에 둔다.
  for (const auto& d : {dir, dir.parent_path()})
    if (!d.empty() && fs::exists(d / nvr::integrity::kManifestFile)) return d;
  return dir;
}

nvr::integrity::Mode IntegrityMonitor::defaultMode() {
  return nvr::Edition::current().isDev() ? nvr::integrity::Mode::Dev : nvr::integrity::modeFromModuleInfo();
}

IntegrityMonitor::Product IntegrityMonitor::checkProduct() const {
  Product p;
  p.manifest_found = fs::exists(opts_.install_dir / nvr::integrity::kManifestFile);
  if (!p.manifest_found) {
    p.report.failures.push_back("매니페스트가 없다: " + utf8(opts_.install_dir / nvr::integrity::kManifestFile));
    p.verdict = *opts_.require_manifest ? Verdict::Refuse : Verdict::Pass;
    return p;
  }
  p.report = nvr::integrity::IntegrityService(*opts_.mode).verifyInstall(opts_.install_dir);
  p.verdict = nvr::integrity::judge(p.report, opts_.profile);
  return p;
}

ConfigMacResult IntegrityMonitor::checkConfig() {
  if (!config_) return {};
  ConfigMacResult r = config_->verifyAll();
  // 서버 자신의 쓰기는 커밋 직후 구독 콜백이 기록을 맞춘다 — 그 틈에 대조했으면 곧 맞는다. 1초 동안 계속 다를 때만 실패로 본다.
  for (int i = 0; i < 10 && !r.ok && r.mismatched != std::vector<std::string>{"record:missing"}; ++i) {
    std::this_thread::sleep_for(100ms);
    r = config_->verifyAll();
  }
  return r;
}

void IntegrityMonitor::audit(const std::string& action, const std::string& result, const json& detail) {
  if (!audit_) return;
  auth::AuditEvent ev;
  ev.action = action;
  ev.target = "product";
  ev.result = result;
  ev.detail = detail;
  audit_->write(ev);
}

void IntegrityMonitor::fail(const std::string& target, const json& detail) {
  {
    std::lock_guard lk(mu_);
    failed_ = true;
    writes_allowed_ = false;
  }
  json line = {{"level", "critical"}, {"event", "integrity.failed"}, {"target", target}, {"writes", "restricted"}};
  line.update(detail);
  nvr::log::json(line);
  if (audit_) {
    auth::AuditEvent ev;
    ev.action = "integrity.failed";
    ev.target = target;
    ev.result = "failed";
    ev.detail = detail;
    audit_->write(ev);
  }
}

Verdict IntegrityMonitor::startupCheck() {
  const Product p = checkProduct();
  {
    std::lock_guard lk(mu_);
    product_ = p;
    checked_us_ = nvr::nowUs();
  }
  const std::string dir = utf8(opts_.install_dir);
  const std::string profile(nvr::integrity::profileName(opts_.profile));
  if (!p.manifest_found && p.verdict != Verdict::Refuse) {
    nvr::log::json({{"level", "warn"}, {"event", "integrity.no_manifest"}, {"dir", dir}, {"configuration", "unverified"}});
    return p.verdict;
  }
  switch (p.verdict) {
    case Verdict::Refuse:
      nvr::log::json({{"level", "critical"},
                      {"event", "server.integrity_failed"},
                      {"dir", dir},
                      {"profile", profile},
                      {"failures", p.report.failures}});
      {
        std::lock_guard lk(mu_);
        failed_ = true;
        writes_allowed_ = false;
      }
      audit("integrity.failed", "failed", {{"profile", profile}, {"issues", issuesJson(p.report)}, {"failures", p.report.failures}});
      break;
    case Verdict::Modified:
      nvr::log::json({{"level", "warn"},
                      {"event", "integrity.third_party_modified"},
                      {"dir", dir},
                      {"configuration", "modified"},
                      {"issues", issuesJson(p.report)}});
      audit("integrity.third_party_modified", "failed", {{"profile", profile}, {"issues", issuesJson(p.report)}});
      break;
    case Verdict::Pass:
      audit("integrity.check", "ok",
            {{"profile", profile}, {"product_version", p.report.product_version}, {"key_id", p.report.key_id},
             {"channel", p.report.channel}});
      break;
  }
  return p.verdict;
}

IntegrityStatus IntegrityMonitor::verifyNow() {
  const Product p = checkProduct();
  const ConfigMacResult c = checkConfig();
  {
    std::lock_guard lk(mu_);
    product_ = p;
    checked_us_ = nvr::nowUs();
  }
  if (p.verdict == Verdict::Refuse)
    fail("product", {{"issues", issuesJson(p.report)}, {"failures", p.report.failures}});
  if (!c.ok) fail("config", {{"mismatched", c.mismatched}});
  return status();
}

void IntegrityMonitor::onConfigTamper(const ConfigMacResult& r) { fail("config", {{"mismatched", r.mismatched}}); }

IntegrityStatus IntegrityMonitor::status() const {
  // 설정 MAC 의 마지막 결과는 감시 스레드가 갱신한다 — 잠금 밖에서 먼저 읽는다(Guard 는 자기 잠금을 잡는다).
  const ConfigMacResult c = config_ ? config_->lastResult() : ConfigMacResult{};
  std::lock_guard lk(mu_);
  IntegrityStatus s = statusLocked();
  s.config = c;
  s.ok = s.ok && c.ok;
  return s;
}

IntegrityStatus IntegrityMonitor::statusLocked() const {
  IntegrityStatus s;
  s.profile = opts_.profile;
  s.manifest_found = product_.manifest_found;
  s.verdict = product_.verdict;
  s.product = product_.report;
  s.checked_us = checked_us_;
  s.configuration = !product_.manifest_found ? "unverified" : product_.report.ok ? "evaluated" : "modified";
  s.ok = !failed_ && product_.verdict != Verdict::Refuse;
  return s;
}

void IntegrityMonitor::start() {
  if (worker_.joinable()) return;
  {
    std::lock_guard lk(run_mu_);
    stop_ = false;
  }
  worker_ = std::thread([this] {
    for (;;) {
      {
        std::unique_lock lk(run_mu_);
        if (run_cv_.wait_for(lk, opts_.period, [&] { return stop_; })) return;
      }
      try {
        const auto s = verifyNow();
        audit("integrity.check", s.ok ? "ok" : "failed", toJson(s));
      } catch (const std::exception& e) {
        nvr::log::json({{"level", "error"}, {"event", "integrity.check_failed"}, {"error", e.what()}});
      }
    }
  });
}

void IntegrityMonitor::stop() {
  if (!worker_.joinable()) return;
  {
    std::lock_guard lk(run_mu_);
    stop_ = true;
  }
  run_cv_.notify_all();
  worker_.join();
}

}  // namespace nvr::server::integrity
