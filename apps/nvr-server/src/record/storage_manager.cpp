#include "record/storage_manager.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "auth/audit_log.h"
#include "db/repos.h"
#include "nvrcore/log.h"
#include "record/paths.h"

namespace nvr::server::record {

namespace fs = std::filesystem;
namespace store = nvr::store;

namespace {

constexpr int64_t kDayUs = 86'400LL * 1'000'000;

bool overLimit(const store::VolumeRow& v) {
  std::error_code ec;
  const auto sp = fs::space(fromUtf8(v.path), ec);
  if (ec || sp.capacity == 0) return false;
  const double used_pct = 100.0 * static_cast<double>(sp.capacity - sp.available) / static_cast<double>(sp.capacity);
  return used_pct > v.max_use_pct || sp.available < static_cast<uintmax_t>(v.reserve_gb) * (1ull << 30);
}

}  // namespace

StorageManager::StorageManager(store::RecIndex& index, store::KeyRing& keys, db::Database& db, auth::AuditLog* audit)
    : index_(index), keys_(keys), db_(db), audit_(audit) {}

void StorageManager::enforce(int64_t now_us) {
  auto files = index_.files();
  // DEK 마다 남은 파일 수 — 0 이 되면 그날의 키를 파기한다.
  std::map<int64_t, int> key_users;
  for (const auto& f : files) ++key_users[f.key_id];

  // 감사 행(시스템). 남기지 못해도 파기는 한다 — 보존 기간 · 볼륨 용량 정리는 녹화를 이어 가는 데 필요하다.
  auto record = [&](const char* action, const std::string& target, const char* reason, nlohmann::json detail) {
    if (!audit_) return;
    auth::AuditEvent ev;
    ev.action = action;
    ev.target = target;
    ev.reason = reason;
    ev.detail = std::move(detail);
    try {
      if (!audit_->write(ev))
        nvr::log::json({{"level", "critical"}, {"event", "storage.audit_unrecorded"}, {"action", action}, {"target", target}});
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "storage.audit_failed"}, {"action", action}, {"error", e.what()}});
    }
  };
  // reason: retention(보존 기간) · volume_full(볼륨 용량 — rec.delete 의 사유는 capacity)
  auto erase = [&](const store::FileRow& f, const char* reason) {
    // 파일을 지우는 도중에 죽어도 다음 시작의 reconcile 이 deleting 행을 마저 지운다.
    index_.markDeleting(f.id);
    std::error_code ec;
    fs::remove(fromUtf8(f.path), ec);
    index_.deleteFile(f.id);
    nvr::log::json({{"audit", "rec.delete"}, {"cam", f.camera_id}, {"file_id", f.id}, {"start_us", f.start_us},
                    {"end_us", f.end_us}, {"reason", reason}});
    record("rec.delete", f.camera_id, std::string_view(reason) == "retention" ? "retention" : "capacity",
           {{"file_id", f.id}, {"path", f.path}, {"volume_id", f.volume_id}, {"start_us", f.start_us}, {"end_us", f.end_us}});
    if (--key_users[f.key_id] > 0) return;
    if (auto key = index_.keyById(f.key_id)) {
      keys_.shred(key->camera_id, key->day);
      nvr::log::json({{"level", "warn"}, {"audit", "crypto.shred"}, {"cam", key->camera_id}, {"day", key->day},
                      {"key_id", key->id}, {"reason", reason}});
      record("crypto.shred", key->camera_id, reason, {{"day", key->day}, {"key_id", key->id}});
    }
  };
  auto deletable = [](const store::FileRow& f) { return f.state != "open" && f.locked == 0; };

  // ① 보존 기간
  std::map<std::string, int> retention;
  db::CameraRepo cams(db_);
  std::vector<store::FileRow> kept;
  for (const auto& f : files) {
    auto it = retention.find(f.camera_id);
    if (it == retention.end()) {
      auto c = cams.get(f.camera_id);
      // 지워진 카메라의 녹화도 기본 보존 기간(30일)이 지나면 정리한다.
      it = retention.emplace(f.camera_id, c ? c->recording.retention_days : nvr::dto::RecordingSettings{}.retention_days)
               .first;
    }
    if (deletable(f) && it->second > 0 && f.end_us < now_us - it->second * kDayUs)
      erase(f, "retention");
    else
      kept.push_back(f);
  }

  // ② 볼륨 사용률 — 가장 오래된 파일부터 하나씩 지우며 다시 잰다.
  for (const auto& v : index_.volumes()) {
    std::vector<store::FileRow> cand;
    for (const auto& f : kept)
      if (f.volume_id == v.id && deletable(f)) cand.push_back(f);
    std::sort(cand.begin(), cand.end(), [](const auto& a, const auto& b) { return a.start_us < b.start_us; });
    for (const auto& f : cand) {
      if (!overLimit(v)) break;
      erase(f, "volume_full");
    }
  }
}

}  // namespace nvr::server::record
