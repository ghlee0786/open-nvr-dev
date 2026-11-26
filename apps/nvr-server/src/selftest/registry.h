#pragma once
// 자체시험 모음(V8). 시동 때 · 하루 1회(무결성 검사와 같은 주기) · 관리자 요청(POST /api/v1/system/selftest)에 등록된
// 제공자를 차례로 돌려 {ok, items:[{name, ok, detail}], trigger, ts_us} 를 낸다.
// 감사 system.selftest: 모두 통과면 한 행(target "all", ok), 실패가 있으면 실패한 항목마다 한 행(target = 항목 이름,
// result failed, reason = detail). 실패 대응은 on_failure 를 건 쪽(서버 조립)이 한다 — 암호(kcrypto) · 무결성 실패는 각
// 모듈의 기존 대응(모듈 ERROR · 관리 쓰기 제한)이 이미 돌고, 그 밖의 항목은 경보 critical(쓰기 제한 없음)이다(R21.7).
// 다른 카드가 항목을 더할 때(예: netfilter)는 add 한 줄이면 된다 — 같은 이름이면 바꾼다.
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "selftest/provider.h"

namespace nvr::server::auth {
class AuditLog;
}

namespace nvr::server::selftest {

class SelfTestRegistry {
 public:
  // audit 이 nullptr 이면 감사를 남기지 않는다.
  explicit SelfTestRegistry(auth::AuditLog* audit);
  ~SelfTestRegistry();  // stop
  SelfTestRegistry(const SelfTestRegistry&) = delete;
  SelfTestRegistry& operator=(const SelfTestRegistry&) = delete;

  void add(std::unique_ptr<SelfTestProvider> p);
  std::vector<std::string> names() const;

  // 감사 행의 행위자. 비면 시스템 작업이다.
  struct Actor {
    std::string user_id, username, ip;
  };
  // trigger: startup · daily · manual. 실행은 한 번에 하나다(다른 호출은 앞 실행이 끝날 때까지 기다린다).
  nlohmann::json run(const std::string& trigger, const Actor& actor = {});
  // 마지막 결과(아직 없으면 null)
  nlohmann::json last() const;
  // 화면이 열릴 때 읽는 결과(GET /system/selftest): {last, startup, daily, manual} — 계기마다 마지막 결과, 없으면 null.
  // 읽기만 한다(항목을 돌리지 않고 감사도 없다).
  nlohmann::json results() const;

  // 실패 항목이 있는 결과로 부른다(run 을 부른 스레드, 감사를 남긴 뒤). start 전에 정한다.
  std::function<void(const nlohmann::json& report)> on_failure;

  // period 마다 run("daily") 를 부르는 스레드. 첫 실행은 period 뒤다(시동 실행은 서버 조립이 직접 부른다).
  void start(std::chrono::milliseconds period);
  void stop();

 private:
  void record(const nlohmann::json& report, const Actor& actor);

  auth::AuditLog* audit_;
  mutable std::mutex mu_;  // providers_ · last_
  std::vector<std::shared_ptr<SelfTestProvider>> providers_;  // run 이 사본을 쥐고 돈다(도는 중에 바꿔도 된다)
  nlohmann::json last_;
  nlohmann::json by_trigger_ = nlohmann::json::object();  // trigger → 그 계기의 마지막 결과
  std::mutex run_mu_;  // run 을 하나씩

  std::mutex stop_mu_;
  std::condition_variable stop_cv_;
  bool stop_ = false;
  std::thread worker_;
};

}  // namespace nvr::server::selftest
