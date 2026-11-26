#pragma once
// 암호 모듈 ERROR 자동 복귀(PRD R1.2 · R15): ERROR 로 들어간 지 delay(30초) 뒤 kc_init() 을 한 번 부른다. 실패하면 다시
// 자동으로 부르지 않는다 — APPROVED 로 돌아온 뒤 또 ERROR 로 들어가야 다음 한 번이 생긴다.
// 로컬 콘솔 요청(nvr-server crypto reinit, take_request)은 매 주기(1초) 보고, ERROR 면 지연 없이 kc_init() 을 부른다(결정 I).
#include <kcrypto/kcrypto.h>

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

namespace nvr::server::app {

class CryptoRecovery {
 public:
  struct Options {
    std::chrono::milliseconds delay{30000};
    std::chrono::milliseconds poll{1000};
    // 시험이 바꿔 넣는다.
    std::function<kc_state()> state = [] { return kc_get_state(); };
    std::function<kc_rc()> init = [] { return kc_init(); };
    // 로컬 콘솔의 재초기화 요청을 꺼낸다(없으면 nullopt). 비면 요청을 보지 않는다.
    std::function<std::optional<nlohmann::json>()> take_request;
  };
  // 감시 스레드에서 부른다. 안에서 나온 예외는 로그로 남기고 감시는 이어 간다.
  struct Hooks {
    std::function<void()> on_error;             // ERROR 로 들어간 것을 봤다
    std::function<void(bool ok)> on_attempt;    // 자동 kc_init 을 불렀다(ok = APPROVED 로 돌아왔다)
    // 콘솔 요청을 처리했다 — result: ok · failed(kc_init 을 불렀다) · not_needed(이미 APPROVED)
    std::function<void(const std::string& result, const nlohmann::json& request)> on_manual;
  };

  CryptoRecovery(Options o, Hooks h);
  ~CryptoRecovery();  // stop()
  CryptoRecovery(const CryptoRecovery&) = delete;
  CryptoRecovery& operator=(const CryptoRecovery&) = delete;

  void start();
  void stop();  // 여러 번 불러도 된다

 private:
  void run();

  const Options opts_;
  const Hooks hooks_;
  std::mutex mu_;
  std::condition_variable cv_;
  bool stop_ = false;
  std::thread thread_;
};

}  // namespace nvr::server::app
