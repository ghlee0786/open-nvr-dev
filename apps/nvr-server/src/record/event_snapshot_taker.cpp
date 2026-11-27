#include "record/event_snapshot_taker.h"

#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "record/paths.h"

namespace nvr::server::record {

namespace {

bool wanted(const nvr::dto::Event& ev) { return !ev.camera_id.empty() && ev.type.rfind("camera.", 0) != 0; }

uint16_t suiteOf(const nvr::dto::Camera& c) { return c.recording.cipher_suite == "LEA256-GCM" ? 2 : 1; }

}  // namespace

bool hasPrivacyMasks(const nvr::dto::Camera& c) {
  if (!c.privacy_masks.is_object()) return false;
  const auto it = c.privacy_masks.find("masks");
  return it != c.privacy_masks.end() && it->is_array() && !it->empty();
}

EventSnapshotTaker::EventSnapshotTaker(EventSnapshotTakerDeps deps) : d_(std::move(deps)) {
  if (!d_.masked) d_.masked = hasPrivacyMasks;
}

EventSnapshotTaker::~EventSnapshotTaker() { stop(); }

void EventSnapshotTaker::start() {
  std::lock_guard lk(mu_);
  if (worker_.joinable()) return;
  stop_ = false;
  worker_ = std::thread([this] {
    for (;;) {
      nvr::dto::Event ev;
      {
        std::unique_lock lk(mu_);
        cv_.wait(lk, [&] { return stop_ || !queue_.empty(); });
        if (stop_) return;
        ev = std::move(queue_.front());
        queue_.pop_front();
      }
      try {
        take(ev);
      } catch (const std::exception& e) {
        nvr::log::json({{"level", "warn"}, {"event", "event.snapshot_failed"}, {"cam", ev.camera_id}, {"event_id", ev.id},
                        {"error", e.what()}});
      }
    }
  });
}

void EventSnapshotTaker::stop() {
  {
    std::lock_guard lk(mu_);
    stop_ = true;
  }
  cv_.notify_all();
  if (worker_.joinable()) worker_.join();
}

void EventSnapshotTaker::onEvent(const nvr::dto::Event& ev) {
  if (!wanted(ev)) return;
  {
    std::lock_guard lk(mu_);
    if (stop_ || queue_.size() >= d_.max_queue) return;  // 멈춘 뒤(종료 중) 들어온 이벤트는 버린다
    queue_.push_back(ev);
  }
  cv_.notify_one();
}

std::optional<std::filesystem::path> EventSnapshotTaker::take(const nvr::dto::Event& ev) {
  if (!wanted(ev) || !d_.keys || !d_.events || !d_.camera) return std::nullopt;
  const auto cam = d_.camera(ev.camera_id);
  if (!cam) return std::nullopt;
  // 마스크 카메라는 받지도 않는다 — 마스크 전 원본이 남거나 제공되지 않게(R8.9). 받지 않은 이벤트는 빈도 상한에 세지 않는다.
  if (d_.masked && d_.masked(*cam)) return std::nullopt;
  const int64_t now = nvr::nowUs();
  {
    std::lock_guard lk(mu_);
    auto& last = last_us_[ev.camera_id];
    if (last && now - last < d_.min_interval_us) return std::nullopt;  // 같은 카메라의 잦은 이벤트
    last = now;
  }
  std::optional<EventSnapshotData> snap = d_.fetch_jpeg ? d_.fetch_jpeg(*cam) : std::nullopt;
  if (!snap && d_.latest_idr) snap = d_.latest_idr(ev.camera_id);
  if (!snap || snap->data.empty()) return std::nullopt;
  // 받는 동안(카메라 JPEG 은 3초까지) 마스크가 걸렸을 수 있다 — 쓰기 직전에 다시 본다(재리뷰2 fffa MINOR)
  if (const auto now_cam = d_.camera(ev.camera_id); !now_cam || d_.masked(*now_cam)) return std::nullopt;
  const auto path = writeEventSnapshot(*d_.keys, d_.root, ev, snap->data, snap->content_type, suiteOf(*cam), false);
  if (path) d_.events->setSnapshotPath(ev.id, utf8Path(*path));
  return path;
}

}  // namespace nvr::server::record
