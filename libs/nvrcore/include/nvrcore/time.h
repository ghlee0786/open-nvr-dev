#pragma once
// 시각은 모두 UTC 마이크로초 int64 이다.
#include <cstdint>
#include <string>
#include <string_view>

namespace nvr {

int64_t nowUs();
// UTC 날짜 "yyyymmdd"
std::string dayOf(int64_t us);
// "yyyymmdd" 의 UTC 0시. 형식이 틀리면 std::invalid_argument 를 던진다.
int64_t dayStartUs(std::string_view yyyymmdd);
// "2026-10-23T12:34:56.789012Z"
std::string isoUtc(int64_t us);

}  // namespace nvr
