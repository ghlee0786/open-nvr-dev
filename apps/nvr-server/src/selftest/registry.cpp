#include "selftest/registry.h"

#include <exception>

#include "auth/audit_log.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"

namespace nvr::server::selftest {

using nlohmann::json;

SelfTestRegistry::SelfTestRegistry(auth::AuditLog* audit) : audit_(audit) {}

SelfTestRegistry::~SelfTestRegistry() { stop(); }

void SelfTestRegistry::add(std::unique_ptr<SelfTestProvider> p) {
  if (!p) return;
  std::shared_ptr<SelfTestProvider> sp(std::move(p));
  std::lock_guard lk(mu_);
  for (auto& cur : providers_)
    if (cur->name() == sp->name()) {
      cur = std::move(sp);
      return;
    }
  providers_.push_back(std::move(sp));
}

std::vector<std::string> SelfTestRegistry::names() const {
  std::lock_guard lk(mu_);
  std::vector<std::string> out;
  for (const auto& p : providers_) out.push_back(p->name());
  return out;
}

json SelfTestRegistry::run(const std::string& trigger, const Actor& actor) {
  std::lock_guard run_lk(run_mu_);
  std::vector<std::shared_ptr<SelfTestProvider>> providers;
  {
    std::lock_guard lk(mu_);
    providers = providers_;
  }
  json items = json::array();
  bool all_ok = true;
  for (const auto& p : providers) {
    SelfTestResult r;
    try {
      r = p->run();
    } catch (const std::exception& e) {
      r = {false, std::string("예외: ") + e.what()};
    } catch (...) {
      r = {false, "알 수 없는 예외"};
    }
    all_ok = all_ok && r.ok;
    items.push_back({{"name", p->name()}, {"ok", r.ok}, {"detail", r.detail}});
  }
  json report = {{"ok", all_ok}, {"items", items}, {"trigger", trigger}, {"ts_us", nvr::nowUs()}};
  {
    std::lock_guard lk(mu_);
    last_ = report;
    by_trigger_[trigger] = report;
  }
  nvr::log::json({{"level", all_ok ? "info" : "critical"}, {"event", "system.selftest"}, {"report", report}});
  record(report, actor);
  if (!all_ok && on_failure) on_failure(report);
  return report;
}

void SelfTestRegistry::record(const json& report, const Actor& actor) {
  if (!audit_) return;
  auto base = [&] {
    auth::AuditEvent ev;
    ev.action = "system.selftest";
    ev.user_id = actor.user_id;
    ev.username = actor.username;
    ev.ip = actor.ip;
    return ev;
  };
  try {
    if (report["ok"].get<bool>()) {
      auto ev = base();
      ev.target = "all";
      json names = json::array();
      for (const auto& i : report["items"]) names.push_back(i["name"]);
      ev.detail = {{"trigger", report["trigger"]}, {"items", names}};
      audit_->write(ev);
      return;
    }
    for (const auto& i : report["items"]) {
      if (i["ok"].get<bool>()) continue;
      auto ev = base();
      ev.target = i["name"].get<std::string>();
      ev.result = "failed";
      ev.reason = i["detail"].get<std::string>();
      ev.detail = {{"trigger", report["trigger"]}};
      audit_->write(ev);
    }
  } catch (const std::exception& e) {
    // 암호 모듈이 ERROR 면 감사 체인도 계산할 수 없다 — 위 critical 로그가 남는다.
    nvr::log::json({{"level", "critical"}, {"event", "system.selftest_unrecorded"}, {"error", e.what()}});
  }
}

json SelfTestRegistry::last() const {
  std::lock_guard lk(mu_);
  return last_;
}

json SelfTestRegistry::results() const {
  std::lock_guard lk(mu_);
  json out = {{"last", last_}};
  for (const char* t : {"startup", "daily", "manual"}) out[t] = by_trigger_.value(t, json());
  return out;
}

void SelfTestRegistry::start(std::chrono::milliseconds period) {
  if (worker_.joinable()) return;
  {
    std::lock_guard lk(stop_mu_);
    stop_ = false;
  }
  worker_ = std::thread([this, period] {
    std::unique_lock lk(stop_mu_);
    while (!stop_cv_.wait_for(lk, period, [this] { return stop_; })) {
      lk.unlock();
      run("daily");
      lk.lock();
    }
  });
}

void SelfTestRegistry::stop() {
  {
    std::lock_guard lk(stop_mu_);
    stop_ = true;
  }
  stop_cv_.notify_all();
  if (worker_.joinable()) worker_.join();
}

}  // namespace nvr::server::selftest
