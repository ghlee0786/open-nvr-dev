#include "nvrexport/plan.h"

#include <algorithm>
#include <cstring>
#include <set>
#include <tuple>

#include "nvrcore/time.h"

namespace nvr::exports {
namespace {

// 구간 [from, to) 로 자른 세그먼트. bytes 는 걸친 시간 비례 어림.
struct Piece {
  int64_t s = 0, e = 0;
  int64_t file_id = 0;
  uint64_t bytes = 0;
};

std::vector<Piece> clip(const PlanInput& in) {
  std::vector<Piece> out;
  for (const auto& seg : in.segments) {
    const int64_t s = std::max(seg.start_us, in.from_us), e = std::min(seg.end_us, in.to_us);
    if (e <= s) continue;
    const int64_t full = seg.end_us - seg.start_us;
    const auto bytes = static_cast<uint64_t>(static_cast<double>(seg.bytes) * static_cast<double>(e - s) /
                                             static_cast<double>(full));
    out.push_back({s, e, seg.file_id, bytes});
  }
  std::sort(out.begin(), out.end(),
            [](const Piece& a, const Piece& b) { return std::tie(a.s, a.file_id) < std::tie(b.s, b.file_id); });
  return out;
}

}  // namespace

std::string partName(const std::string& camera_name, int64_t from_us, int64_t to_us, int tz_offset_min) {
  std::string cam;
  for (const char c : camera_name) {
    const auto u = static_cast<unsigned char>(c);
    const bool bad = u < 0x20 || u == 0x7F || std::strchr("<>:\"/\\|?*", c) != nullptr;
    // ".." 는 출력 폴더 밖을 가리키는 이름으로 보아 nvr-export --mux-stdio 가 거부하므로 두 번째 점부터 바꾼다.
    cam.push_back(bad || (c == '.' && !cam.empty() && cam.back() == '.') ? '_' : c);
  }
  const int64_t tz_us = int64_t{tz_offset_min} * 60'000'000;
  // isoUtc = "YYYY-MM-DDTHH:MM:SS.ffffffZ"
  const std::string a = nvr::isoUtc(from_us + tz_us), b = nvr::isoUtc(to_us + tz_us);
  auto hms = [](const std::string& iso) { return iso.substr(11, 2) + iso.substr(14, 2) + iso.substr(17, 2); };
  return cam + "_" + a.substr(0, 4) + a.substr(5, 2) + a.substr(8, 2) + "_" + hms(a) + "-" + hms(b) + ".mp4";
}

std::vector<std::pair<int64_t, int64_t>> gaps(const PlanInput& in) {
  std::vector<std::pair<int64_t, int64_t>> out;
  int64_t cursor = in.from_us;
  for (const auto& p : clip(in)) {
    if (p.s - cursor > in.gap_us) out.emplace_back(cursor, p.s);
    cursor = std::max(cursor, p.e);
  }
  if (in.to_us - cursor > in.gap_us) out.emplace_back(cursor, in.to_us);
  return out;
}

std::vector<PlanPart> planParts(const PlanInput& in) {
  const int64_t split_us = in.split_minutes > 0 ? int64_t{in.split_minutes} * 60'000'000 : 0;
  std::vector<PlanPart> parts;
  PlanPart cur;
  bool open = false;
  auto close = [&] {
    if (open) parts.push_back(std::move(cur));
    open = false;
  };

  for (const auto& p : clip(in)) {
    if (open && in.split_on_gap && p.s - cur.to_us > in.gap_us) close();
    const double rate = static_cast<double>(p.bytes) / static_cast<double>(p.e - p.s);  // 바이트/μs
    uint64_t left = p.bytes;
    for (int64_t t = p.s; t < p.e;) {
      if (!open) {
        cur = PlanPart{};
        cur.from_us = cur.to_us = t;
        open = true;
      }
      int64_t lim = p.e;
      if (split_us > 0) lim = std::min(lim, cur.from_us + split_us);
      if (in.max_bytes > 0 && rate > 0) {
        if (cur.est_bytes >= in.max_bytes) {
          close();
          continue;
        }
        const double room_us = static_cast<double>(in.max_bytes - cur.est_bytes) / rate;
        lim = std::min(lim, t + std::max<int64_t>(1, static_cast<int64_t>(room_us)));
      }
      if (lim <= t) {  // 앞 조각 사이의 짧은 빈 시간이 시간 경계를 넘었다
        close();
        continue;
      }
      const uint64_t b = lim == p.e ? left : std::min(left, static_cast<uint64_t>(rate * static_cast<double>(lim - t)));
      left -= b;
      cur.est_bytes += b;
      cur.to_us = lim;
      if (std::find(cur.file_ids.begin(), cur.file_ids.end(), p.file_id) == cur.file_ids.end())
        cur.file_ids.push_back(p.file_id);
      t = lim;
      if (t < p.e) close();  // 시간 · 크기 상한에서 잘랐다
    }
  }
  close();

  // 1초 안에서 크기로 잘리면 이름이 같아질 수 있다 — 덮어쓰지 않게 뒤에 _2 · _3 … 을 붙인다.
  std::set<std::string> used;
  for (auto& part : parts) {
    const std::string base = partName(in.camera_name, part.from_us, part.to_us, in.tz_offset_min);
    part.name = base;
    for (int k = 2; !used.insert(part.name).second; ++k)
      part.name = base.substr(0, base.size() - 4) + "_" + std::to_string(k) + ".mp4";
  }
  return parts;
}

}  // namespace nvr::exports
