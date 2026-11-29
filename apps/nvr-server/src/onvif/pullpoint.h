#pragma once
// 카메라 하나의 ONVIF PullPoint 구독기(PRD R5.4). 자기 스레드에서 Create → SetSynchronizationPoint →
// PullMessages 반복(종료 renew_before 전에 Renew) 을 돌고, 멈출 때 Unsubscribe 한다. 실패 · 슬롯 부족은
// camera.event_unavailable 을 내고 backoff 뒤 처음부터 다시 한다.
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include <nlohmann/json.hpp>

#include "nvrcore/dto.h"
#include "onvif/parsers.h"
#include "onvif/soap.h"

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

// 재연결 앞 장치 대조 결과(R15 ③ · P3a). Retry 는 대조를 하지 못했다(예외 · DB 읽기 실패) — 물러났다 다시 묻는다.
enum class PreCheck { Ok, Mismatch, Retry };

struct PullPointTarget {
  std::string camera_id;
  std::string events_url;  // services.events(probe 가 닿는 주소로 바꿔 둔 것)
  std::string username, password;
  int64_t time_offset_ms = 0;
  int max_pullpoints = 0;                         // capabilities.events.max_pullpoints(알림 data 에 싣는다)
  nlohmann::json stale_subscription = nullptr;    // 앞 프로세스가 남긴 {address, reference_parameters} — 먼저 Unsubscribe
  SoapSecurity security;                          // https 신뢰 규칙 · 인증 구성(V10)
  // 재연결 앞 장치 대조(R15 ③ · P3a) — 자격 증명을 보내는 요청(남은 구독 해제 · 구독 만들기) 앞마다 부른다. Mismatch 면
  // Unsubscribe 없이 멈춘다(abandon). Retry · 예외면 camera.event_unavailable(identity_check_failed) 뒤 backoff 만큼
  // 물러났다 다시 묻는다(알람이 프로세스 재시작까지 끊기지 않게). 비면 대조하지 않는다.
  std::function<PreCheck()> pre_check;
};

// 알림 토픽 → 이벤트 종류(PRD R5.4 대응표, TTA T7). VideoAnalytics/MotionDetection · VideoSource/MotionAlarm ·
// RuleEngine/MotionRegionDetector/Motion(Media2) · RuleEngine/CellMotionDetector/Motion(Profile S) → "motion",
// Device/Trigger/DigitalInput → "input", Device/Trigger/Relay → "relay", 그 밖은 "other".
std::string eventKind(std::string_view topic);
// 알림 값(State · IsMotion · LogicalState …)이 켜짐이면 true, 꺼짐이면 false, 알 수 없으면 nullopt.
std::optional<bool> notificationActive(const NotificationInfo& n);

class PullPointSubscriber {
 public:
  // 받은 알림과 camera.event_unavailable 을 넘긴다. 알림의 type 은 eventKind(motion · input · relay · other)이고
  // data 는 {topic, property_operation, source, data, state:"on"|"off"(값을 알 때)}. 값이 false 로 바뀐 알림은 그 켜짐의
  // 끝(start_us = 켜진 시각, end_us = 꺼진 시각)으로 낸다 — 켜짐 없이 온 꺼짐(동기화 초기값 등) · 이미 켜진 것의 Initialized
  // 켜짐 재전송 · other 토픽의 Initialized(상태 맞춤)는 내지 않는다. 이미 켜진 것에 온 Changed 켜짐은 새 켜짐이다.
  using EventFn = std::function<void(const nvr::dto::Event&)>;
  // 구독을 만들면 {address, reference_parameters}, 해제하면 null 로 부른다(cameras.capabilities.events.last_subscription).
  using PersistFn = std::function<void(const nlohmann::json& subscription)>;

  PullPointSubscriber(PullPointTarget target, PullPointOptions opts, EventFn on_event, PersistFn persist);
  // stop() 뒤 스레드가 Unsubscribe 하고 끝날 때까지 기다린다(길어야 PullMessages 한 번).
  ~PullPointSubscriber();
  PullPointSubscriber(const PullPointSubscriber&) = delete;
  PullPointSubscriber& operator=(const PullPointSubscriber&) = delete;

  // 멈출 때 Unsubscribe 를 보내지 않는다(R15 — 장치 지문이 달라 자격 증명을 보내면 안 되는 카메라). requestStop 전에 부른다.
  void abandon() { abandoned_ = true; }
  // 기다리지 않고 멈춤만 알린다 — 여러 구독기를 한꺼번에 멈출 때 먼저 모두 부르고 소멸시킨다.
  void requestStop() { thread_.request_stop(); }
  const PullPointTarget& target() const { return target_; }
  // {"state":"starting|subscribed|unavailable|stopped","reason"?,"detail"?,"since_us","retry_at_us"?,
  //  "address"?,"notifications","renewals","unknown_topics"?(other 로 낸 토픽, 최대 20개 — 진단)}
  nlohmann::json status() const;

 private:
  void run(std::stop_token st);
  void setState(const std::string& state, const std::string& reason = {}, const std::string& detail = {},
                int64_t retry_at_us = 0);
  // retry 가 0 이면 opts_.backoff(다음 시도까지 — 알림 data.retry_ms · status.retry_at_us)
  void unavailable(const std::string& reason, const std::string& detail, std::chrono::milliseconds retry = {});
  // 알림 하나를 이벤트로 바꿔 넘긴다(켜짐 · 꺼짐 짝 맞춤).
  void deliver(const NotificationInfo& n);

  PullPointTarget target_;
  PullPointOptions opts_;
  EventFn on_event_;
  PersistFn persist_;
  mutable std::mutex mu_;
  nlohmann::json status_;
  std::atomic<bool> abandoned_{false};
  bool unavailable_reported_ = false;  // 마지막 구독 성공 뒤 camera.event_unavailable 을 이미 냈다
  std::map<std::string, int64_t> active_;  // 켜진 (종류 · source) → 켜진 시각(구독 스레드만 쓴다)
  std::jthread thread_;  // 마지막에 선언 — 다른 멤버가 준비된 뒤 돈다
};

}  // namespace nvr::server::onvif
