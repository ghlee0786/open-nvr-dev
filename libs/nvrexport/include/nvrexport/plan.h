#pragma once
// 내보내기 구간을 파일(부분)로 나눈다(PRD R16): 공백(> gap_us)에서 끊고, split_minutes · max_bytes 를 넘지 않게 자른다.
// 시각은 UTC 마이크로초이고 구간은 [from_us, to_us) 이다. 파일 이름의 시각만 서버 표준시(tz_offset_min)로 쓴다.
#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace nvr::exports {

// recindex segments 행에서 내보내기에 필요한 것만(nvr::store::SegmentRow 와 같은 뜻).
struct PlanSegment {
  int64_t file_id = 0;
  int64_t start_us = 0, end_us = 0;
  std::filesystem::path path;  // 그 세그먼트가 든 .nvb
  uint64_t bytes = 0;          // 세그먼트 전체 바이트 — 구간에 걸친 만큼 시간 비례로 어림한다
};

struct PlanInput {
  std::vector<PlanSegment> segments;
  int64_t from_us = 0, to_us = 0;
  int split_minutes = 60;          // 0 이하면 시간으로 자르지 않는다
  uint64_t max_bytes = 1ull << 30;  // 0 이면 크기로 자르지 않는다
  bool split_on_gap = true;
  int64_t gap_us = 2'000'000;  // 이보다 긴 빈 시간이 공백이다
  int tz_offset_min = 0;       // 서버 표준시 − UTC(분)
  std::string camera_name;
};

struct PlanPart {
  int64_t from_us = 0, to_us = 0;  // 녹화가 있는 실제 범위
  std::vector<int64_t> file_ids;   // 이 부분이 읽을 .nvb(나온 순서, 중복 없음)
  uint64_t est_bytes = 0;
  std::string name;
};

std::vector<PlanPart> planParts(const PlanInput& in);
// [from_us, to_us) 안에서 녹화가 없는 gap_us 초과 구간(앞 · 뒤 끝 포함). split_on_gap 과 상관없다.
std::vector<std::pair<int64_t, int64_t>> gaps(const PlanInput& in);
// <카메라명>_<YYYYMMDD>_<HHMMSS>-<HHMMSS>.mp4. 파일 이름에 못 쓰는 문자 · ".." 는 '_' 로 바꾼다.
std::string partName(const std::string& camera_name, int64_t from_us, int64_t to_us, int tz_offset_min);

}  // namespace nvr::exports
