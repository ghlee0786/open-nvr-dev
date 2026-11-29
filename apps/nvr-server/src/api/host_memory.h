#pragma once
// 이 기계의 물리 메모리(GET /system/health memory — U-054 K3 ⑨). 읽지 못하면 {0, 0}.
#include <cstdint>

namespace nvr::server::api {

struct HostMemory {
  uint64_t total = 0, available = 0;  // 바이트
};
HostMemory hostMemory();

}  // namespace nvr::server::api
