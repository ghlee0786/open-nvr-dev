#include "record/volume_watch.h"

#include "auth/audit_log.h"
#include "nvrcore/log.h"
#include "record/paths.h"

namespace nvr::server::record {

namespace fs = std::filesystem;

VolumeWatch::VolumeWatch(std::vector<fs::path> volumes, auth::AuditLog* audit, SpaceFn space)
    : volumes_(std::move(volumes)), states_(volumes_.size()), audit_(audit), space_(std::move(space)) {}

void VolumeWatch::poll() {
  for (size_t i = 0; i < volumes_.size(); ++i) {
    State now;
    std::error_code ec;
    if (space_) {
      const auto r = space_(volumes_[i]);
      if (!r) continue;  // 모름 — 앞 상태 그대로
      now = {r->present, r->capacity, r->free};
    } else if (fs::is_directory(volumes_[i], ec)) {
      const auto sp = fs::space(volumes_[i], ec);
      if (!ec && sp.capacity > 0) {
        now.present = true;
        now.capacity = static_cast<int64_t>(sp.capacity);
        now.free = static_cast<int64_t>(sp.available);
      }
    }
    State& before = states_[i];
    if (before.present && (!now.present || now.capacity != before.capacity)) report(volumes_[i], false, before);
    if (now.present && (!before.present || now.capacity != before.capacity)) report(volumes_[i], true, now);
    before = now;
  }
}

void VolumeWatch::report(const fs::path& path, bool attach, const State& s) {
  const char* action = attach ? "storage.volume_attach" : "storage.volume_detach";
  const nlohmann::json detail = {{"path", utf8Path(path)}, {"capacity_bytes", s.capacity}, {"free_bytes", s.free}};
  nvr::log::json({{"level", attach ? "info" : "warn"}, {"event", action}, {"volume", detail}});
  if (!audit_) return;
  auth::AuditEvent ev;
  ev.action = action;
  ev.target = utf8Path(path);
  ev.detail = detail;
  try {
    audit_->write(ev);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "storage.volume_audit_failed"}, {"error", e.what()}});
  }
}

}  // namespace nvr::server::record
