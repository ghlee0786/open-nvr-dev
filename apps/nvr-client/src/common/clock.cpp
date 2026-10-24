#include "common/clock.h"

#include <chrono>

#include "nvrcore/time.h"

namespace nvr::client {

int64_t monoUs() {
  using namespace std::chrono;
  return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

int64_t wallUs() { return nvr::nowUs(); }

}  // namespace nvr::client
