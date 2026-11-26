#include "app/crypto_recovery.h"

#include <exception>
#include <optional>

#include "nvrcore/log.h"

namespace nvr::server::app {

CryptoRecovery::CryptoRecovery(Options o, Hooks h) : opts_(std::move(o)), hooks_(std::move(h)) {}

CryptoRecovery::~CryptoRecovery() { stop(); }

void CryptoRecovery::start() {
  if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
}

void CryptoRecovery::stop() {
  {
    std::lock_guard lk(mu_);
    stop_ = true;
  }
  cv_.notify_all();
  if (thread_.joinable()) thread_.join();
}

void CryptoRecovery::run() {
  auto guarded = [](auto&& f) {
    try {
      f();
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "crypto.recovery_hook_failed"}, {"error", e.what()}});
    }
  };
  std::optional<std::chrono::steady_clock::time_point> since;  // 이번 ERROR 에 들어간 것을 본 시각
  bool tried = false;                                         // 이번 ERROR 에서 자동 시도를 했다
  std::unique_lock lk(mu_);
  while (!stop_) {
    lk.unlock();
    const kc_state s = opts_.state();
    const auto now = std::chrono::steady_clock::now();
    std::optional<nlohmann::json> request;
    if (opts_.take_request) guarded([&] { request = opts_.take_request(); });
    if (request) {
      std::string result = "not_needed";
      if (s != KC_STATE_APPROVED) {
        const bool ok = opts_.init() == KC_OK && opts_.state() == KC_STATE_APPROVED;
        result = ok ? "ok" : "failed";
      }
      if (hooks_.on_manual) guarded([&] { hooks_.on_manual(result, *request); });
      if (result == "ok") {
        since.reset();
        tried = false;
      }
    } else if (s == KC_STATE_APPROVED) {
      since.reset();
      tried = false;
    } else if (s == KC_STATE_ERROR) {
      if (!since) {
        since = now;
        if (hooks_.on_error) guarded(hooks_.on_error);
      } else if (!tried && now - *since >= opts_.delay) {
        tried = true;
        const bool ok = opts_.init() == KC_OK && opts_.state() == KC_STATE_APPROVED;
        if (hooks_.on_attempt) guarded([&] { hooks_.on_attempt(ok); });
      }
    }
    lk.lock();
    cv_.wait_for(lk, opts_.poll, [this] { return stop_; });
  }
}

}  // namespace nvr::server::app
