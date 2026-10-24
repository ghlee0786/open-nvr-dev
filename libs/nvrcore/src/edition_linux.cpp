#include <cstdlib>
#include <filesystem>

namespace nvr::detail {

std::filesystem::path envPath(const char* name) {
  const char* v = std::getenv(name);
  return v ? std::filesystem::path(v) : std::filesystem::path();
}

}  // namespace nvr::detail
