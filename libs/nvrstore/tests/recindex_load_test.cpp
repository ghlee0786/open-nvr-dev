// recindex.db 부하 기준(축소판): segments 1,000만 행에서 파일 삭제 · 그동안의 녹화 커밋 지연 · 24시간 타임라인 질의.
// NVR_LOAD_TESTS 일 때만 빌드되고 라벨 load 가 붙는다(기본 검사에서 빠진다). 실제 기준 8,300만 행은 이 값으로 외삽한다.
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <thread>
#include <vector>

#include <sqlite3.h>

#include "nvrstore/recindex.h"
#include "support/test_support.h"

namespace nvr::store::test {
namespace {

constexpr int kCameras = 128;
constexpr int kSegmentsPerCamera = 78'125;  // × 128 = 1,000만
constexpr int kSegmentsPerFile = 900;       // 4초 세그먼트 1시간
constexpr int64_t kSegUs = 4'000'000;
constexpr int64_t kT0 = 1'790'000'000'000'000;

std::string camera(int c) {
  char id[40];
  std::snprintf(id, sizeof id, "00000000-0000-4000-8000-%012d", c);
  return id;
}

using Clock = std::chrono::steady_clock;
double msSince(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

// 스키마는 RecIndex 가 만들고, 행은 한 트랜잭션으로 직접 넣는다(addSegment 를 1,000만 번 부르면 너무 오래 걸린다).
void fill(const std::filesystem::path& db_path, int64_t vol) {
  sqlite3* db = nullptr;
  ASSERT_EQ(sqlite3_open(nvr::test::utf8Path(db_path).c_str(), &db), SQLITE_OK);
  sqlite3_exec(db, "PRAGMA synchronous=OFF; BEGIN", nullptr, nullptr, nullptr);
  sqlite3_stmt *f = nullptr, *s = nullptr, *sp = nullptr;
  sqlite3_prepare_v2(db,
                     "INSERT INTO rec_files(id,camera_id,stream,volume_id,path,key_id,day,start_us,end_us,size,state) "
                     "VALUES(?,?,0,?,?,1,'20260920',?,?,1,'closed')",
                     -1, &f, nullptr);
  sqlite3_prepare_v2(db,
                     "INSERT INTO segments(camera_id,stream,file_id,seg_no,start_us,end_us,\"offset\",length,frames,kind,"
                     "keyframes) VALUES(?,0,?,?,?,?,4096,100000,120,1,zeroblob(16))",
                     -1, &s, nullptr);
  sqlite3_prepare_v2(db, "INSERT INTO spans(camera_id,stream,start_us,end_us,kind) VALUES(?,0,?,?,1)", -1, &sp, nullptr);
  int64_t file_id = 0;
  for (int c = 0; c < kCameras; ++c) {
    const std::string cam = camera(c);
    for (int i = 0; i < kSegmentsPerCamera; ++i) {
      const int64_t start = kT0 + i * kSegUs;
      if (i % kSegmentsPerFile == 0) {
        ++file_id;
        const std::string path = "rec/" + cam + "/" + std::to_string(file_id) + ".nvb";
        sqlite3_bind_int64(f, 1, file_id);
        sqlite3_bind_text(f, 2, cam.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(f, 3, vol);
        sqlite3_bind_text(f, 4, path.c_str(), -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(f, 5, start);
        sqlite3_bind_int64(f, 6, start + kSegmentsPerFile * kSegUs);
        ASSERT_EQ(sqlite3_step(f), SQLITE_DONE);
        sqlite3_reset(f);
      }
      sqlite3_bind_text(s, 1, cam.c_str(), -1, SQLITE_TRANSIENT);
      sqlite3_bind_int64(s, 2, file_id);
      sqlite3_bind_int64(s, 3, i % kSegmentsPerFile);
      sqlite3_bind_int64(s, 4, start);
      sqlite3_bind_int64(s, 5, start + kSegUs);
      ASSERT_EQ(sqlite3_step(s), SQLITE_DONE);
      sqlite3_reset(s);
    }
    sqlite3_bind_text(sp, 1, cam.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(sp, 2, kT0);
    sqlite3_bind_int64(sp, 3, kT0 + kSegmentsPerCamera * kSegUs);
    ASSERT_EQ(sqlite3_step(sp), SQLITE_DONE);
    sqlite3_reset(sp);
  }
  sqlite3_finalize(f);
  sqlite3_finalize(s);
  sqlite3_finalize(sp);
  ASSERT_EQ(sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr), SQLITE_OK);
  sqlite3_close(db);
}

TEST(RecIndexLoad, TenMillionSegmentsDeleteRecordTimeline) {
  nvr::test::TempDir tmp;
  const auto db_path = tmp.path() / "recindex.db";
  int64_t vol = 0;
  {
    auto idx = RecIndex::open(db_path);
    vol = idx->ensureVolume(tmp.path() / "vol0", "record");
  }
  fill(db_path, vol);
  auto idx = RecIndex::open(db_path);

  // 녹화: 다른 카메라가 4초마다가 아니라 쉬지 않고 세그먼트를 커밋하며 지연을 잰다.
  std::atomic<bool> stop{false};
  std::atomic<int> commits{0};
  std::vector<double> commit_ms;
  std::thread rec([&] {
    const std::string cam = camera(kCameras);
    FileRow fr;
    fr.id = 1'000'000;
    fr.camera_id = cam;
    fr.volume_id = vol;
    fr.path = "rec/live.nvb";
    fr.start_us = kT0;
    idx->createFile(fr);
    for (int64_t i = 0; !stop; ++i) {
      SegmentRow s;
      s.camera_id = cam;
      s.file_id = fr.id;
      s.seg_no = i;
      s.start_us = kT0 + i * kSegUs;
      s.end_us = s.start_us + kSegUs;
      s.keyframes = {{s.start_us, 4096}};
      const auto t = Clock::now();
      idx->addSegment(s);
      commit_ms.push_back(msSince(t));
      ++commits;
      std::this_thread::yield();
    }
  });
  while (commits < 5) std::this_thread::yield();  // 첫 커밋(캐시가 찬다) 뒤부터 잰다

  // 보존 삭제처럼 카메라마다 가장 오래된 파일을 지운다(파일당 트랜잭션 3개: 표시 · 세그먼트 900행 · 행).
  // 녹화 커밋 표본이 200건 넘게 모일 때까지(최소 20개 파일) 이어 지운다.
  std::vector<double> delete_ms;
  for (int c = 0; c < kCameras && (c < 20 || commits < 205); ++c) {
    const int64_t oldest = int64_t{c} * ((kSegmentsPerCamera + kSegmentsPerFile - 1) / kSegmentsPerFile) + 1;
    const auto t = Clock::now();
    idx->deleteFile(oldest);
    delete_ms.push_back(msSince(t));
  }
  stop = true;
  rec.join();

  // 24시간 타임라인
  std::vector<double> timeline_ms;
  for (int c = 20; c < 40; ++c) {
    const auto t = Clock::now();
    const auto spans = idx->spans(camera(c), 0, kT0 + 86'400'000'000LL, kT0 + 2 * 86'400'000'000LL);
    timeline_ms.push_back(msSince(t));
    EXPECT_EQ(spans.size(), 1u);
  }

  auto p99 = [](std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, v.size() * 99 / 100)];
  };
  const double del_max = *std::max_element(delete_ms.begin(), delete_ms.end());
  const double tl_max = *std::max_element(timeline_ms.begin(), timeline_ms.end());
  std::printf("파일 삭제 최대 %.1f ms(트랜잭션 3개) · 녹화 커밋 p99 %.1f ms(%zu건) · 타임라인 최대 %.1f ms\n", del_max,
              p99(commit_ms), commit_ms.size(), tl_max);
  EXPECT_LT(del_max, 3 * 50.0);  // 트랜잭션마다 < 50 ms
  ASSERT_FALSE(commit_ms.empty());
  EXPECT_LT(p99(commit_ms), 100.0);
  EXPECT_LT(tl_max, 50.0);
  // 지운 파일의 span 앞부분이 잘렸다.
  const auto first = idx->spans(camera(0), 0, 0, INT64_MAX);
  ASSERT_EQ(first.size(), 1u);
  EXPECT_EQ(first[0].start_us, kT0 + kSegmentsPerFile * kSegUs);
}

}  // namespace
}  // namespace nvr::store::test
