#include "nvrcore/time.h"

#include <chrono>
#include <cstdio>
#include <stdexcept>

namespace nvr {

using namespace std::chrono;

namespace {
sys_time<microseconds> toTime(int64_t us) { return sys_time<microseconds>{microseconds{us}}; }
}  // namespace

int64_t nowUs() {
  return duration_cast<microseconds>(system_clock::now().time_since_epoch()).count();
}

int64_t monotonicUs() { return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count(); }

std::string dayOf(int64_t us) {
  // floor 라서 1970 이전(음수)도 그날로 간다.
  year_month_day ymd{floor<days>(toTime(us))};
  char buf[16];
  std::snprintf(buf, sizeof buf, "%04d%02u%02u", static_cast<int>(ymd.year()), static_cast<unsigned>(ymd.month()),
                static_cast<unsigned>(ymd.day()));
  return buf;
}

int64_t dayStartUs(std::string_view s) {
  if (s.size() != 8) throw std::invalid_argument("날짜는 yyyymmdd 8자리여야 한다");
  int v[3] = {0, 0, 0};
  const int widths[3] = {4, 2, 2};
  size_t pos = 0;
  for (int f = 0; f < 3; ++f) {
    for (int k = 0; k < widths[f]; ++k, ++pos) {
      char c = s[pos];
      if (c < '0' || c > '9') throw std::invalid_argument("날짜에 숫자가 아닌 문자가 있다");
      v[f] = v[f] * 10 + (c - '0');
    }
  }
  year_month_day ymd{year{v[0]}, month{static_cast<unsigned>(v[1])}, day{static_cast<unsigned>(v[2])}};
  if (!ymd.ok()) throw std::invalid_argument("없는 날짜다");
  return duration_cast<microseconds>(sys_days{ymd}.time_since_epoch()).count();
}

std::string isoUtc(int64_t us) {
  auto t = toTime(us);
  auto d = floor<days>(t);
  year_month_day ymd{d};
  hh_mm_ss<microseconds> hms{t - d};
  char buf[40];
  std::snprintf(buf, sizeof buf, "%04d-%02u-%02uT%02d:%02d:%02d.%06lldZ", static_cast<int>(ymd.year()),
                static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day()),
                static_cast<int>(hms.hours().count()), static_cast<int>(hms.minutes().count()),
                static_cast<int>(hms.seconds().count()), static_cast<long long>(hms.subseconds().count()));
  return buf;
}

}  // namespace nvr
