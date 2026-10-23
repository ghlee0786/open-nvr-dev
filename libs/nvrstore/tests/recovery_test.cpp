// 잘린 파일 복구 스캔(PRD R2.2 "복구 스캔").
#include <algorithm>
#include <fstream>
#include <random>

#include <nlohmann/json.hpp>

#include "nvrstore/recovery.h"
#include "test_util.h"

namespace nvr::store::test {
namespace {

struct Rec {
  RecordType type;
  uint64_t end;
};

// 원본 파일의 레코드 끝 위치 목록
std::vector<Rec> recordEnds(const std::filesystem::path& p, kcrypto::AeadContext* aead) {
  BlockReader reader(p, aead);
  std::vector<Rec> out;
  Record r;
  while (reader.nextRecord(r) == ReadStatus::Ok) out.push_back(Rec{r.type, r.offset + r.length});
  return out;
}

// 다시 읽으면 모든 레코드가 Ok 이고 세그먼트가 SEG_BEGIN … SEG_END 로 짝을 이루며 SEG_END 내용과 맞는다.
void expectConsistent(const std::filesystem::path& p, kcrypto::AeadContext* aead, const RecoveryResult& rr) {
  BlockReader reader(p, aead);
  Record r;
  size_t seg = 0;
  uint32_t frames = 0;
  bool open = false;
  for (;;) {
    const ReadStatus st = reader.nextRecord(r);
    if (st == ReadStatus::Eof) break;
    ASSERT_EQ(st, ReadStatus::Ok) << "offset " << r.offset;
    switch (r.type) {
      case RecordType::SegBegin:
        ASSERT_FALSE(open);
        open = true;
        frames = 0;
        ASSERT_LT(seg, rr.segments.size());
        EXPECT_EQ(r.offset, rr.segments[seg].offset);
        break;
      case RecordType::Frame:
        ASSERT_TRUE(open);
        ++frames;
        break;
      case RecordType::SegEnd: {
        ASSERT_TRUE(open);
        open = false;
        const auto j = nlohmann::json::parse(r.payload.begin(), r.payload.end());
        const auto& s = rr.segments[seg];
        EXPECT_EQ(j["frames"], frames);
        EXPECT_EQ(s.frames, frames);
        EXPECT_EQ(j["end_us"], s.end_us);
        EXPECT_EQ(j["keyframes"].size(), s.keyframes.size());
        EXPECT_EQ(r.offset + r.length, s.offset + s.length);
        ++seg;
        break;
      }
    }
  }
  EXPECT_FALSE(open);
  EXPECT_EQ(seg, rr.segments.size());
  EXPECT_EQ(std::filesystem::file_size(p), rr.valid_end);
}

TEST_F(StoreTest, RecoverTruncatedFilesAtRandomLengths) {
  auto aead = makeAead(KC_SUITE_ARIA256_GCM);
  const auto orig = tmp_.path() / "orig.nvb";
  const WrittenFile w = writeTestFile(orig, aead.get());
  const auto ends = recordEnds(orig, aead.get());
  const uint64_t total = std::filesystem::file_size(orig);

  std::mt19937 rng(11);
  std::vector<uint64_t> cuts{kFileHeaderSize, kFileHeaderSize + 5, total - 1, total};
  for (const auto& e : ends) cuts.push_back(e.end);  // 레코드 경계 그 자체
  std::uniform_int_distribution<uint64_t> anywhere(kFileHeaderSize, total);
  for (int i = 0; i < 40; ++i) cuts.push_back(anywhere(rng));

  for (const uint64_t cut : cuts) {
    SCOPED_TRACE("cut=" + std::to_string(cut));
    const auto p = tmp_.path() / "cut.nvb";
    std::filesystem::copy_file(orig, p, std::filesystem::copy_options::overwrite_existing);
    std::filesystem::resize_file(p, cut);

    // 기대값: cut 안에 온전히 든 마지막 레코드
    uint64_t good_end = kFileHeaderSize;
    RecordType last_type = RecordType::SegEnd;
    for (const auto& e : ends) {
      if (e.end > cut) break;
      good_end = e.end;
      last_type = e.type;
    }
    const bool open_seg = good_end > kFileHeaderSize && last_type != RecordType::SegEnd;

    const RecoveryResult rr = recoverFile(p, aead.get());
    EXPECT_EQ(rr.truncated, cut > good_end);
    EXPECT_EQ(rr.auth_failed, 0u);
    if (open_seg) {
      EXPECT_GT(rr.valid_end, good_end);  // SEG_END 를 덧붙였다
    } else {
      EXPECT_EQ(rr.valid_end, good_end);
    }

    // 닫힌 세그먼트는 원본 요약과 같고, 닫은 세그먼트는 마지막 정상 프레임에서 끝난다.
    size_t closed = 0;
    while (closed < w.segments.size() && w.segments[closed].offset + w.segments[closed].length <= good_end) ++closed;
    ASSERT_EQ(rr.segments.size(), closed + (open_seg ? 1 : 0));
    for (size_t s = 0; s < closed; ++s) {
      EXPECT_EQ(rr.segments[s].offset, w.segments[s].offset);
      EXPECT_EQ(rr.segments[s].length, w.segments[s].length);
      EXPECT_EQ(rr.segments[s].frames, w.segments[s].frames);
      EXPECT_EQ(rr.segments[s].end_us, w.segments[s].end_us);
      EXPECT_EQ(rr.segments[s].keyframes, w.segments[s].keyframes);
    }
    if (open_seg) {
      const auto& s = rr.segments.back();
      EXPECT_EQ(s.offset, w.segments[closed].offset);
      int64_t last_ts = s.start_us;
      uint32_t frames = 0;
      for (size_t i = 0; i < w.frames.size(); ++i) {
        if (w.frame_seg[i] == static_cast<int>(closed) && w.locations[i].offset + w.locations[i].length <= good_end) {
          last_ts = w.frames[i].ts_us;
          ++frames;
        }
      }
      EXPECT_EQ(s.frames, frames);
      EXPECT_EQ(s.end_us, last_ts);
    }
    expectConsistent(p, aead.get(), rr);

    // 한 번 더 돌려도 바뀌지 않는다.
    const RecoveryResult again = recoverFile(p, aead.get());
    EXPECT_FALSE(again.truncated);
    EXPECT_EQ(again.valid_end, rr.valid_end);
    EXPECT_EQ(again.segments.size(), rr.segments.size());
  }
}

TEST_F(StoreTest, RecoverSkipsCorruptRecordInTheMiddleAndCountsIt) {
  auto aead = makeAead(KC_SUITE_LEA256_GCM);
  const auto p = tmp_.path() / "mid.nvb";
  const WrittenFile w = writeTestFile(p, aead.get());
  {
    std::fstream f(p, std::ios::in | std::ios::out | std::ios::binary);
    f.seekp(static_cast<std::streamoff>(w.locations[50].offset + kRecordHeaderSize + 3));
    f.put('\x00');
    f.put('\x00');
  }
  const RecoveryResult rr = recoverFile(p, aead.get());
  EXPECT_EQ(rr.auth_failed, 1u);
  EXPECT_FALSE(rr.truncated);
  ASSERT_EQ(rr.segments.size(), 3u);
  EXPECT_EQ(rr.segments[0].frames, 99u);
  EXPECT_EQ(rr.valid_end, std::filesystem::file_size(p));
}

TEST_F(StoreTest, RecoverWithoutTruncateLeavesFileAlone) {
  auto aead = makeAead(KC_SUITE_ARIA256_GCM);
  const auto p = tmp_.path() / "dry.nvb";
  const WrittenFile w = writeTestFile(p, aead.get());
  const uint64_t cut = w.locations[150].offset + 7;
  std::filesystem::resize_file(p, cut);
  const RecoveryResult rr = recoverFile(p, aead.get(), kFileHeaderSize, false);
  EXPECT_TRUE(rr.truncated);
  EXPECT_EQ(rr.valid_end, w.locations[150].offset);
  EXPECT_EQ(rr.segments.size(), 2u);
  EXPECT_EQ(std::filesystem::file_size(p), cut);
}

TEST_F(StoreTest, RecoverRefusesWrongKey) {
  auto aead = makeAead(KC_SUITE_ARIA256_GCM);
  const auto p = tmp_.path() / "key.nvb";
  writeTestFile(p, aead.get(), 1, 10);
  const auto size = std::filesystem::file_size(p);
  auto wrong = makeAead(KC_SUITE_ARIA256_GCM, 3);
  EXPECT_THROW(recoverFile(p, wrong.get()), std::runtime_error);
  EXPECT_THROW(recoverFile(p, nullptr), std::runtime_error);
  EXPECT_EQ(std::filesystem::file_size(p), size);
}

}  // namespace
}  // namespace nvr::store::test
