#pragma once
// 알람 저장소(PRD R12.5 「알람」 · S16). 규칙 계약(S19) 전까지의 기본 규칙: severity ≥ 2(높음 · 심각) 이벤트가 알람이 되고,
// 같은 카메라 · 유형의 닫히지 않은 알람이 첫 이벤트부터 60초 안이면 그 알람에 묶는다(count · severity 최댓값). rule_id 는 비운다.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "db/database.h"
#include "nvrcore/dto.h"

namespace nvr::server::api {

class AlarmStore {
 public:
  static constexpr int kMinSeverity = 2;
  static constexpr int64_t kGroupWindowUs = 60'000'000;

  explicit AlarmStore(db::Database& db) : db_(db) {}

  // 저장된 이벤트 하나를 기본 규칙으로 본다. 알람이 생기거나 묶였으면 그 알람 행.
  std::optional<nlohmann::json> onEvent(const nvr::dto::Event& ev);
  std::optional<nlohmann::json> get(const std::string& id);
  // 이벤트 JSON(dto::Event 모양)에 그 이벤트가 묶인 알람을 data.alarm_id · alarm_state · alarm_owner 로 싣는다(U-054 K4 ⑩) —
  // 알람을 연 이벤트(alarms.event_id)이거나 onEvent 의 묶음 규칙(같은 카메라 · 유형, severity ≥ kMinSeverity, 열린 때 ~ 마지막
  // 이벤트 사이)에 드는 이벤트. 상태 · 담당은 지금 값이다. 알람이 없으면 그대로.
  void annotate(nlohmann::json& event) const;
  // states 가 비면 모두. opened_us ∈ [from_us, to_us) · closed_us ∈ [closed_from_us, closed_to_us)(0 이면 그쪽 제한 없음).
  // 새것부터 limit 개.
  std::vector<nlohmann::json> list(const std::vector<std::string>& states, int64_t from_us, int64_t to_us,
                                   int64_t closed_from_us = 0, int64_t closed_to_us = 0, int limit = 1000);
  // 상태 · 담당 · 메모를 바꾼다(closed 면 closed_us 도). 바뀐 행.
  nlohmann::json update(const std::string& id, const std::string& state, const std::string& owner, const std::string& memo,
                        int64_t closed_us);
  // 읽은 뒤 바뀌지 않았을 때만 바꾼다(state · owner 가 from_state · from_owner 그대로 — 빈 owner = 담당 없음). 그새 다른 요청이
  // 바꿨으면 nullopt(동시 claim 이 닫힌 알람을 되살리지 않게). sop 가 null 이 아니면 sop_json 도 바꾼다.
  std::optional<nlohmann::json> transition(const std::string& id, const std::string& from_state, const std::string& from_owner,
                                           const std::string& state, const std::string& owner, const std::string& memo,
                                           int64_t closed_us, const nlohmann::json& sop = nullptr);

  static bool closed(const std::string& state) { return state == "resolved" || state == "false_alarm"; }

 private:
  db::Database& db_;
};

// 알람 생성을 이벤트를 저장하는 스레드(수집 · PullPoint · 녹화)에서 떼어 낸다 — nvr.db 쓰기(IMMEDIATE · fsync)가 그 스레드를
// 막지 않게 작업 스레드 하나가 큐를 비운다. 큐가 cap 이면 새 이벤트를 버리고 dropped 를 센다(로그). on_alarm 은 작업 스레드에서.
class AlarmQueue {
 public:
  AlarmQueue(AlarmStore& store, std::function<void(const nlohmann::json&)> on_alarm, size_t cap = 1000);
  ~AlarmQueue();  // 남은 것을 버리고 멈춘다
  AlarmQueue(const AlarmQueue&) = delete;
  AlarmQueue& operator=(const AlarmQueue&) = delete;

  // 곧바로 돌아온다. 알람이 될 수 없는 이벤트(severity < 2 · 카메라 없음)는 넣지 않는다.
  void push(const nvr::dto::Event& ev);
  uint64_t dropped() const { return dropped_; }

 private:
  void run();
  AlarmStore& store_;
  std::function<void(const nlohmann::json&)> on_alarm_;
  const size_t cap_;
  std::mutex mu_;
  std::condition_variable cv_;
  std::deque<nvr::dto::Event> q_;
  bool stop_ = false;
  std::atomic<uint64_t> dropped_{0};
  std::thread worker_;
};

}  // namespace nvr::server::api
