#pragma once
// 볼륨 표식(PRD R2.6 볼륨): 녹화기가 볼륨 루트에 두는 작은 JSON 파일 {v, volume_id, node, created_us}. 그 경로에 붙은 디스크가
// 이 노드(node uuid)의 recindex 그 볼륨(volume_id)인지 이것으로 안다 — volume_id 는 노드마다 1 부터라 node 를 함께 본다 — 마운트가 빠진 마운트 지점(빈 폴더 · 다른 디스크) · 다른 볼륨 · 다른
// PC 의 디스크 · 같은 디스크의 두 경로를 그 볼륨으로 잘못 보고 행을 지우거나 DEK 를 파기하거나 그 위에 쓰지 않게.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace nvr::store {
class EventIndex;
}
namespace nvr::server::auth {
class AuditLog;
}

namespace nvr::server::record {

inline constexpr char kVolumeMarker[] = ".nvr-volume";

struct VolumeMarker {
  int64_t volume_id = -1;  // 읽을 수 없으면 -1
  std::string node;        // 표식을 쓴 노드 uuid(없으면 빈 값)
  bool operator==(const VolumeMarker&) const = default;
};

// 표식이 없으면 nullopt.
std::optional<VolumeMarker> readVolumeMarker(const std::filesystem::path& volume);
// 볼륨 폴더를 만들고 표식을 쓴다(이미 있으면 덮어쓴다). 실패하면 std::runtime_error.
void writeVolumeMarker(const std::filesystem::path& volume, int64_t volume_id, const std::string& node);
// 표식이 있고 volume_id 가 id 이며 node 가 같다(node 가 비면 volume_id 만 본다).
bool volumeMarkerMatches(const std::filesystem::path& volume, int64_t id, const std::string& node);

// 볼륨을 쓰지 않게 됐다는 경보: 이벤트 storage.volume_offline(심각 3, 녹화할 볼륨이 하나도 남지 않았으면 4) ·
// 감사 storage.volume_offline · 로그. reason: missing · replaced · foreign · duplicate · marker_removed · marker_write_failed.
// 저장 실패는 삼킨다(로그).
void reportVolumeOffline(nvr::store::EventIndex& events, auth::AuditLog* audit, const std::filesystem::path& volume,
                         int64_t volume_id, const std::string& reason, bool recording_stopped);

}  // namespace nvr::server::record
