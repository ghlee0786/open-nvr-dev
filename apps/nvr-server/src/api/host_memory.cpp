#include "api/host_memory.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fstream>
#include <string>
#endif

namespace nvr::server::api {

HostMemory hostMemory() {
#ifdef _WIN32
  MEMORYSTATUSEX m{};
  m.dwLength = sizeof(m);
  if (!GlobalMemoryStatusEx(&m)) return {};
  return {m.ullTotalPhys, m.ullAvailPhys};
#else
  std::ifstream in("/proc/meminfo");
  HostMemory out;
  std::string key, unit;
  uint64_t kb = 0;
  while (in >> key >> kb >> unit) {
    if (key == "MemTotal:") out.total = kb * 1024;
    if (key == "MemAvailable:") out.available = kb * 1024;
  }
  return out;
#endif
}

}  // namespace nvr::server::api
