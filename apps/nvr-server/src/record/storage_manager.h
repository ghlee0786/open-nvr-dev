#pragma once
// 보존 · 파기(PRD R2.3 "보존", 계약 7). 파일 단위로 지우고(O(1)), 그날의 파일이 다 지워지면 DEK 를 지워
// 남은 사본(백업 등)까지 복호화할 수 없게 한다(crypto-shredding).
#include <cstdint>

#include "db/database.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"

namespace nvr::server::auth {
class AuditLog;
}

namespace nvr::server::record {

class StorageManager {
 public:
  // audit 가 있으면 파기를 감사 행 rec.delete{카메라, 파일 · 구간, retention · capacity} · crypto.shred{카메라, 날짜 · key_id,
  // retention · volume_full}(시스템, PRD R8.11)로 남긴다.
  StorageManager(nvr::store::RecIndex& index, nvr::store::KeyRing& keys, db::Database& db,
                 auth::AuditLog* audit = nullptr);

  // ① 카메라별 retention_days 를 넘긴 파일 ② 볼륨 사용률 > max_use_pct 또는 여유 < reserve_gb 이면 오래된 파일부터.
  // 열린(open) 파일과 잠긴(locked) 파일은 지우지 않는다.
  void enforce(int64_t now_us);

 private:
  nvr::store::RecIndex& index_;
  nvr::store::KeyRing& keys_;
  db::Database& db_;
  auth::AuditLog* audit_;
};

}  // namespace nvr::server::record
