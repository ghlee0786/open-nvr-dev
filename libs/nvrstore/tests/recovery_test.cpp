// 닫히지 않은 .nvb 복구 v2(PRD R2.3 3단계): 절단 위치와 관계없이 recovered · 결정적인 덧붙임 · 논스 영역 1.
#include <algorithm>
#include <random>

#include <nlohmann/json.hpp>

#include "nvrcore/time.h"
#include "nvrstore/recovery.h"
#include "nvrstore/verify.h"
#include "test_util.h"

namespace nvr::store::test {

// block_test.cpp 의 V2 시험 도구
std::shared_ptr<const DataKey> makeKey(kc_suite suite, uint8_t seed, uint64_t key_id);
KeyResolver resolverOf(std::shared_ptr<const DataKey> key);
std::vector<uint8_t> readBytes(const std::filesystem::path& p);
void writeBytes(const std::filesystem::path& p, const std::vector<uint8_t>& b);
void xorByte(const std::filesystem::path& p, uint64_t offset, uint8_t x);
kcrypto::AeadContext specFileKey(const std::vector<uint8_t>& h, const DataKey& key);
std::array<uint8_t, 12> specNonce(uint8_t domain, uint32_t seq);
std::unique_ptr<BlockWriter> writeV2(const std::filesystem::path& path, std::shared_ptr<const DataKey> key,
                                     int segments, int frames_per_seg, bool close, FileSummary* sum = nullptr);
std::vector<Record> readAll(const std::filesystem::path& path, std::shared_ptr<const DataKey> key);

namespace {

uint64_t endOf(const Record& r) { return r.offset + r.length; }

// cut 안에 온전히 든 레코드(FILE_END 는 Tail 까지 있어야 닫힌 것이라 빼다).
std::vector<Record> survivors(const std::vector<Record>& all, uint64_t cut) {
  std::vector<Record> out;
  for (const auto& r : all)
    if (endOf(r) <= cut && r.type != RecordType::FileEnd) out.push_back(r);
  return out;
}

void copyCut(const std::filesystem::path& from, const std::filesystem::path& to, uint64_t cut) {
  std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing);
  std::filesystem::resize_file(to, cut);
}

class Recovery : public StoreTest {
 protected:
  void SetUp() override {
    StoreTest::SetUp();
    key_ = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
    orig_ = tmp_.path() / "orig.nvb";
    writeV2(orig_, key_, 3, 100, true, &sum_);
    all_ = readAll(orig_, key_);
    ASSERT_EQ(all_.size(), 3u * 102 + 1);
  }
  std::shared_ptr<const DataKey> key_;
  std::filesystem::path orig_;
  FileSummary sum_;
  std::vector<Record> all_;  // 원본의 모든 레코드(FILE_END 포함)
};

TEST_F(Recovery, RandomTruncationsBecomeRecoveredWithEveryEarlierRecordAuthenticated) {
  const uint64_t total = std::filesystem::file_size(orig_);
  std::mt19937 rng(11);
  std::uniform_int_distribution<uint64_t> anywhere(kFileHeaderSize, total - 1);
  std::vector<uint64_t> cuts;
  for (int i = 0; i < 100; ++i) cuts.push_back(anywhere(rng));
  // 경계값: 헤더만 · 레코드 경계 · FILE_END 직전 · Tail 일부
  cuts.insert(cuts.end(), {kFileHeaderSize, endOf(all_[0]), endOf(all_[101]), all_.back().offset, total - 1});

  for (const uint64_t cut : cuts) {
    SCOPED_TRACE("cut=" + std::to_string(cut));
    const auto p = tmp_.path() / "cut.nvb";
    copyCut(orig_, p, cut);
    const auto good = survivors(all_, cut);
    const uint64_t good_end = good.empty() ? kFileHeaderSize : endOf(good.back());

    const RecoveryResult rr = recoverFile(p, resolverOf(key_));
    EXPECT_FALSE(rr.closed);
    EXPECT_EQ(rr.auth_failed, 0u);
    EXPECT_EQ(rr.seq_gaps, 0u);
    EXPECT_EQ(rr.truncated, cut > good_end);
    EXPECT_EQ(rr.truncated_bytes, cut - good_end);
    EXPECT_EQ(rr.valid_end, std::filesystem::file_size(p));

    const VerifyReport v = verifyFile(p, resolverOf(key_), nullptr);
    EXPECT_EQ(v.verdict, Verdict::Recovered) << (v.issues.empty() ? "" : v.issues.front());

    // 앞 레코드는 그대로 남아 모두 인증되고, 그 뒤에는 RECOVERED 레코드(SEG_END?, FILE_END)만 있다.
    const auto after = readAll(p, key_);
    ASSERT_GE(after.size(), good.size() + 1);
    for (size_t i = 0; i < good.size(); ++i) {
      EXPECT_EQ(after[i].offset, good[i].offset);
      EXPECT_EQ(after[i].seq, good[i].seq);
      EXPECT_EQ(after[i].payload, good[i].payload);
    }
    const bool open_seg = !good.empty() && good.back().type != RecordType::SegEnd;
    ASSERT_EQ(after.size(), good.size() + (open_seg ? 2 : 1));
    for (size_t i = good.size(); i < after.size(); ++i) {
      EXPECT_TRUE(after[i].flags & kFlagRecovered);
      EXPECT_EQ(after[i].seq, i);
    }
    EXPECT_EQ(after.back().type, RecordType::FileEnd);
    EXPECT_EQ(after.back().seq, rr.last_seq);
    EXPECT_EQ(after.back().tag, rr.file_end_tag);

    const auto fe = BlockReader::open(p, resolverOf(key_))->readFileEnd();
    ASSERT_TRUE(fe);
    EXPECT_TRUE(fe->recovered);
    EXPECT_EQ(fe->reason, "recovered");
    const auto begins = std::count_if(good.begin(), good.end(),
                                      [](const Record& r) { return r.type == RecordType::SegBegin; });
    EXPECT_EQ(fe->segments.size(), static_cast<size_t>(begins));
    EXPECT_EQ(rr.segments.size(), fe->segments.size());
  }
}

TEST_F(Recovery, RecoveringTwiceEvenAfterAnInterruptedRunAppendsTheSameBytes) {
  // 세그먼트 1 의 FRAME 가운데를 자른다 → SEG_END · FILE_END · Tail 을 덧붙인다.
  const Record& victim = all_[150];
  ASSERT_EQ(victim.type, RecordType::Frame);
  const uint64_t cut = victim.offset + 50;
  const auto a = tmp_.path() / "a.nvb";
  copyCut(orig_, a, cut);
  recoverFile(a, resolverOf(key_));
  const auto bytes_a = readBytes(a);
  const uint64_t good_end = victim.offset;
  const auto appended = readAll(a, key_);
  const uint64_t seg_end_end = endOf(appended[appended.size() - 2]);
  const uint64_t fe_at = appended.back().offset;

  // 첫 복구가 덧붙이다 끊긴 자리들: 자른 직후 · SEG_END 가운데 · SEG_END 끝 · FILE_END 가운데 · Tail 앞 · Tail 가운데
  const uint64_t stops[] = {good_end,   good_end + 7,          seg_end_end - 1, seg_end_end,
                            fe_at + 40, bytes_a.size() - kTailSize, bytes_a.size() - 1};
  for (const uint64_t stop : stops) {
    SCOPED_TRACE("stop=" + std::to_string(stop));
    const auto b = tmp_.path() / "b.nvb";
    writeBytes(b, std::vector<uint8_t>(bytes_a.begin(), bytes_a.begin() + static_cast<std::ptrdiff_t>(stop)));
    recoverFile(b, resolverOf(key_));
    EXPECT_EQ(readBytes(b), bytes_a);
  }
  // 이미 복구된 파일은 고치지 않는다.
  const RecoveryResult again = recoverFile(a, resolverOf(key_));
  EXPECT_TRUE(again.closed);
  EXPECT_FALSE(again.truncated);
  EXPECT_EQ(readBytes(a), bytes_a);
}

TEST_F(Recovery, RecoveredRecordReusesTheTruncatedSeqUnderAnotherNonce) {
  const Record& victim = all_[150];
  const auto p = tmp_.path() / "n.nvb";
  copyCut(orig_, p, victim.offset + 40);
  recoverFile(p, resolverOf(key_));

  const auto bytes = readBytes(p);
  const std::vector<uint8_t> h(bytes.begin(), bytes.begin() + kFileHeaderSize);
  auto fk = specFileKey(h, *key_);
  auto openWith = [&fk](const std::vector<uint8_t>& file, uint64_t off, uint8_t domain, uint32_t seq) {
    const uint8_t* r = file.data() + off;
    const uint32_t len = r[8] | (r[9] << 8) | (r[10] << 16) | (uint32_t{r[11]} << 24);
    std::vector<uint8_t> out(len);
    const auto nonce = specNonce(domain, seq);
    return fk.open(nonce.data(), r, kRecordHeaderSize, r + kRecordHeaderSize, len, out.data(),
                   r + kRecordHeaderSize + len) == KC_OK;
  };
  // 잘린 FRAME 자리에 같은 seq 의 복구 SEG_END 가 들어갔다.
  const uint8_t* rh = bytes.data() + victim.offset;
  EXPECT_EQ(rh[4], static_cast<uint8_t>(RecordType::SegEnd));
  EXPECT_TRUE(rh[5] & kFlagRecovered);
  EXPECT_EQ(rh[20] | (rh[21] << 8) | (rh[22] << 16) | (uint32_t{rh[23]} << 24), victim.seq);
  // 복구 레코드는 domain 1, 원래 레코드는 domain 0 논스로만 열린다 — 같은 (논스, 키) 가 두 번 쓰이지 않았다.
  EXPECT_TRUE(openWith(bytes, victim.offset, 1, victim.seq));
  EXPECT_FALSE(openWith(bytes, victim.offset, 0, victim.seq));
  const auto orig_bytes = readBytes(orig_);
  EXPECT_TRUE(openWith(orig_bytes, victim.offset, 0, victim.seq));
}

TEST_F(Recovery, MiddleCorruptionIsCountedAndVerifiesTampered) {
  const auto p = tmp_.path() / "mid.nvb";
  copyCut(orig_, p, all_[250].offset + 3);
  xorByte(p, all_[50].offset + kRecordHeaderSize + 3, 0x5a);
  const RecoveryResult rr = recoverFile(p, resolverOf(key_));
  EXPECT_EQ(rr.auth_failed, 1u);
  EXPECT_EQ(rr.segments.size(), 3u);
  EXPECT_EQ(rr.segments[0].frames, 99u);
  EXPECT_EQ(verifyFile(p, resolverOf(key_), nullptr).verdict, Verdict::Tampered);
}

TEST_F(Recovery, ClosedFileIsLeftAlone) {
  const auto before = readBytes(orig_);
  const RecoveryResult rr = recoverFile(orig_, resolverOf(key_));
  EXPECT_TRUE(rr.closed);
  EXPECT_FALSE(rr.truncated);
  EXPECT_EQ(rr.last_seq, sum_.last_seq);
  EXPECT_EQ(rr.file_end_tag, sum_.file_end_tag);
  EXPECT_EQ(rr.valid_end, before.size());
  EXPECT_EQ(rr.segments.size(), 3u);
  EXPECT_EQ(readBytes(orig_), before);
}

TEST_F(Recovery, FromOffsetOnlySelectsReturnedSegments) {
  const auto p = tmp_.path() / "from.nvb";
  copyCut(orig_, p, all_[250].offset + 3);  // 세그먼트 2 가운데
  const uint64_t from = endOf(all_[203]);   // 세그먼트 1 의 SEG_END 끝(= 인덱스된 끝)
  ASSERT_EQ(all_[203].type, RecordType::SegEnd);
  const RecoveryResult rr = recoverFile(p, resolverOf(key_), from);
  ASSERT_EQ(rr.segments.size(), 1u);
  EXPECT_EQ(rr.segments[0].seg_no, 2u);
  EXPECT_EQ(rr.segments[0].offset, from);
  // FILE_END 의 세그먼트 표는 파일 전체다.
  EXPECT_EQ(BlockReader::open(p, resolverOf(key_))->readFileEnd()->segments.size(), 3u);
}

TEST_F(Recovery, HeaderOrKeyFailureLeavesFileUntouched) {
  const auto p = tmp_.path() / "key.nvb";
  copyCut(orig_, p, all_[100].offset + 5);
  const auto before = readBytes(p);
  EXPECT_THROW(recoverFile(p, resolverOf(makeKey(KC_SUITE_ARIA256_GCM, 3, 42))), HeaderAuthFailed);
  EXPECT_THROW(recoverFile(p, resolverOf(makeKey(KC_SUITE_ARIA256_GCM, 1, 9))), KeyMissing);
  xorByte(p, 30, 0x01);
  EXPECT_THROW(recoverFile(p, resolverOf(key_)), HeaderAuthFailed);
  xorByte(p, 30, 0x01);
  EXPECT_EQ(readBytes(p), before);
}

// 옛 recoverFile(AeadContext*) 어댑터(c38 까지) — 옛 BlockWriter 어댑터가 쓴 파일.
#pragma warning(push)
#pragma warning(disable : 4996)
TEST_F(StoreTest, LegacyRecoverWithDekContext) {
  auto aead = makeAead(KC_SUITE_ARIA256_GCM);
  const auto orig = tmp_.path() / "legacy.nvb";
  const WrittenFile w = writeTestFile(orig, aead.get());
  const uint64_t cut = w.locations[150].offset + 7;

  const auto dry = tmp_.path() / "dry.nvb";
  copyCut(orig, dry, cut);
  const RecoveryResult d = recoverFile(dry, aead.get(), kFileHeaderSize, false);
  EXPECT_TRUE(d.truncated);
  EXPECT_EQ(d.valid_end, w.locations[150].offset);
  EXPECT_EQ(d.segments.size(), 2u);
  EXPECT_EQ(std::filesystem::file_size(dry), cut);

  const auto p = tmp_.path() / "fix.nvb";
  copyCut(orig, p, cut);
  const RecoveryResult rr = recoverFile(p, aead.get(), w.segments[0].offset + w.segments[0].length);
  EXPECT_EQ(rr.valid_end, std::filesystem::file_size(p));
  ASSERT_EQ(rr.segments.size(), 1u);
  EXPECT_EQ(rr.segments[0].frames, 50u);
  // 옛 리더: 모든 레코드 Ok, FILE_END 에서 Eof
  BlockReader r(p, aead.get());
  EXPECT_TRUE(r.headerMacOk());
  Record rec;
  size_t n = 0;
  ReadStatus st;
  while ((st = r.nextRecord(rec)) == ReadStatus::Ok) ++n;
  EXPECT_EQ(st, ReadStatus::Eof);
  EXPECT_EQ(n, 102u + 1 + 50 + 1);  // 세그먼트 0 · SEG_BEGIN · 프레임 50 · 복구 SEG_END
  // 같은 DEK 를 받는 새 검증기도 읽는다(어댑터는 key_day 를 파일 날짜로 채운다).
  auto dk = std::make_shared<DataKey>();
  dk->key_id = 42;
  dk->suite = KC_SUITE_ARIA256_GCM;
  dk->day = static_cast<uint32_t>(std::stoul(nvr::dayOf(w.header.created_us)));
  dk->dek = kcrypto::SecretBytes(makeKey(KC_SUITE_ARIA256_GCM, 1, 42)->dek.data(), 32);
  EXPECT_EQ(verifyFile(p, resolverOf(dk), nullptr).verdict, Verdict::Recovered);

  auto wrong = makeAead(KC_SUITE_ARIA256_GCM, 3);
  const auto size = std::filesystem::file_size(dry);
  EXPECT_THROW(recoverFile(dry, wrong.get()), std::runtime_error);
  EXPECT_EQ(std::filesystem::file_size(dry), size);
}
#pragma warning(pop)

}  // namespace
}  // namespace nvr::store::test
