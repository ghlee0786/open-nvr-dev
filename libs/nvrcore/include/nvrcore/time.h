#pragma once
// 시각은 모두 UTC 마이크로초 int64 이다(monotonicUs 만 예외).
#include <cstdint>
#include <string>
#include <string_view>

namespace nvr {

int64_t nowUs();
// 단조 시계(steady_clock) μs — 기준점이 없어 같은 프로세스 안의 두 값의 차만 뜻이 있다.
// 벽시계를 바꿔도 튀지 않는다. 서버 내부 지연(Frame::rx_us · FRAME tx_us, PRD R13.3.1)은 이 시계로 잰다.
int64_t monotonicUs();
// UTC 날짜 "yyyymmdd"
std::string dayOf(int64_t us);
// "yyyymmdd" 의 UTC 0시. 형식이 틀리면 std::invalid_argument 를 던진다.
int64_t dayStartUs(std::string_view yyyymmdd);
// "2026-10-23T12:34:56.789012Z"
std::string isoUtc(int64_t us);

}  // namespace nvr
