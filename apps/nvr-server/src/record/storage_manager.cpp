#include "record/storage_manager.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "auth/audit_log.h"
#include "db/repos.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "record/paths.h"
#include "record/volume_marker.h"

namespace nvr::server::record {

namespace fs = std::filesystem;
namespace store = nvr::store;

namespace {

constexpr int64_t kDayUs = 86'400LL * 1'000'000;

bool overLimit(const store::VolumeRow& v, uint64_t capacity, uint64_t available) {
  const double used_pct = 100.0 * (static_cast<double>(capacity) - static_cast<double>(available)) / static_cast<double>(capacity);
  return used_pct > v.max_use_pct || available < static_cast<uint64_t>(v.reserve_gb) * (1ull << 30);
}

bool deletable(const store::FileRow& f) { return f.state != "open" && f.locked == 0; }

// 보존 삭제 · DEK 파기는 HMAC 체인 감사(category retention)에 남긴다 — 텍스트 로그로 대신하지 않는다(PRD R2.6). 감사가 없는 구성
// (시험)은 로그만.
void auditRetention(auth::AuditLog* audit, const std::string& action, const std::string& target, nlohmann::json detail) {
  nvr::log::json({{"audit", action}, {"detail", detail}});
  if (!audit) return;
  try {
    auth::AuditEvent ev;
    ev.action = action;
    ev.category = "retention";
    ev.target = target;
    ev.reason = detail.value("reason", "");
    ev.detail = std::move(detail);
    audit->write(ev);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "storage.audit_failed"}, {"action", action}, {"error", e.what()}});
  }
}

// 그 볼륨에서 지울 수 있는 파일, 오래된 것부터
std::vector<store::FileRow> purgeCandidates(const std::vector<store::FileRow>& files, int64_t volume_id) {
  std::vector<store::FileRow> cand;
  for (const auto& f : files)
    if (f.volume_id == volume_id && deletable(f)) cand.push_back(f);
  std::sort(cand.begin(), cand.end(), [](const auto& a, const auto& b) { return a.start_us < b.start_us; });
  return cand;
}

// 용량 정리 계획 — 한도를 벗어날 때까지 오래된 것부터. 파일이 디스크에 없는 행은 공간을 늘리지 않으므로 세지 않는다 —
// estimatePurge 는 빼고(with_missing false), enforce ② 는 넣어 erase 가 「파일 없음」 경보를 남기게 한다(리뷰 M7).
std::vector<store::FileRow> volumeFullPlan(const std::vector<store::FileRow>& files, const store::VolumeRow& v,
                                           uint64_t capacity, uint64_t available, bool with_missing) {
  std::vector<store::FileRow> plan;
  if (capacity == 0 || !overLimit(v, capacity, available)) return plan;
  uint64_t freed = 0;
  for (const auto& f : purgeCandidates(files, v.id)) {
    std::error_code ec;
    if (!fs::exists(fromUtf8(f.path), ec)) {
      if (with_missing) plan.push_back(f);
      continue;
    }
    plan.push_back(f);
    freed += static_cast<uint64_t>(f.size);
    if (!overLimit(v, capacity, available + freed)) break;
  }
  return plan;
}

}  // namespace

PurgeEstimate estimatePurge(store::RecIndex& index, const store::VolumeRow& v, uint64_t capacity, uint64_t available) {
  PurgeEstimate out;
  for (const auto& f : volumeFullPlan(index.files(), v, capacity, available, false)) {
    ++out.files;
    out.bytes += f.size;
  }
  return out;
}

StorageManager::StorageManager(store::RecIndex& index, store::KeyRing& keys, db::Database& db, auth::AuditLog* audit,
                               std::string node)
    : index_(index), keys_(keys), db_(db), audit_(audit), node_(std::move(node)) {}

int StorageManager::dropSnapshots(const std::string& camera_id, int64_t from_us, int64_t to_us, const char* reason) {
  int n = 0;
  const auto spans = locked_spans_.find(camera_id);
  auto locked = [&](int64_t t) {
    if (spans == locked_spans_.end()) return false;
    for (const auto& [a, b] : spans->second)
      if (t >= a && t <= b) return true;
    return false;
  };
  for (;;) {
    const auto evs = index_.events().withSnapshot(camera_id, from_us, to_us);
    for (const auto& ev : evs) {
      if (locked(ev.start_us)) continue;  // 잠긴 구간의 이벤트 스냅샷은 보존 기간이 지나도 남긴다(증거 보존)
      std::error_code ec;
      fs::remove(fromUtf8(ev.snapshot_path), ec);
      // clip DEK 는 그 클립 · 스냅샷을 지울 때 같은 절차로 파기한다(PRD 683). 이벤트마다 하나(ref = 이벤트 id).
      if (auto shredded = keys_.shred(store::DekScope::Clip, camera_id, nvr::dayOf(ev.start_us), ev.id,
                                      std::string(reason) == "retention" ? store::ShredReason::Retention
                                                                         : store::ShredReason::VolumeFull))
        auditRetention(audit_, "crypto.shred", camera_id,
                       {{"camera", camera_id}, {"day", nvr::dayOf(ev.start_us)}, {"key_id", *shredded}, {"scope", "clip"},
                        {"event_id", ev.id}, {"reason", reason}});
      index_.events().setSnapshotPath(ev.id, "");
      nvr::log::json({{"audit", "event.snapshot_delete"}, {"cam", camera_id}, {"event_id", ev.id}, {"reason", reason}});
      ++n;
    }
    if (evs.size() < 1000) return n;
    from_us = evs.back().start_us + 1;  // 건너뛴(잠긴) 행이 다시 나오지 않게 다음 쪽으로
  }
}

void StorageManager::enforce(int64_t now_us) {
  const bool fenced = fenced_ && fenced_();
  // 시각으로 정하는 되돌릴 수 없는 일(① 기간 만료 · ③ 스냅샷 만료 · ④ (나))은 격리 중이거나 시계를 믿을 수 없으면 미룬다
  const bool clock_ok = !clock_trusted_ || clock_trusted_();
  const bool hold_expiry = fenced || !clock_ok;
  if (clock_ok) {
    expiry_deferred_reported_ = false;
  } else if (!expiry_deferred_reported_) {
    expiry_deferred_reported_ = true;
    const nlohmann::json data = {{"reason", "clock_untrusted"}, {"now_us", now_us}};
    nvr::log::json({{"level", "warn"}, {"event", "storage.expiry_deferred"}, {"detail", data}});
    auditRetention(audit_, "retention.deferred", "storage", data);
    try {
      nvr::dto::Event ev;
      ev.id = nvr::Uuid::generate().str();
      ev.type = "storage.expiry_deferred";
      ev.severity = 3;
      ev.start_us = ev.end_us = now_us;
      ev.source = "storage";
      ev.data = data;
      index_.events().insert(ev);
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "storage.expiry_deferred_report_failed"}, {"error", e.what()}});
    }
  }
  auto spaceOf = [&](const fs::path& p) -> std::optional<std::pair<uint64_t, uint64_t>> {
    if (space_) return space_(p);
    std::error_code ec;
    const auto sp = fs::space(p, ec);
    if (ec || sp.capacity == 0) return std::nullopt;
    return std::pair<uint64_t, uint64_t>{sp.capacity, sp.available};
  };
  auto files = index_.files();
  locked_spans_.clear();
  for (const auto& f : files)
    if (f.locked) locked_spans_[f.camera_id].emplace_back(f.start_us, f.end_us);
  // DEK 마다 남은 파일 수 — 0 이 되면 그날의 키를 파기한다.
  std::map<int64_t, int> key_users;
  for (const auto& f : files) ++key_users[f.key_id];

  // 「파일 없음」(표식은 맞는데 사람이 rec 하위 폴더를 지운 · 교체 디스크를 받아들여 남은 행): 사용률 정리는 그 행을 건너뛴다
  // (지워도 공간이 늘지 않아 그 볼륨의 행을 모두 지우고 DEK 를 파기하게 되므로 — 리뷰 n6). 보존 기간이 지난 행은 공간과 무관하므로
  // 파일이 없어도 지우고 DEK 계수를 줄인다(그날의 DEK 가 남지 않게 — 리뷰 M7). 파일마다 한 번 경보한다.
  std::vector<int64_t> missing;
  std::set<int64_t> indexed;  // 색인된 file_id(파일 이름 <file_id:016x>.nvb)
  for (const auto& f : files) indexed.insert(f.id);
  const auto volumes = index_.volumes();
  auto unindexedInDay = [&](const std::string& camera, const std::string& day) {
    for (const auto& v : volumes) {
      if (v.state == "offline" || v.state == "drained") continue;
      std::error_code ec;
      const auto dir = store::recFilePath(fromUtf8(v.path), camera, day, 0).parent_path();
      for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (it->path().extension() != ".nvb") continue;
        int64_t id = -1;
        try {
          id = static_cast<int64_t>(std::stoull(it->path().stem().string(), nullptr, 16));
        } catch (const std::exception&) {
        }
        if (!indexed.count(id)) return true;  // 이름을 못 읽는 .nvb 도 남은 것으로 본다(파기 쪽으로 틀리지 않게)
      }
    }
    return false;
  };
  auto erase = [&](const store::FileRow& f, const char* reason, bool need_file) {
    std::error_code ex;
    if (!fs::exists(fromUtf8(f.path), ex)) {
      if (reported_missing_.insert(f.id).second) missing.push_back(f.id);
      if (need_file) return false;
    }
    // 파일을 지우는 도중에 죽어도 다음 시작의 reconcile 이 deleting 행을 마저 지운다.
    index_.markDeleting(f.id);
    std::error_code ec;
    fs::remove(fromUtf8(f.path), ec);
    index_.deleteFile(f.id);
    auditRetention(audit_, "rec.delete", f.camera_id,
                   {{"camera", f.camera_id}, {"file_id", f.id}, {"files", 1}, {"start_us", f.start_us}, {"end_us", f.end_us},
                    {"reason", reason}});
    if (--key_users[f.key_id] > 0 || fenced) return true;  // 격리 중에는 파기를 미룬다 — 풀린 뒤 (나) 가 한다
    if (unindexedInDay(f.camera_id, f.day)) return true;       // (가) 색인 밖 .nvb 가 남았다
    const auto why = std::string(reason) == "retention" ? store::ShredReason::Retention : store::ShredReason::VolumeFull;
    if (auto shredded = keys_.shred(store::DekScope::Rec, f.camera_id, f.day, "", why))
      auditRetention(audit_, "crypto.shred", f.camera_id,
                     {{"camera", f.camera_id}, {"day", f.day}, {"key_id", *shredded}, {"reason", reason}});
    // 그날의 녹화를 모두 지웠다 — 그날 이벤트 스냅샷(영상에서 나온 이미지)도 남기지 않는다.
    const int64_t day0 = nvr::dayStartUs(f.day);
    dropSnapshots(f.camera_id, day0, day0 + kDayUs, reason);
    return true;
  };

  // offline · drained 볼륨과 표식이 없거나 다른 볼륨 것인(마운트가 빠진 · 바뀐) 볼륨의 파일은 지우지 않는다 — 파일이 없어
  // 보여도 행 · DEK 를 남긴다(PRD R2.6). 쓰던 볼륨의 표식이 사라지면 offline 으로 두고 한 번 경보한다.
  std::set<int64_t> attached;
  for (const auto& v : volumes) {
    if (v.state == "offline" || v.state == "drained") continue;
    if (volumeMarkerMatches(fromUtf8(v.path), v.id, node_)) {
      attached.insert(v.id);
      continue;
    }
    index_.setVolumeState(v.id, "offline", now_us);
    reportVolumeOffline(index_.events(), audit_, fromUtf8(v.path), v.id, "marker_removed", false);
  }

  // ① 보존 기간
  std::map<std::string, int> retention;
  db::CameraRepo cams(db_);
  std::vector<store::FileRow> kept;
  std::map<std::string, int64_t> locked_skips;  // 보존 기간이 지났지만 증거 잠금으로 남긴 파일(카메라마다)
  for (const auto& f : files) {
    auto it = retention.find(f.camera_id);
    if (it == retention.end()) {
      auto c = cams.get(f.camera_id);
      // 지워진 카메라의 녹화도 기본 보존 기간(30일)이 지나면 정리한다.
      it = retention.emplace(f.camera_id, c ? c->recording.retention_days : nvr::dto::RecordingSettings{}.retention_days)
               .first;
    }
    const bool expired = !hold_expiry && attached.count(f.volume_id) && it->second > 0 && f.end_us < now_us - it->second * kDayUs;
    if (expired && deletable(f) && erase(f, "retention", false)) continue;
    if (expired && f.locked && f.state != "open") ++locked_skips[f.camera_id];
    kept.push_back(f);
  }
  // 지우지 않은 잠긴 파일 수(감사 화면 합계 「잠금 제외」, U-054 K9) — 카메라마다 그 수가 바뀔 때만 한 행(총괄 14:0x · 리뷰
  // 50c9 MINOR 1: 같은 값을 enforce 주기마다 다시 내지 않는다, 0 으로 돌아가면 한 번 0). 만료를 미룬 바퀴는 세지 않았으므로
  // 기억을 바꾸지 않는다.
  if (!hold_expiry) {
    auto summary = [&](const std::string& cam, int64_t n) {
      auditRetention(audit_, "rec.delete", cam, {{"camera", cam}, {"files", 0}, {"excluded_locked", n}, {"reason", "retention"}});
    };
    for (const auto& [cam, n] : locked_skips)
      if (auto last = reported_locked_.find(cam); last == reported_locked_.end() || last->second != n) summary(cam, n);
    for (const auto& [cam, n] : reported_locked_)
      if (!locked_skips.count(cam)) summary(cam, 0);
    reported_locked_ = std::move(locked_skips);
  }

  // ③ 이벤트 스냅샷 보존 — 녹화 파일이 없는 날(녹화 끔 · 이벤트만)의 스냅샷도 카메라 보존 기간으로 지운다.
  for (const auto& cam : hold_expiry ? std::vector<std::string>{} : index_.events().cameras()) {
    auto it = retention.find(cam);
    if (it == retention.end()) {
      auto c = cams.get(cam);
      it = retention.emplace(cam, c ? c->recording.retention_days : nvr::dto::RecordingSettings{}.retention_days).first;
    }
    if (it->second > 0) dropSnapshots(cam, 0, now_us - it->second * kDayUs, "retention");
  }

  // ② 볼륨 사용률 — 가장 오래된 파일부터 하나씩 지우며 다시 잰다. 파일이 없는 행은 건너뛴다. 상한을 넘었는데 지울 실제 파일이
  // 없으면(녹화가 곧 멈춘다) 그 상태에 들어갈 때 한 번 경보한다.
  for (const auto& v : volumes) {
    if (!attached.count(v.id)) continue;
    const auto sp = spaceOf(fromUtf8(v.path));
    if (!sp) continue;
    uint64_t freed = 0;
    for (const auto& f : volumeFullPlan(kept, v, sp->first, sp->second, true))
      if (erase(f, "volume_full", true)) freed += static_cast<uint64_t>(f.size);
    const bool stuck = overLimit(v, sp->first, sp->second + freed);
    if (!stuck) {
      stuck_volumes_.erase(v.id);
    } else if (stuck_volumes_.insert(v.id).second) {
      const nlohmann::json data = {{"volume_id", v.id}, {"path", v.path}, {"reason", "no_deletable_files"}};
      nvr::log::json({{"level", "critical"}, {"event", "storage.volume_full"}, {"detail", data}});
      try {
        nvr::dto::Event ev;
        ev.id = nvr::Uuid::generate().str();
        ev.type = "storage.volume_full";
        ev.severity = 4;
        ev.start_us = ev.end_us = now_us;
        ev.source = "storage";
        ev.data = data;
        index_.events().insert(ev);
      } catch (const std::exception& e) {
        nvr::log::json({{"level", "error"}, {"event", "storage.volume_full_report_failed"}, {"error", e.what()}});
      }
    }
  }

  // ④ DEK 파기 (나): 그날의 보존 기간이 지났으면 행 · 파일이 남아 있어도(offline 볼륨) 파기한다. 잠긴 행이 있는 날은 하지 않는다.
  if (!hold_expiry) {
    std::set<int64_t> locked_keys;
    for (const auto& f : index_.files())
      if (f.locked) locked_keys.insert(f.key_id);
    for (const auto& k : keys_.liveDeks(store::DekScope::Rec)) {
      if (locked_keys.count(k.key_id)) continue;
      auto it = retention.find(k.camera_id);
      if (it == retention.end()) {
        auto c = cams.get(k.camera_id);
        it = retention.emplace(k.camera_id, c ? c->recording.retention_days : nvr::dto::RecordingSettings{}.retention_days)
                 .first;
      }
      if (it->second <= 0 || nvr::dayStartUs(k.day) + kDayUs + it->second * kDayUs >= now_us) continue;
      if (auto shredded = keys_.shred(store::DekScope::Rec, k.camera_id, k.day, "", store::ShredReason::Retention)) {
        auditRetention(audit_, "crypto.shred", k.camera_id,
                       {{"camera", k.camera_id}, {"day", k.day}, {"key_id", *shredded}, {"reason", "retention"}});
        const int64_t day0 = nvr::dayStartUs(k.day);
        dropSnapshots(k.camera_id, day0, day0 + kDayUs, "retention");
      }
    }
  }

  if (missing.empty()) return;
  nlohmann::json listed = nlohmann::json::array();
  for (size_t i = 0; i < missing.size() && i < 20; ++i) listed.push_back(missing[i]);
  const nlohmann::json data = {{"count", missing.size()}, {"files", listed}, {"reason", "file_missing"}};
  nvr::log::json({{"level", "error"}, {"event", "storage.file_missing"}, {"detail", data}});
  try {
    nvr::dto::Event ev;
    ev.id = nvr::Uuid::generate().str();
    ev.type = "storage.file_missing";
    ev.severity = 3;
    ev.start_us = ev.end_us = now_us;
    ev.source = "storage";
    ev.data = data;
    index_.events().insert(ev);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "storage.file_missing_report_failed"}, {"error", e.what()}});
  }
}

}  // namespace nvr::server::record
