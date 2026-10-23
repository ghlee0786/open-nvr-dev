// .nvb 쓰기 → 읽기 왕복 · 레코드 단위 변조 감지 · I-frame 위치 표 · 헤더 변조(PRD R2.2).
#include <fstream>
#include <string>

#include <nlohmann/json.hpp>

#include "nvrcore/encoding.h"
#include "test_util.h"

namespace nvr::store::test {
namespace {

void flipByte(const std::filesystem::path& p, uint64_t offset) {
  std::fstream f(p, std::ios::in | std::ios::out | std::ios::binary);
  f.seekg(static_cast<std::streamoff>(offset));
  char c = 0;
  f.read(&c, 1);
  c = static_cast<char>(c ^ 0x5a);
  f.seekp(static_cast<std::streamoff>(offset));
  f.write(&c, 1);
}

nlohmann::json payloadJson(const Record& r) { return nlohmann::json::parse(r.payload.begin(), r.payload.end()); }

class RoundTrip : public StoreTest, public ::testing::WithParamInterface<int> {};

TEST_P(RoundTrip, ContentTimestampsAndFlagsSurvive) {
  const int suite = GetParam();
  auto aead = suite ? makeAead(static_cast<kc_suite>(suite)) : nullptr;
  const auto path = tmp_.path() / "a.nvb";
  const WrittenFile w = writeTestFile(path, aead.get());

  BlockReader reader(path, aead.get());
  EXPECT_TRUE(reader.headerMacOk());
  EXPECT_EQ(reader.header().camera, w.header.camera);
  EXPECT_EQ(reader.header().file_id, w.header.file_id);
  EXPECT_EQ(reader.header().key_id, w.header.key_id);
  EXPECT_EQ(reader.header().created_us, w.header.created_us);
  EXPECT_EQ(reader.header().node, w.header.node);
  EXPECT_EQ(reader.header().cipher_suite, suite);

  const uint8_t enc = suite ? kFlagEncrypted : 0;
  size_t fi = 0;
  uint32_t seq = 0;
  Record r;
  for (size_t s = 0; s < w.segments.size(); ++s) {
    ASSERT_EQ(reader.nextRecord(r), ReadStatus::Ok);
    EXPECT_EQ(r.type, RecordType::SegBegin);
    EXPECT_EQ(r.flags, enc);
    EXPECT_EQ(r.seq, seq++);
    EXPECT_EQ(r.offset, w.segments[s].offset);
    const auto begin = payloadJson(r);
    EXPECT_EQ(begin["seg_no"], s);
    EXPECT_EQ(begin["start_us"], w.segments[s].start_us);
    EXPECT_EQ(begin["codec"], "h264");
    EXPECT_EQ(begin["width"], 1920);
    EXPECT_EQ(begin["height"], 1080);
    EXPECT_EQ(begin["fps"], 30);
    EXPECT_EQ(nvr::base64Decode(begin["params"].get<std::string>()), kParams);

    for (; fi < w.frames.size() && w.frame_seg[fi] == static_cast<int>(s); ++fi) {
      const auto& f = w.frames[fi];
      ASSERT_EQ(reader.nextRecord(r), ReadStatus::Ok) << fi;
      EXPECT_EQ(r.type, RecordType::Frame);
      EXPECT_EQ(r.seq, seq++);
      EXPECT_EQ(r.seg_no, s);
      EXPECT_EQ(r.ts_us, f.ts_us);
      EXPECT_EQ(r.codec, nvr::Codec::H264);
      EXPECT_EQ(r.track, nvr::Track::Video);
      const uint8_t want = enc | (f.key ? kFlagKey | kFlagConfig : 0) | (f.discontinuity ? kFlagDiscontinuity : 0);
      EXPECT_EQ(r.flags, want) << fi;
      EXPECT_EQ(r.payload, f.data) << fi;
      EXPECT_EQ(r.offset, w.locations[fi].offset);
      EXPECT_EQ(r.length, w.locations[fi].length);
      EXPECT_EQ(w.locations[fi].file_id, w.header.file_id);
      EXPECT_EQ(r.length, kRecordHeaderSize + f.data.size() + (suite ? kTagSize : 0));
    }

    ASSERT_EQ(reader.nextRecord(r), ReadStatus::Ok);
    EXPECT_EQ(r.type, RecordType::SegEnd);
    EXPECT_EQ(r.seq, seq++);
    const auto& sum = w.segments[s];
    EXPECT_EQ(r.offset + r.length, sum.offset + sum.length);
    const auto end = payloadJson(r);
    EXPECT_EQ(end["seg_no"], s);
    EXPECT_EQ(end["start_us"], sum.start_us);
    EXPECT_EQ(end["end_us"], sum.end_us);
    EXPECT_EQ(end["frames"], sum.frames);
    EXPECT_EQ(end["bytes"], sum.bytes);
    ASSERT_EQ(end["keyframes"].size(), sum.keyframes.size());
    for (size_t k = 0; k < sum.keyframes.size(); ++k) {
      EXPECT_EQ(end["keyframes"][k][0], sum.keyframes[k].first);
      EXPECT_EQ(end["keyframes"][k][1], sum.keyframes[k].second);
    }
    EXPECT_EQ(sum.frames, 100u);
    EXPECT_EQ(sum.keyframes.size(), 4u);  // 0 · 30 · 60 · 90
  }
  EXPECT_EQ(reader.nextRecord(r), ReadStatus::Eof);
  EXPECT_EQ(fi, w.frames.size());

  // 임의 위치 읽기
  ASSERT_EQ(reader.readRecordAt(w.locations[123].offset, r), ReadStatus::Ok);
  EXPECT_EQ(r.payload, w.frames[123].data);
  EXPECT_EQ(std::filesystem::file_size(path), w.segments.back().offset + w.segments.back().length);
}

INSTANTIATE_TEST_SUITE_P(Suites, RoundTrip, ::testing::Values(KC_SUITE_ARIA256_GCM, KC_SUITE_LEA256_GCM, 0),
                         [](const auto& info) {
                           return info.param == KC_SUITE_ARIA256_GCM  ? std::string("ARIA256")
                                  : info.param == KC_SUITE_LEA256_GCM ? std::string("LEA256")
                                                                      : std::string("Plain");
                         });

TEST_F(StoreTest, OneFlippedCiphertextByteFailsOnlyThatRecord) {
  auto aead = makeAead(KC_SUITE_ARIA256_GCM);
  const auto path = tmp_.path() / "b.nvb";
  const WrittenFile w = writeTestFile(path, aead.get());
  const size_t victim = 150;
  flipByte(path, w.locations[victim].offset + kRecordHeaderSize + 10);

  BlockReader reader(path, aead.get());
  Record r;
  EXPECT_EQ(reader.readRecordAt(w.locations[victim].offset, r), ReadStatus::AuthFailed);
  EXPECT_TRUE(r.payload.empty());
  EXPECT_EQ(reader.readRecordAt(w.locations[victim - 1].offset, r), ReadStatus::Ok);
  EXPECT_EQ(r.payload, w.frames[victim - 1].data);
  EXPECT_EQ(reader.readRecordAt(w.locations[victim + 1].offset, r), ReadStatus::Ok);
  EXPECT_EQ(r.payload, w.frames[victim + 1].data);

  // 처음부터 차례로 읽어도 손상 레코드 하나만 실패하고 끝까지 간다.
  reader.seek(kFileHeaderSize);
  size_t ok = 0, failed = 0;
  for (;;) {
    const ReadStatus st = reader.nextRecord(r);
    if (st == ReadStatus::Eof) break;
    ASSERT_TRUE(st == ReadStatus::Ok || st == ReadStatus::AuthFailed);
    if (st == ReadStatus::Ok) {
      ++ok;
    } else {
      ++failed;
      EXPECT_EQ(r.offset, w.locations[victim].offset);
    }
  }
  EXPECT_EQ(failed, 1u);
  EXPECT_EQ(ok, w.frames.size() + 2 * w.segments.size() - 1);
}

TEST_F(StoreTest, KeyframeOffsetsPointAtKeyFrames) {
  auto aead = makeAead(KC_SUITE_LEA256_GCM);
  const auto path = tmp_.path() / "c.nvb";
  const WrittenFile w = writeTestFile(path, aead.get());
  BlockReader reader(path, aead.get());
  size_t n = 0;
  for (const auto& seg : w.segments) {
    for (const auto& [ts, off] : seg.keyframes) {
      Record r;
      ASSERT_EQ(reader.readRecordAt(off, r), ReadStatus::Ok);
      EXPECT_EQ(r.type, RecordType::Frame);
      EXPECT_TRUE(r.flags & kFlagKey);
      EXPECT_TRUE(r.flags & kFlagConfig);
      EXPECT_EQ(r.ts_us, ts);
      ++n;
    }
  }
  EXPECT_EQ(n, 12u);
}

TEST_F(StoreTest, HeaderTamperIsDetected) {
  auto aead = makeAead(KC_SUITE_ARIA256_GCM);
  const auto enc = tmp_.path() / "enc.nvb";
  const auto plain = tmp_.path() / "plain.nvb";
  writeTestFile(enc, aead.get(), 1, 10);
  writeTestFile(plain, nullptr, 1, 10);
  EXPECT_TRUE(BlockReader(enc, aead.get()).headerMacOk());
  EXPECT_TRUE(BlockReader(plain, nullptr).headerMacOk());

  // 다른 키로는 맞지 않는다.
  auto other = makeAead(KC_SUITE_ARIA256_GCM, 9);
  EXPECT_FALSE(BlockReader(enc, other.get()).headerMacOk());

  flipByte(enc, 40);  // key_id
  flipByte(plain, 100);  // 0 채움 영역도 MAC 범위다
  EXPECT_FALSE(BlockReader(enc, aead.get()).headerMacOk());
  EXPECT_FALSE(BlockReader(plain, nullptr).headerMacOk());

  // peekHeader 는 인증 없이 읽는다.
  auto peek = BlockReader::peekHeader(enc);
  ASSERT_TRUE(peek);
  EXPECT_NE(peek->key_id, 42u);
  EXPECT_EQ(peek->cipher_suite, KC_SUITE_ARIA256_GCM);
}

TEST_F(StoreTest, ReaderFollowsFileWhileWriterKeepsItOpen) {
  auto aead = makeAead(KC_SUITE_ARIA256_GCM);
  const auto path = tmp_.path() / "live.nvb";
  BlockWriter writer(path, FileHeaderInfo{}, aead.get(), FsyncPolicy::None);
  std::mt19937 rng(3);
  writer.beginSegment(SegmentInfo{});
  writer.writeFrame(makeFrame(rng, 1, true));
  writer.endSegment();

  BlockReader reader(path, aead.get());
  Record r;
  for (int i = 0; i < 3; ++i) ASSERT_EQ(reader.nextRecord(r), ReadStatus::Ok);
  EXPECT_EQ(reader.nextRecord(r), ReadStatus::Eof);

  // 같은 리더가 EOF 뒤에 덧붙은 세그먼트를 이어 읽는다.
  writer.beginSegment(SegmentInfo{});
  writer.writeFrame(makeFrame(rng, 2, false));
  writer.endSegment();
  for (int i = 0; i < 3; ++i) ASSERT_EQ(reader.nextRecord(r), ReadStatus::Ok);
  EXPECT_EQ(r.type, RecordType::SegEnd);
  EXPECT_EQ(r.offset + r.length, writer.size());
  EXPECT_EQ(reader.nextRecord(r), ReadStatus::Eof);
}

TEST_F(StoreTest, WriterRejectsFrameOutsideSegment) {
  BlockWriter writer(tmp_.path() / "d.nvb", FileHeaderInfo{}, nullptr, FsyncPolicy::None);
  EXPECT_THROW(writer.writeFrame(nvr::Frame{}), std::runtime_error);
  EXPECT_THROW(writer.endSegment(), std::runtime_error);
  writer.beginSegment(SegmentInfo{});
  EXPECT_TRUE(writer.inSegment());
  EXPECT_THROW(writer.beginSegment(SegmentInfo{}), std::runtime_error);
}

}  // namespace
}  // namespace nvr::store::test
