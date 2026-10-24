#include "nvrstore/file_id_allocator.h"

#include <algorithm>
#include <charconv>
#include <string>
#include <system_error>

#include "nvrstore/recindex.h"

namespace nvr::store {

std::vector<std::pair<uint64_t, std::filesystem::path>> listRecFiles(const std::filesystem::path& volume) {
  namespace fs = std::filesystem;
  std::vector<std::pair<uint64_t, fs::path>> out;
  std::error_code ec;
  const fs::path root = volume / "rec";
  if (!fs::is_directory(root, ec)) return out;
  for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
       !ec && it != end; it.increment(ec)) {
    const fs::path& p = it->path();
    if (p.extension() != ".nvb" || !it->is_regular_file(ec)) continue;
    const std::string stem = p.stem().string();
    uint64_t id = 0;
    if (stem.size() != 16 || std::from_chars(stem.data(), stem.data() + 16, id, 16).ptr != stem.data() + 16) continue;
    out.emplace_back(id, p);
  }
  return out;
}

FileIdAllocator::FileIdAllocator(RecIndex& index) {
  uint64_t hw = static_cast<uint64_t>(std::max<int64_t>(index.fileIdHighWater(), 0));
  for (const auto& v : index.volumes()) {
    if (!RecIndex::isOnline(v.state)) continue;  // offline 볼륨은 붙을 때 다시 맞춘다
    for (const auto& [id, path] : listRecFiles(std::filesystem::path(std::u8string(v.path.begin(), v.path.end()))))
      hw = std::max(hw, id);
  }
  hw_.store(hw);
}

}  // namespace nvr::store
