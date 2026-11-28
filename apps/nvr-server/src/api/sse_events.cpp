#include "api/sse_events.h"

#include <algorithm>
#include <system_error>

namespace nvr::server::api {

std::optional<SseEventOut> configChangedEvent(const db::Change& ch) {
  const auto& tables = db::Database::configTables();
  if (std::find(tables.begin(), tables.end(), ch.table) == tables.end()) return std::nullopt;
  SseEventOut out;
  const bool single = ch.pk.is_object() && ch.pk.size() == 1;
  const nlohmann::json id = single ? ch.pk.begin().value() : ch.pk;
  out.data = {{"table", ch.table}, {"id", id}};
  if (ch.table == "cameras" && id.is_string())
    out.scope.camera_id = id.get<std::string>();
  else if (ch.table == "group_members" && ch.pk.is_object() && ch.pk.value("camera_id", nlohmann::json()).is_string())
    out.scope.camera_id = ch.pk["camera_id"].get<std::string>();  // 볼 수 없는 카메라 id · 그 그룹을 알리지 않는다
  else if (ch.table == "layouts" && id.is_string())
    out.scope.user_id = id.get<std::string>();  // 레이아웃은 그 사용자 것
  else if (ch.table == "users" || ch.table == "roles" || ch.table == "user_roles")
    out.scope.perms_any = {"user.manage", "system.config"};
  return out;
}

StorageNotifier::StorageNotifier(FreePct free_pct) : free_pct_(std::move(free_pct)) {}

std::optional<int> StorageNotifier::diskFreePct(const std::filesystem::path& volume) {
  std::error_code ec;
  const auto sp = std::filesystem::space(volume, ec);
  if (ec || sp.capacity == 0) return std::nullopt;
  return static_cast<int>(sp.available * 100 / sp.capacity);
}

std::vector<nlohmann::json> StorageNotifier::poll(const std::vector<nvr::store::VolumeRow>& rows) {
  std::vector<nlohmann::json> out;
  for (const auto& r : rows) {
    const auto free = free_pct_(std::filesystem::path(std::u8string(r.path.begin(), r.path.end())));
    nlohmann::json j = {{"volume", r.id}, {"role", r.role}, {"state", r.state}, {"free_pct", nullptr}};
    if (free) j["free_pct"] = *free;
    auto& last = last_[r.id];
    if (primed_ && last != j) out.push_back(j);
    last = j;
  }
  primed_ = true;
  return out;
}

}  // namespace nvr::server::api
