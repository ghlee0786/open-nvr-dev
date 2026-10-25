#include "app/watchdog.h"

namespace nvr::server::app {

Watchdog::Watchdog(std::chrono::milliseconds limit, std::function<void()> on_stall)
    : limit_(limit), on_stall_(std::move(on_stall)), last_(std::chrono::steady_clock::now()) {
  thread_ = std::thread([this] { run(); });
}

Watchdog::~Watchdog() { stop(); }

void Watchdog::beat() {
  std::lock_guard lk(mu_);
  last_ = std::chrono::steady_clock::now();
}

void Watchdog::stop() {
  {
    std::lock_guard lk(mu_);
    stop_ = true;
  }
  cv_.notify_all();
  if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id()) thread_.join();
}

void Watchdog::run() {
  std::unique_lock lk(mu_);
  while (!stop_) {
    const auto deadline = last_ + limit_;
    if (std::chrono::steady_clock::now() >= deadline) {
      // 한 번만 알린다 — on_stall 이 프로세스를 끝내지 않는 시험에서도 되풀이하지 않게.
      stop_ = true;
      lk.unlock();
      on_stall_();
      return;
    }
    cv_.wait_until(lk, deadline);
  }
}

}  // namespace nvr::server::app
