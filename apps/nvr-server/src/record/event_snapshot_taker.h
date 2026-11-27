#pragma once
// 이벤트 스냅샷 받기(PRD R6 934): 카메라 이벤트가 저장되면 카메라 JPEG(snapshot_uri)을 받고, 못 받으면 마지막 키프레임(IDR 원본)으로
// 대신해 clip DEK 로 암호화해 쓰고(event_snapshot.h) events.snapshot_path 를 채운다. 카메라 이벤트(카메라 상태 camera.* 는 빼고)만,
// 카메라마다 min_interval_us 에 한 번까지. 프라이버시 마스크가 걸린 카메라(2단계)는 원본을 남기지 않는다.
// 받기는 작업 스레드 하나에서 한다 — onEvent 는 큐에 넣고 바로 돌아온다(알람 · SSE 를 늦추지 않는다).
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "nvrcore/dto.h"
#include "nvrstore/event_index.h"
#include "nvrstore/keys.h"
#include "record/event_snapshot.h"

namespace nvr::server::record {

struct EventSnapshotTakerDeps {
  nvr::store::KeyRing* keys = nullptr;
  nvr::store::EventIndex* events = nullptr;
  std::filesystem::path root;  // events/<yyyymmdd>/ 를 둘 곳
  std::function<std::optional<nvr::dto::Camera>(const std::string& camera_id)> camera;
  std::function<std::optional<EventSnapshotData>(const nvr::dto::Camera&)> fetch_jpeg;          // 못 받으면 nullopt
  std::function<std::optional<EventSnapshotData>(const std::string& camera_id)> latest_idr;     // 없으면 nullopt
  // 프라이버시 마스크 카메라인가(PRD R8.9 · R15). 비우면 hasPrivacyMasks — 배선을 잊어도 마스크 카메라의 원본이 남지 않게.
  std::function<bool(const nvr::dto::Camera&)> masked;
  int64_t min_interval_us = 5'000'000;
  size_t max_queue = 64;
};

// 카메라에 마스크가 하나라도 걸렸는가(cameras.privacy_masks.masks 가 비지 않음 — S22 P1 리뷰2 M1)
bool hasPrivacyMasks(const nvr::dto::Camera& c);

class EventSnapshotTaker {
 public:
  explicit EventSnapshotTaker(EventSnapshotTakerDeps deps);
  ~EventSnapshotTaker();  // stop
  void start();
  void stop();
  // 저장된 이벤트를 큐에 넣는다(대상이 아니거나 큐가 차면 버린다).
  void onEvent(const nvr::dto::Event& ev);
  // 그 이벤트의 스냅샷을 지금 받아 저장한다(작업 스레드 · 시험). 저장한 경로, 안 했으면 nullopt.
  std::optional<std::filesystem::path> take(const nvr::dto::Event& ev);

 private:
  EventSnapshotTakerDeps d_;
  std::mutex mu_;
  std::condition_variable cv_;
  std::deque<nvr::dto::Event> queue_;
  std::map<std::string, int64_t> last_us_;  // 카메라 → 마지막으로 받은 시각
  bool stop_ = true;  // start 전 · stop 뒤에는 onEvent 가 버린다
  std::thread worker_;
};

}  // namespace nvr::server::record
