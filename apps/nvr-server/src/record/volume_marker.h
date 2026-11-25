#pragma once
// 볼륨 표식(PRD R2.6 볼륨): 녹화기가 볼륨 루트에 두는 작은 파일. 그 경로가 실제로 붙은 녹화 볼륨인지 이것으로 안다 —
// 마운트가 빠진 마운트 지점(빈 폴더 · 다른 디스크)을 볼륨으로 잘못 보고 행을 지우거나 그 위에 쓰지 않게.
#include <cstdint>
#include <filesystem>

namespace nvr::server::record {

inline constexpr char kVolumeMarker[] = ".nvr-volume";

bool hasVolumeMarker(const std::filesystem::path& volume);
// 볼륨 폴더를 만들고 표식을 쓴다(이미 있으면 그대로). 실패하면 std::runtime_error.
void writeVolumeMarker(const std::filesystem::path& volume, int64_t volume_id);

}  // namespace nvr::server::record
