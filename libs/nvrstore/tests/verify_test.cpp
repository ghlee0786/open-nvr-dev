// .nvb 무결성 검증기(PRD R2.7 판정 표): 삭제 · 순서 · 절단 · FILE_END 제거 · 세그먼트 삭제 · 앵커 대조.
#include <algorithm>

#include "nvrcore/encoding.h"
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
std::unique_ptr<BlockWriter> writeV2(const std::filesystem::path& path, std::shared_ptr<const DataKey> key,
                                     int segments, int frames_per_seg, bool close, FileSummary* sum = nullptr);
std::vector<Record> readAll(const std::filesystem::path& path, std::shared_ptr<const DataKey> key);

namespace {

class Verify : public StoreTest {
 protected:
  void SetUp() override {
    StoreTest::SetUp();
    key_ = makeKey(KC_SUITE_LEA256_GCM, 2, 42);
    orig_ = tmp_.path() / "orig.nvb";
    writeV2(orig_, key_, 3, 60, true, &sum_);
    all_ = readAll(orig_, key_);
    ASSERT_EQ(all_.size(), 3u * 62 + 1);
    bytes_ = readBytes(orig_);
    closed_.last_seq = sum_.last_seq;
    closed_.file_end_tag = sum_.file_end_tag;
  }

  // 원본에서 [from, to) 바이트를 빼거나 바꾼 파일을 만들어 검증한다.
  VerifyReport verifyBytes(const std::vector<uint8_t>& b, const FileAnchor* anchor = nullptr) {
    const auto p = tmp_.path() / "t.nvb";
    writeBytes(p, b);
    return verifyFile(p, resolverOf(key_), anchor);
  }
  std::vector<uint8_t> without(uint64_t from, uint64_t to) const {
    std::vector<uint8_t> b = bytes_;
    b.erase(b.begin() + static_cast<std::ptrdiff_t>(from), b.begin() + static_cast<std::ptrdiff_t>(to));
    return b;
  }
  static uint64_t endOf(const Record& r) { return r.offset + r.length; }

  std::shared_ptr<const DataKey> key_;
  std::filesystem::path orig_;
  FileSummary sum_;
  std::vector<Record> all_;
  std::vector<uint8_t> bytes_;
  FileAnchor closed_;  // rec.file_close 감사 행에 해당
};

TEST_F(Verify, IntactFileIsOkAndMatchesItsAnchor) {
  const VerifyReport v = verifyFile(orig_, resolverOf(key_), nullptr);
  EXPECT_EQ(v.verdict, Verdict::Ok);
  EXPECT_STREQ(verdictName(v.verdict), "ok");
  EXPECT_TRUE(v.header_ok);
  EXPECT_TRUE(v.file_end_ok);
  EXPECT_EQ(v.records, all_.size());
  EXPECT_EQ(v.last_seq, sum_.last_seq);
  EXPECT_EQ(v.auth_failed + v.downgrade + v.seq_gaps + v.pairing_errors, 0u);
  EXPECT_TRUE(v.issues.empty());
  EXPECT_EQ(verifyFile(orig_, resolverOf(key_), &closed_).verdict, Verdict::Ok);

  FileAnchor other_tag = closed_;
  other_tag.file_end_tag[0] ^= 1;
  EXPECT_EQ(verifyFile(orig_, resolverOf(key_), &other_tag).verdict, Verdict::Tampered);
  FileAnchor longer = closed_;
  longer.last_seq += 1;
  EXPECT_EQ(verifyFile(orig_, resolverOf(key_), &longer).verdict, Verdict::Tampered);
}

TEST_F(Verify, DeletedRecordIsTampered) {
  const VerifyReport v = verifyBytes(without(all_[70].offset, endOf(all_[70])));
  EXPECT_EQ(v.verdict, Verdict::Tampered);
  EXPECT_GT(v.seq_gaps, 0u);
}

TEST_F(Verify, SwappedRecordsAreTampered) {
  const Record& a = all_[10];
  const Record& b = all_[11];
  ASSERT_EQ(a.type, RecordType::Frame);
  ASSERT_EQ(b.type, RecordType::Frame);
  std::vector<uint8_t> x(bytes_.begin(), bytes_.begin() + static_cast<std::ptrdiff_t>(a.offset));
  x.insert(x.end(), bytes_.begin() + static_cast<std::ptrdiff_t>(b.offset), bytes_.begin() + static_cast<std::ptrdiff_t>(endOf(b)));
  x.insert(x.end(), bytes_.begin() + static_cast<std::ptrdiff_t>(a.offset), bytes_.begin() + static_cast<std::ptrdiff_t>(endOf(a)));
  x.insert(x.end(), bytes_.begin() + static_cast<std::ptrdiff_t>(endOf(b)), bytes_.end());
  ASSERT_EQ(x.size(), bytes_.size());
  const VerifyReport v = verifyBytes(x);
  EXPECT_EQ(v.verdict, Verdict::Tampered);
  EXPECT_GT(v.seq_gaps, 0u);
}

TEST_F(Verify, TruncatedAtRecordBoundaryIsIncompleteOrTamperedWithAnchor) {
  const auto b = std::vector<uint8_t>(bytes_.begin(), bytes_.begin() + static_cast<std::ptrdiff_t>(endOf(all_[100])));
  EXPECT_EQ(verifyBytes(b).verdict, Verdict::Incomplete);
  EXPECT_EQ(verifyBytes(b, &closed_).verdict, Verdict::Tampered);  // 앵커 last_seq 보다 짧다
}

TEST_F(Verify, FileEndCutOffIsIncompleteOrTamperedWithAnchor) {
  // "FILE_END 를 잘라 내고 열린 파일인 척" — 앵커가 없으면 incomplete, 앵커가 있으면 tampered.
  const auto b = std::vector<uint8_t>(bytes_.begin(), bytes_.begin() + static_cast<std::ptrdiff_t>(all_.back().offset));
  const VerifyReport v = verifyBytes(b);
  EXPECT_EQ(v.verdict, Verdict::Incomplete);
  EXPECT_FALSE(v.file_end_ok);
  EXPECT_EQ(v.records, all_.size() - 1);
  EXPECT_EQ(verifyBytes(b, &closed_).verdict, Verdict::Tampered);
}

TEST_F(Verify, WholeSegmentDeletedIsTampered) {
  // 세그먼트 1 = all_[62] SEG_BEGIN … all_[123] SEG_END
  ASSERT_EQ(all_[62].type, RecordType::SegBegin);
  ASSERT_EQ(all_[123].type, RecordType::SegEnd);
  const VerifyReport v = verifyBytes(without(all_[62].offset, endOf(all_[123])));
  EXPECT_EQ(v.verdict, Verdict::Tampered);
  EXPECT_GT(v.seq_gaps, 0u);
  EXPECT_GT(v.pairing_errors, 0u);  // seg_no 0 다음이 2 · FILE_END 표와 다름
}

TEST_F(Verify, FlippedCiphertextAndDowngradeAreTampered) {
  auto b = bytes_;
  b[all_[30].offset + kRecordHeaderSize + 1] ^= 0x10;
  VerifyReport v = verifyBytes(b);
  EXPECT_EQ(v.verdict, Verdict::Tampered);
  EXPECT_EQ(v.auth_failed, 1u);

  // ENCRYPTED 를 끄고 길이 · CRC 를 맞춘 레코드
  b = bytes_;
  uint8_t* h = b.data() + all_[30].offset;
  h[5] &= static_cast<uint8_t>(~kFlagEncrypted);
  const uint32_t len = (h[8] | (h[9] << 8) | (h[10] << 16) | (uint32_t{h[11]} << 24)) + kTagSize;
  for (int i = 0; i < 4; ++i) h[8 + i] = static_cast<uint8_t>(len >> (8 * i));
  const uint32_t crc = nvr::crc32(h, 28);
  for (int i = 0; i < 4; ++i) h[28 + i] = static_cast<uint8_t>(crc >> (8 * i));
  v = verifyBytes(b);
  EXPECT_EQ(v.verdict, Verdict::Tampered);
  EXPECT_EQ(v.downgrade, 1u);
}

TEST_F(Verify, HeaderTamperKeyMissingAndDekRowMismatch) {
  auto b = bytes_;
  b[40] ^= 0x01;  // key_id → 다른 id 라 DEK 가 없다
  EXPECT_EQ(verifyBytes(b).verdict, Verdict::KeyMissing);
  b = bytes_;
  b[100] ^= 0x01;  // file_salt
  const VerifyReport v = verifyBytes(b);
  EXPECT_EQ(v.verdict, Verdict::Tampered);
  EXPECT_FALSE(v.header_ok);

  EXPECT_EQ(verifyFile(orig_, [](uint64_t) { return nullptr; }, nullptr).verdict, Verdict::KeyMissing);
  EXPECT_STREQ(verdictName(Verdict::KeyMissing), "key_missing");
  // keys.db 의 dek 행(day)과 헤더 key_day 가 다르다.
  auto other_day = std::make_shared<DataKey>();
  other_day->key_id = 42;
  other_day->suite = KC_SUITE_LEA256_GCM;
  other_day->day = 20261002;
  other_day->dek = kcrypto::SecretBytes(key_->dek.data(), key_->dek.size());
  EXPECT_EQ(verifyFile(orig_, resolverOf(other_day), nullptr).verdict, Verdict::Tampered);
}

TEST_F(Verify, OpenFileAgainstRecorderAnchor) {
  const auto p = tmp_.path() / "open.nvb";
  auto writer = writeV2(p, key_, 2, 30, false);
  ASSERT_TRUE(writer);
  const auto recs = readAll(p, key_);
  FileAnchor live;
  live.open = true;
  live.last_seq = recs.back().seq;
  live.durable_offset = writer->size();
  EXPECT_EQ(verifyFile(p, resolverOf(key_), &live).verdict, Verdict::OkOpen);
  EXPECT_EQ(verifyFile(p, resolverOf(key_), nullptr).verdict, Verdict::Incomplete);
  FileAnchor ahead = live;
  ahead.last_seq += 5;  // 파일이 앵커보다 짧다
  EXPECT_EQ(verifyFile(p, resolverOf(key_), &ahead).verdict, Verdict::Tampered);
  writer->close(CloseReason::Stop);
  EXPECT_EQ(verifyFile(p, resolverOf(key_), &live).verdict, Verdict::Ok);
}

TEST_F(Verify, RecoveredFileIsRecovered) {
  const auto p = tmp_.path() / "r.nvb";
  writeBytes(p, std::vector<uint8_t>(bytes_.begin(), bytes_.begin() + static_cast<std::ptrdiff_t>(all_[90].offset + 9)));
  recoverFile(p, resolverOf(key_));
  const VerifyReport v = verifyFile(p, resolverOf(key_), nullptr);
  EXPECT_EQ(v.verdict, Verdict::Recovered);
  EXPECT_STREQ(verdictName(v.verdict), "recovered");
  // 원래 앵커(정상 닫힘)와는 다르다.
  EXPECT_EQ(verifyFile(p, resolverOf(key_), &closed_).verdict, Verdict::Tampered);
}

}  // namespace
}  // namespace nvr::store::test
