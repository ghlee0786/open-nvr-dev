#include "record/storage_manager.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include <sqlite3.h>

#include "db/repos.h"
#include "nvrcore/log.h"
#include "record/paths.h"

namespace nvr::server::record {

namespace fs = std::filesystem;
namespace store = nvr::store;

namespace {

constexpr int64_t kDayUs = 86'400LL * 1'000'000;

// RecIndex 에 볼륨 목록 조회가 없어 읽기 전용 질의를 직접 한다.
std::vector<store::VolumeRow> volumeRows(store::RecIndex& index) {
  std::vector<store::VolumeRow> out;
  sqlite3_stmt* st = nullptr;
  if (sqlite3_prepare_v2(index.handle(), "SELECT id,path,role,max_use_pct,reserve_gb FROM volumes", -1, &st, nullptr) !=
      SQLITE_OK)
    return out;
  while (sqlite3_step(st) == SQLITE_ROW) {
    store::VolumeRow v;
    v.id = sqlite3_column_int64(st, 0);
    auto text = [&](int i) {
      const auto* p = sqlite3_column_text(st, i);
      return p ? std::string(reinterpret_cast<const char*>(p)) : std::string();
    };
    v.path = text(1);
    v.role = text(2);
    v.max_use_pct = sqlite3_column_type(st, 3) == SQLITE_NULL ? 95 : sqlite3_column_int(st, 3);
    v.reserve_gb = sqlite3_column_type(st, 4) == SQLITE_NULL ? 20 : sqlite3_column_int(st, 4);
    out.push_back(std::move(v));
  }
  sqlite3_finalize(st);
  return out;
}

bool overLimit(const store::VolumeRow& v) {
  std::error_code ec;
  const auto sp = fs::space(fromUtf8(v.path), ec);
  if (ec || sp.capacity == 0) return false;
  const double used_pct = 100.0 * static_cast<double>(sp.capacity - sp.available) / static_cast<double>(sp.capacity);
  return used_pct > v.max_use_pct || sp.available < static_cast<uintmax_t>(v.reserve_gb) * (1ull << 30);
}

}  // namespace

StorageManager::StorageManager(store::RecIndex& index, store::KeyRing& keys, db::Database& db)
    : index_(index), keys_(keys), db_(db) {}

void StorageManager::enforce(int64_t now_us) {
  auto files = index_.files();
  // DEK 마다 남은 파일 수 — 0 이 되면 그날의 키를 파기한다.
  std::map<int64_t, int> key_users;
  for (const auto& f : files) ++key_users[f.key_id];

  auto erase = [&](const store::FileRow& f, const char* reason) {
    std::error_code ec;
    fs::remove(fromUtf8(f.path), ec);
    index_.deleteFile(f.id);
    nvr::log::json({{"audit", "rec.delete"}, {"cam", f.camera_id}, {"file_id", f.id}, {"start_us", f.start_us},
                    {"end_us", f.end_us}, {"reason", reason}});
    if (--key_users[f.key_id] > 0) return;
    if (auto key = index_.keyById(f.key_id)) {
      keys_.shred(key->camera_id, key->day);
      nvr::log::json({{"level", "warn"}, {"audit", "crypto.shred"}, {"cam", key->camera_id}, {"day", key->day},
                      {"key_id", key->id}, {"reason", reason}});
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
  for (const auto& v : volumeRows(index_)) {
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
