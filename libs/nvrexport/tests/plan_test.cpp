// planParts · gaps · partName 시험: 공백(> 2초)에서 끊기 · split_minutes · max_bytes · 파일 이름(R16, 서버 표준시).
#include <gtest/gtest.h>

#include <numeric>

#include "nvrcore/time.h"
#include "nvrexport/mux_protocol.h"
#include "nvrexport/plan.h"

using namespace nvr::exports;

namespace {

constexpr int64_t kSec = 1'000'000, kMin = 60 * kSec;
constexpr int kKst = 9 * 60;
const int64_t kT = nvr::dayStartUs("20261025");  // 2026-10-25 00:00:00 UTC = 09:00:00 KST

PlanInput input(std::vector<PlanSegment> segs, int64_t from, int64_t to) {
  PlanInput in;
  in.segments = std::move(segs);
  in.from_us = from;
  in.to_us = to;
  in.tz_offset_min = kKst;
  in.camera_name = "Cam 1";
  return in;
}

uint64_t totalBytes(const std::vector<PlanPart>& parts) {
  return std::accumulate(parts.begin(), parts.end(), uint64_t{0},
                         [](uint64_t a, const PlanPart& p) { return a + p.est_bytes; });
}

TEST(PlanTest, GapSplitsIntoTwoNamedParts) {
  // 60초 녹화 · 10초 공백 · 50초 녹화
  const auto in = input({{1, kT, kT + 60 * kSec, "a.nvb", 6000}, {2, kT + 70 * kSec, kT + 120 * kSec, "b.nvb", 5000}},
                        kT, kT + 120 * kSec);
  const auto parts = planParts(in);
  ASSERT_EQ(parts.size(), 2u);
  EXPECT_EQ(parts[0].from_us, kT);
  EXPECT_EQ(parts[0].to_us, kT + 60 * kSec);
  EXPECT_EQ(parts[0].file_ids, std::vector<int64_t>{1});
  EXPECT_EQ(parts[0].est_bytes, 6000u);
  EXPECT_EQ(parts[0].name, "Cam 1_20261025_090000-090100.mp4");
  EXPECT_EQ(parts[1].from_us, kT + 70 * kSec);
  EXPECT_EQ(parts[1].to_us, kT + 120 * kSec);
  EXPECT_EQ(parts[1].file_ids, std::vector<int64_t>{2});
  EXPECT_EQ(parts[1].name, "Cam 1_20261025_090110-090200.mp4");

  const auto g = gaps(in);
  ASSERT_EQ(g.size(), 1u);
  EXPECT_EQ(g[0], std::make_pair(kT + 60 * kSec, kT + 70 * kSec));
}

TEST(PlanTest, ShortHoleAndSplitOnGapOff) {
  // 2초 이하 빈 시간은 공백이 아니다.
  auto in = input({{1, kT, kT + 60 * kSec, "a.nvb", 100}, {2, kT + 62 * kSec, kT + 90 * kSec, "b.nvb", 100}}, kT,
                  kT + 90 * kSec);
  auto parts = planParts(in);
  ASSERT_EQ(parts.size(), 1u);
  EXPECT_EQ(parts[0].file_ids, (std::vector<int64_t>{1, 2}));
  EXPECT_TRUE(gaps(in).empty());

  // split_on_gap=false 면 긴 공백도 한 파일이다(gaps 는 그대로 알린다).
  in.segments[1].start_us = kT + 80 * kSec;
  in.split_on_gap = false;
  parts = planParts(in);
  ASSERT_EQ(parts.size(), 1u);
  EXPECT_EQ(parts[0].from_us, kT);
  EXPECT_EQ(parts[0].to_us, kT + 90 * kSec);
  EXPECT_EQ(gaps(in).size(), 1u);
}

TEST(PlanTest, RangeClipsSegmentsAndReportsEdgeGaps) {
  // 구간이 세그먼트 앞 · 뒤로 넘친다 — 녹화 없는 앞 10초 · 뒤 20초는 공백, 세그먼트 바이트는 걸친 시간만큼.
  const auto in = input({{7, kT - 60 * kSec, kT + 60 * kSec, "a.nvb", 12000}}, kT - 70 * kSec, kT + 80 * kSec);
  const auto parts = planParts(in);
  ASSERT_EQ(parts.size(), 1u);
  EXPECT_EQ(parts[0].from_us, kT - 60 * kSec);
  EXPECT_EQ(parts[0].to_us, kT + 60 * kSec);
  const auto g = gaps(in);
  ASSERT_EQ(g.size(), 2u);
  EXPECT_EQ(g[0], std::make_pair(kT - 70 * kSec, kT - 60 * kSec));
  EXPECT_EQ(g[1], std::make_pair(kT + 60 * kSec, kT + 80 * kSec));

  const auto half = planParts(input({{7, kT, kT + 60 * kSec, "a.nvb", 6000}}, kT + 30 * kSec, kT + 60 * kSec));
  ASSERT_EQ(half.size(), 1u);
  EXPECT_EQ(half[0].est_bytes, 3000u);
}

TEST(PlanTest, SplitMinutes) {
  // 150분 녹화(파일 3개)를 60분씩
  auto in = input({{1, kT, kT + 50 * kMin, "a", 5000},
                   {2, kT + 50 * kMin, kT + 100 * kMin, "b", 5000},
                   {3, kT + 100 * kMin, kT + 150 * kMin, "c", 5000}},
                  kT, kT + 150 * kMin);
  const auto parts = planParts(in);
  ASSERT_EQ(parts.size(), 3u);
  EXPECT_EQ(parts[0].from_us, kT);
  EXPECT_EQ(parts[0].to_us, kT + 60 * kMin);
  EXPECT_EQ(parts[0].file_ids, (std::vector<int64_t>{1, 2}));
  EXPECT_EQ(parts[1].from_us, kT + 60 * kMin);
  EXPECT_EQ(parts[1].to_us, kT + 120 * kMin);
  EXPECT_EQ(parts[1].file_ids, (std::vector<int64_t>{2, 3}));
  EXPECT_EQ(parts[2].from_us, kT + 120 * kMin);
  EXPECT_EQ(parts[2].to_us, kT + 150 * kMin);
  EXPECT_EQ(parts[2].file_ids, std::vector<int64_t>{3});
  EXPECT_EQ(parts[0].name, "Cam 1_20261025_090000-100000.mp4");
  EXPECT_EQ(parts[2].name, "Cam 1_20261025_110000-113000.mp4");
  EXPECT_EQ(totalBytes(parts), 15000u);

  in.split_minutes = 0;
  EXPECT_EQ(planParts(in).size(), 1u);
}

TEST(PlanTest, MaxBytes) {
  const auto in = [] {
    auto i = input({{1, kT, kT + 10 * kMin, "a", 1000}}, kT, kT + 10 * kMin);
    i.max_bytes = 300;
    return i;
  }();
  const auto parts = planParts(in);
  ASSERT_EQ(parts.size(), 4u);
  for (const auto& p : parts) EXPECT_LE(p.est_bytes, 300u);
  EXPECT_EQ(totalBytes(parts), 1000u);
  for (size_t i = 1; i < parts.size(); ++i) EXPECT_EQ(parts[i].from_us, parts[i - 1].to_us);
  EXPECT_EQ(parts.back().to_us, kT + 10 * kMin);
}

TEST(PlanTest, NamesAreSafeAndUnique) {
  // 파일 이름에 못 쓰는 문자 · ".." 는 '_', 날짜는 서버 표준시(UTC 15:00 = 다음 날 00:00 KST)
  EXPECT_EQ(partName("a/b\\c:d*?\"<>|..e", kT + 15 * 60 * kMin, kT + 15 * 60 * kMin + 5 * kSec, kKst),
            "a_b_c_d______._e_20261026_000000-000005.mp4");
  EXPECT_EQ(partName("x", kT, kT + kSec, 0), "x_20261025_000000-000001.mp4");

  // 1초 안에서 크기로 잘려 이름이 겹치면 _2 · _3 을 붙인다.
  auto in = input({{1, kT, kT + 900'000, "a", 1000}}, kT, kT + kSec);
  in.max_bytes = 400;
  const auto parts = planParts(in);
  ASSERT_EQ(parts.size(), 3u);
  EXPECT_EQ(parts[0].name, "Cam 1_20261025_090000-090000.mp4");
  EXPECT_EQ(parts[1].name, "Cam 1_20261025_090000-090000_2.mp4");
  EXPECT_EQ(parts[2].name, "Cam 1_20261025_090000-090000_3.mp4");
}

TEST(PlanTest, EmptyRange) {
  const auto in = input({{1, kT, kT + kMin, "a", 10}}, kT + 2 * kMin, kT + 3 * kMin);
  EXPECT_TRUE(planParts(in).empty());
  ASSERT_EQ(gaps(in).size(), 1u);
}

}  // namespace

// 나눔이 만든 이름은 그대로 NVMX/1 BEGIN_FILE 의 name 이 된다 — nvr-export 가 거부하지 않게 늘 safeFileName 이어야 한다.
TEST(PlanTest, PartNamesPassNvmxSafeFileName) {
  for (const std::string cam : {"Cam 1", "..", "a..b", "../etc", "C:\\x", "a/b", "tab\tname", "dot.", "", "정문 PTZ-01"}) {
    auto in = input({{1, kT, kT + 60 * kSec, "a.nvb", 100}}, kT, kT + 60 * kSec);
    in.camera_name = cam;
    const auto parts = planParts(in);
    ASSERT_EQ(parts.size(), 1u) << cam;
    EXPECT_TRUE(nvmx::safeFileName(parts[0].name)) << cam << " → " << parts[0].name;
  }
}

// 공백 경계(명세 E3-3): 2.1초 빈 시간은 새 파일, 2.0초는 같은 파일
TEST(PlanTest, GapBoundaryTwoPointOneSeconds) {
  auto at = [](int64_t hole_us) {
    return planParts(input({{1, kT, kT + 10 * kSec, "a.nvb", 100}, {2, kT + 10 * kSec + hole_us, kT + 20 * kSec, "b.nvb", 100}},
                           kT, kT + 20 * kSec))
        .size();
  };
  EXPECT_EQ(at(2'100'000), 2u);
  EXPECT_EQ(at(2'000'000), 1u);
}
