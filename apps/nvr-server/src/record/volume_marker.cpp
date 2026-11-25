#include "record/volume_marker.h"

#include <fstream>
#include <iterator>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "auth/audit_log.h"
#include "nvrcore/dto.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "nvrstore/event_index.h"
#include "record/paths.h"

namespace nvr::server::record {

namespace fs = std::filesystem;

std::optional<VolumeMarker> readVolumeMarker(const fs::path& volume) {
  std::error_code ec;
  if (!fs::is_regular_file(volume / kVolumeMarker, ec)) return std::nullopt;
  std::ifstream f(volume / kVolumeMarker, std::ios::binary);
  const std::string s{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
  const auto j = nlohmann::json::parse(s, nullptr, false);
  VolumeMarker m;
  if (!j.is_object()) return m;
  if (j.contains("volume_id") && j["volume_id"].is_number_integer()) m.volume_id = j["volume_id"].get<int64_t>();
  if (j.contains("node") && j["node"].is_string()) m.node = j["node"].get<std::string>();
  return m;
}

void writeVolumeMarker(const fs::path& volume, int64_t volume_id, const std::string& node) {
  fs::create_directories(volume);
  const nlohmann::json j = {{"v", 1}, {"volume_id", volume_id}, {"node", node}, {"created_us", nvr::nowUs()}};
  std::ofstream f(volume / kVolumeMarker, std::ios::binary | std::ios::trunc);
  if (!(f << j.dump() << '\n') || !f.flush()) throw std::runtime_error("볼륨 표식을 쓸 수 없다: " + utf8Path(volume));
}

bool volumeMarkerMatches(const fs::path& volume, int64_t id, const std::string& node) {
  const auto m = readVolumeMarker(volume);
  return m && m->volume_id == id && (node.empty() || m->node == node);
}

void reportVolumeOffline(nvr::store::EventIndex& events, auth::AuditLog* audit, const fs::path& volume,
                         int64_t volume_id, const std::string& reason, bool recording_stopped) {
  const nlohmann::json data = {{"volume_id", volume_id},
                               {"path", utf8Path(volume)},
                               {"reason", reason},
                               {"recording_stopped", recording_stopped}};
  nvr::log::json({{"level", "error"}, {"event", "storage.volume_offline"}, {"volume", data}});
  try {
    nvr::dto::Event ev;
    ev.id = nvr::Uuid::generate().str();
    ev.type = "storage.volume_offline";
    ev.severity = recording_stopped ? 4 : 3;
    ev.start_us = ev.end_us = nvr::nowUs();
    ev.source = "recorder";
    ev.data = data;
    events.insert(ev);
    if (audit) {
      auth::AuditEvent ae;
      ae.action = "storage.volume_offline";
      ae.category = "retention";
      ae.target = utf8Path(volume);
      ae.result = "failed";
      ae.reason = reason;
      ae.detail = data;
      audit->write(ae);
    }
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "storage.volume_offline_report_failed"}, {"error", e.what()}});
  }
}

}  // namespace nvr::server::record
