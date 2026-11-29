#pragma once
// 보존 · 파기(PRD R2.3 "보존", 계약 7). 파일 단위로 지우고(O(1)), 그날의 파일이 다 지워지면 DEK 를 지워
// 남은 사본(백업 등)까지 복호화할 수 없게 한다(crypto-shredding).
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <utility>
#include <vector>
#include <map>
#include <set>
#include <string>

#include "db/database.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"

namespace nvr::server::record {

// v 의 한도(max_use_pct · reserve_gb) 때문에 지워질 파일 — enforce ②와 같은 차례(오래된 것부터, 열린 것 · 잠긴 것은 빼고)로
// capacity · available 바이트에서 한도를 벗어날 때까지 센다. 보존 기간이 지나 어차피 지워질 파일도 구별하지 않고 센다.
// 디스크에 파일이 없는 행은 세지 않는다(지워도 공간이 늘지 않는다). enforce ② 가 같은 계획으로 지운다(S5 R8a).
struct PurgeEstimate {
  int64_t files = 0, bytes = 0;
};
PurgeEstimate estimatePurge(nvr::store::RecIndex& index, const nvr::store::VolumeRow& v, uint64_t capacity,
                            uint64_t available);

}  // namespace nvr::server::record
namespace nvr::server::auth {
class AuditLog;
}
namespace nvr::server::record {

class StorageManager {
 public:
  // audit: 볼륨 offline 경보의 감사(없으면 이벤트 · 로그만)
  // node: 볼륨 표식의 노드 uuid(비면 표식의 volume_id 만 본다)
  StorageManager(nvr::store::RecIndex& index, nvr::store::KeyRing& keys, db::Database& db,
                 auth::AuditLog* audit = nullptr, std::string node = {});

  // ① 카메라별 retention_days 를 넘긴 파일 ② 볼륨 사용률 > max_use_pct 또는 여유 < reserve_gb 이면 오래된 파일부터.
  // 열린(open) 파일과 잠긴(locked) 파일은 지우지 않는다.
  // ③ 이벤트 스냅샷(R6 · R2.6): 카메라별 retention_days 를 넘긴 이벤트의 .snap 을 지우고 그 clip DEK 를 파기한 뒤
  // snapshot_path 를 비운다. 볼륨 사용률로 그 카메라 · 날짜의 녹화 DEK 를 파기할 때도 그날의 스냅샷을 같이 지운다.
  // ④ DEK 파기(PRD R2.6): (가) 그날 마지막 행을 지웠고 online 볼륨의 그날 폴더에 색인 밖 .nvb 가 없을 때, (나) 그날의 보존
  // 기간이 지났을 때(offline 볼륨에 파일이 남아도). 잠긴 행이 있는 날은 어느 조건으로도 파기하지 않는다.
  // 격리(fenced) 노드는 ② 용량 보호만 한다 — ① · ③ · ④ 는 미룬다(PRD R7.3).
  void enforce(int64_t now_us);
  // 지금 격리(fenced) 인가 — 매 enforce 에 다시 본다(비면 격리 아님)
  void setFenced(std::function<bool()> fenced) { fenced_ = std::move(fenced); }
  // 벽시계를 믿을 수 있는가(서버는 ClockMonitor::trustedForExpiry) — 아니면 ① · ③ · ④ (나)처럼 시각으로 정하는 되돌릴 수
  // 없는 삭제 · 파기를 미루고 storage.expiry_deferred 를 그 상태에 들어갈 때 한 번 남긴다(② 용량 보호는 그대로). 비면 믿는다.
  void setClockTrusted(std::function<bool()> trusted) { clock_trusted_ = std::move(trusted); }
  // 볼륨의 {capacity, available} 바이트(비면 fs::space · 못 읽으면 nullopt — 시험이 바꾼다)
  using SpaceFn = std::function<std::optional<std::pair<uint64_t, uint64_t>>(const std::filesystem::path&)>;
  void setSpace(SpaceFn space) { space_ = std::move(space); }

 private:
  // 그 카메라의 [from_us, to_us) 스냅샷을 지우고 clip DEK 를 파기한다. 지운 수.
  int dropSnapshots(const std::string& camera_id, int64_t from_us, int64_t to_us, const char* reason);

  nvr::store::RecIndex& index_;
  nvr::store::KeyRing& keys_;
  db::Database& db_;
  auth::AuditLog* audit_;
  std::string node_;
  std::function<bool()> fenced_;
  std::function<bool()> clock_trusted_;
  bool expiry_deferred_reported_ = false;
  SpaceFn space_;
  std::set<int64_t> reported_missing_;  // 「파일 없음」 경보를 이미 낸 파일
  std::set<int64_t> stuck_volumes_;     // 상한을 넘었는데 지울 실제 파일이 없다고 경보한 볼륨(풀리면 뺀다)
  // 증거 보존 잠금(locked=1) 녹화 파일의 카메라별 구간 [start_us, end_us] — 그 구간의 이벤트 스냅샷은 지우지 않는다
  // (PRD 664 · 681 · 1909, 리뷰2 1016 M1). enforce 첫머리에 다시 센다.
  std::map<std::string, std::vector<std::pair<int64_t, int64_t>>> locked_spans_;
  // 카메라마다 마지막으로 감사에 낸 「잠금 제외」 수(0 이 아닌 것만) — 바뀔 때만 요약 행을 낸다(리뷰 50c9 MINOR 1)
  std::map<std::string, int64_t> reported_locked_;
};

}  // namespace nvr::server::record
