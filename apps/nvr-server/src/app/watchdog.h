#pragma once
// 프로세스 안 와치독(PRD R22.1 '서비스 복구 · 와치독'): 주 루프가 beat() 로 박동을 주고, 박동이 limit 넘게 멈추면
// on_stall 을 한 번 부른다. 서버는 on_stall 에서 덤프 없이 끝내 서비스 관리자가 재시작하게 한다.
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>

namespace nvr::server::app {

class Watchdog {
 public:
  // 감시 스레드를 바로 띄운다. 첫 박동은 만든 시각이다.
  Watchdog(std::chrono::milliseconds limit, std::function<void()> on_stall);
  ~Watchdog();  // stop()
  Watchdog(const Watchdog&) = delete;
  Watchdog& operator=(const Watchdog&) = delete;

  void beat();
  // 감시를 멈춘다(정상 종료 — 종료 처리가 길어져도 부르지 않게). 여러 번 불러도 된다.
  void stop();

 private:
  void run();

  const std::chrono::milliseconds limit_;
  std::function<void()> on_stall_;
  std::mutex mu_;
  std::condition_variable cv_;
  std::chrono::steady_clock::time_point last_;
  bool stop_ = false;
  std::thread thread_;
};

}  // namespace nvr::server::app
