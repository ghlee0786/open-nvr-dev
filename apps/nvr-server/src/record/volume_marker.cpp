#include "record/volume_marker.h"

#include <fstream>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "nvrcore/time.h"
#include "record/paths.h"

namespace nvr::server::record {

namespace fs = std::filesystem;

bool hasVolumeMarker(const fs::path& volume) {
  std::error_code ec;
  return fs::is_regular_file(volume / kVolumeMarker, ec);
}

void writeVolumeMarker(const fs::path& volume, int64_t volume_id) {
  if (hasVolumeMarker(volume)) return;
  fs::create_directories(volume);
  const nlohmann::json j = {{"v", 1}, {"volume_id", volume_id}, {"created_us", nvr::nowUs()}};
  std::ofstream f(volume / kVolumeMarker, std::ios::binary | std::ios::trunc);
  if (!(f << j.dump() << "\n") || !f.flush()) throw std::runtime_error("볼륨 표식을 쓸 수 없다: " + utf8Path(volume));
}

}  // namespace nvr::server::record
