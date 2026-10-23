#pragma once
// 클라이언트 시각(μs). 지연 측정은 monoUs, 사람에게 보이는 시각 · 서버 요청은 wallUs.
#include <cstdint>

namespace nvr::client {

// steady_clock — 서버 단조 시계와는 비교하지 않는다.
int64_t monoUs();
// UTC 마이크로초(nvr::nowUs 와 같다)
int64_t wallUs();

}  // namespace nvr::client
