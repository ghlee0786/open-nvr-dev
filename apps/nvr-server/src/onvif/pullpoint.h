#pragma once
// 카메라 하나의 ONVIF PullPoint 구독기(PRD R5.4). 자기 스레드에서 Create → SetSynchronizationPoint →
// PullMessages 반복(종료 renew_before 전에 Renew) 을 돌고, 멈출 때 Unsubscribe 한다. 실패 · 슬롯 부족은
// camera.event_unavailable 을 내고 backoff 뒤 처음부터 다시 한다.
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

#include "nvrcore/dto.h"

namespace nvr::server::onvif {

// 기본값이 PRD 값이다. 시험은 짧게 줄여 주입한다.
struct PullPointOptions {
  std::chrono::milliseconds termination{60000};   // InitialTerminationTime · Renew 의 TerminationTime(PT60S)
  std::chrono::milliseconds renew_before{20000};  // 종료 이만큼 전에 Renew
  std::chrono::milliseconds pull_timeout{5000};   // PullMessages Timeout(PT5S, long-poll)
  int message_limit = 100;
  std::chrono::milliseconds backoff{30000};             // 실패 뒤 다시 시도까지
  std::chrono::milliseconds reconcile_interval{5000};   // OnvifManager 가 구독 대상(lease · 녹화 대상)을 다시 보는 주기
};

struct PullPointTarget {
  std::string camera_id;
  std::string events_url;  // services.events(probe 가 닿는 주소로 바꿔 둔 것)
  std::string username, password;
  int64_t time_offset_ms = 0;
  int max_pullpoints = 0;                         // capabilities.events.max_pullpoints(알림 data 에 싣는다)
  nlohmann::json stale_subscription = nullptr;    // 앞 프로세스가 남긴 {address, reference_parameters} — 먼저 Unsubscribe
};

class PullPointSubscriber {
 public:
  // 받은 알림(type "onvif.notification")과 camera.event_unavailable 을 넘긴다.
  using EventFn = std::function<void(const nvr::dto::Event&)>;
  // 구독을 만들면 {address, reference_parameters}, 해제하면 null 로 부른다(cameras.capabilities.events.last_subscription).
  using PersistFn = std::function<void(const nlohmann::json& subscription)>;

  PullPointSubscriber(PullPointTarget target, PullPointOptions opts, EventFn on_event, PersistFn persist);
  // stop() 뒤 스레드가 Unsubscribe 하고 끝날 때까지 기다린다(길어야 PullMessages 한 번).
  ~PullPointSubscriber();
  PullPointSubscriber(const PullPointSubscriber&) = delete;
  PullPointSubscriber& operator=(const PullPointSubscriber&) = delete;

  // 기다리지 않고 멈춤만 알린다 — 여러 구독기를 한꺼번에 멈출 때 먼저 모두 부르고 소멸시킨다.
  void requestStop() { thread_.request_stop(); }
  const PullPointTarget& target() const { return target_; }
  // {"state":"starting|subscribed|unavailable|stopped","reason"?,"detail"?,"since_us","retry_at_us"?,
  //  "address"?,"notifications","renewals"}
  nlohmann::json status() const;

 private:
  void run(std::stop_token st);
  void setState(const std::string& state, const std::string& reason = {}, const std::string& detail = {},
                int64_t retry_at_us = 0);
  void unavailable(const std::string& reason, const std::string& detail);

  PullPointTarget target_;
  PullPointOptions opts_;
  EventFn on_event_;
  PersistFn persist_;
  mutable std::mutex mu_;
  nlohmann::json status_;
  bool unavailable_reported_ = false;  // 마지막 구독 성공 뒤 camera.event_unavailable 을 이미 냈다
  std::jthread thread_;  // 마지막에 선언 — 다른 멤버가 준비된 뒤 돈다
};

}  // namespace nvr::server::onvif
