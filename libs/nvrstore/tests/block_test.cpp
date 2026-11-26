// .nvb v2 쓰기 → 읽기 왕복 · 배타 생성 · 파일 키(salt) · 헤더 태그 · Downgrade · Tail · FILE_END · 5초 상한.
// 아래 "V2 시험 도구"(라이브러리 형식만 주고받는 함수)는 recovery_test.cpp · verify_test.cpp 도 쓴다 — 선언은 각 파일
// 머리에 있다(공용 test_util.h 는 이 카드의 소유 밖이라 고치지 않았다).
#include <fstream>
#include <iterator>
#include <string>

#include <nlohmann/json.hpp>

#include "nvrcore/encoding.h"
#include "nvrcore/time.h"
#include "nvrstore/recovery.h"
#include "test_util.h"

namespace nvr::store::test {

// ---------------------------------------------------------------- V2 시험 도구

std::shared_ptr<const DataKey> makeKey(kc_suite suite, uint8_t seed, uint64_t key_id) {
  auto k = std::make_shared<DataKey>();
  k->key_id = key_id;
  k->suite = suite;
  k->day = 20261001;
  k->dek = kcrypto::SecretBytes(32);
  // makeAead(suite, seed) 와 같은 바이트 — 옛 어댑터가 쓴 파일을 이 DEK 로 읽는 시험에 쓴다.
  for (int i = 0; i < 32; ++i) k->dek.data()[i] = static_cast<uint8_t>(seed * 31 + i);
  return k;
}

KeyResolver resolverOf(std::shared_ptr<const DataKey> key) {
  return [key](uint64_t id) { return id == key->key_id ? key : nullptr; };
}

std::vector<uint8_t> readBytes(const std::filesystem::path& p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

void writeBytes(const std::filesystem::path& p, const std::vector<uint8_t>& b) {
  std::ofstream f(p, std::ios::binary | std::ios::trunc);
  f.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

void xorByte(const std::filesystem::path& p, uint64_t offset, uint8_t x) {
  std::fstream f(p, std::ios::in | std::ios::out | std::ios::binary);
  f.seekg(static_cast<std::streamoff>(offset));
  char c = 0;
  f.read(&c, 1);
  c = static_cast<char>(c ^ x);
  f.seekp(static_cast<std::streamoff>(offset));
  f.write(&c, 1);
}

// 파일 형식이 정한 KBKDF context 바이트 순서를 시험 쪽에서 따로 만들어 파일 키를 얻는다(구현과 독립된 대조).
kcrypto::AeadContext specFileKey(const std::vector<uint8_t>& h, const DataKey& key) {
  std::vector<uint8_t> c = {'N', 'V', 'R', 'B'};
  auto take = [&](size_t at, size_t n) { c.insert(c.end(), h.begin() + at, h.begin() + at + n); };
  take(8, 2);    // u16 version
  take(16, 16);  // camera_uuid
  take(32, 8);   // u64 file_id
  take(56, 1);   // u8 stream
  take(57, 1);   // u8 kind
  take(60, 4);   // u32 key_day
  take(112, 16);  // ref_uuid
  take(80, 32);   // file_salt
  return kcrypto::AeadContext::derived(key.suite, key.dek.span(), "nvr-rec-file/2", c);
}

std::array<uint8_t, 12> specNonce(uint8_t domain, uint32_t seq) {
  return {domain, 0, 0, 0, 0, 0, 0, 0, static_cast<uint8_t>(seq >> 24), static_cast<uint8_t>(seq >> 16),
          static_cast<uint8_t>(seq >> 8), static_cast<uint8_t>(seq)};
}

FileHeaderInfo testHeader() {
  FileHeaderInfo h;
  h.camera = *nvr::Uuid::parse("0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10");
  h.node = *nvr::Uuid::parse("11111111-2222-4333-8444-555555555555");
  h.file_id = 0x0102030405060708ull;
  h.created_us = 1'792'000'000'000'000;
  h.stream = 0;
  h.kind = FileKind::Rec;
  return h;
}

namespace {

struct V2File {
  FileHeaderInfo header;
  std::vector<nvr::Frame> frames;         // 쓴 순서
  std::vector<RecordLocation> locations;  // frames 와 같은 순서
  std::vector<int> frame_seg;             // 프레임이 속한 세그먼트 번호
  std::vector<SegmentSummary> segments;
  FileSummary summary;                     // close 했을 때만
  std::unique_ptr<BlockWriter> writer;     // close 하지 않았으면 열린 채로 넘긴다
};

// 30fps · GOP 30 으로 segments 개의 세그먼트에 frames_per_seg 개씩 쓴다. 몇 프레임에는 DISCONTINUITY · CLOCK_UNSYNCED.
V2File writeV2File(const std::filesystem::path& path, std::shared_ptr<const DataKey> key, int segments,
                   int frames_per_seg, uint32_t seed, bool close) {
  V2File w;
  w.header = testHeader();
  std::mt19937 rng(seed);
  auto writer = BlockWriter::create(path, w.header, key, FsyncPolicy::Segment);
  int64_t ts = w.header.created_us;
  for (int s = 0; s < segments; ++s) {
    writer->beginSegment(SegmentInfo{ts, nvr::Codec::H264, 1920, 1080, 30, kParams, static_cast<uint8_t>(1 + s % 4)});
    for (int i = 0; i < frames_per_seg; ++i) {
      nvr::Frame f = makeFrame(rng, ts, i % 30 == 0);
      f.discontinuity = (i == 45);
      f.clock_unsynced = (i == 46);
      w.locations.push_back(writer->writeFrame(f));
      w.frames.push_back(std::move(f));
      w.frame_seg.push_back(s);
      ts += 33'333;
    }
    w.segments.push_back(writer->endSegment());
  }
  if (close) {
    w.summary = writer->close(CloseReason::Size);
  } else {
    w.writer = std::move(writer);
  }
  return w;
}

}  // namespace

std::unique_ptr<BlockWriter> writeV2(const std::filesystem::path& path, std::shared_ptr<const DataKey> key,
                                     int segments, int frames_per_seg, bool close, FileSummary* sum) {
  V2File w = writeV2File(path, std::move(key), segments, frames_per_seg, 7, close);
  if (sum != nullptr) *sum = w.summary;
  return std::move(w.writer);
}

std::vector<Record> readAll(const std::filesystem::path& path, std::shared_ptr<const DataKey> key) {
  auto reader = BlockReader::open(path, resolverOf(std::move(key)));
  std::vector<Record> out;
  Record r;
  while (reader->nextRecord(r) == ReadStatus::Ok) out.push_back(r);
  return out;
}

namespace {

nlohmann::json payloadJson(const Record& r) { return nlohmann::json::parse(r.payload.begin(), r.payload.end()); }

void expectSameSegment(const SegmentSummary& a, const SegmentSummary& b) {
  EXPECT_EQ(a.seg_no, b.seg_no);
  EXPECT_EQ(a.offset, b.offset);
  EXPECT_EQ(a.length, b.length);
  EXPECT_EQ(a.start_us, b.start_us);
  EXPECT_EQ(a.end_us, b.end_us);
  EXPECT_EQ(a.frames, b.frames);
  EXPECT_EQ(a.bytes, b.bytes);
  EXPECT_EQ(a.kind, b.kind);
  EXPECT_EQ(a.keyframes, b.keyframes);
}

class RoundTrip : public StoreTest, public ::testing::WithParamInterface<kc_suite> {};

TEST_P(RoundTrip, ContentTimestampsFlagsAndFileEndSurvive) {
  const auto key = makeKey(GetParam(), 1, 42);
  const auto path = tmp_.path() / "a.nvb";
  const V2File w = writeV2File(path, key, 3, 100, 7, true);

  auto reader = BlockReader::open(path, resolverOf(key));
  const auto& h = reader->header();
  EXPECT_EQ(h.camera, w.header.camera);
  EXPECT_EQ(h.node, w.header.node);
  EXPECT_EQ(h.file_id, w.header.file_id);
  EXPECT_EQ(h.key_id, 42u);
  EXPECT_EQ(h.created_us, w.header.created_us);
  EXPECT_EQ(h.kind, FileKind::Rec);
  EXPECT_EQ(h.key_day, 20261001u);
  EXPECT_EQ(h.cipher_suite, GetParam());

  size_t fi = 0;
  uint32_t seq = 0;
  Record r;
  for (size_t s = 0; s < w.segments.size(); ++s) {
    ASSERT_EQ(reader->nextRecord(r), ReadStatus::Ok);
    EXPECT_EQ(r.type, RecordType::SegBegin);
    EXPECT_EQ(r.flags, kFlagEncrypted);
    EXPECT_EQ(r.seq, seq++);
    EXPECT_EQ(r.offset, w.segments[s].offset);
    const auto begin = payloadJson(r);
    EXPECT_EQ(begin["seg_no"], s);
    EXPECT_EQ(begin["codec"], "h264");
    EXPECT_EQ(begin["kind"], 1 + s % 4);
    EXPECT_EQ(nvr::base64Decode(begin["params"].get<std::string>()), kParams);

    for (; fi < w.frames.size() && w.frame_seg[fi] == static_cast<int>(s); ++fi) {
      const auto& f = w.frames[fi];
      ASSERT_EQ(reader->nextRecord(r), ReadStatus::Ok) << fi;
      EXPECT_EQ(r.type, RecordType::Frame);
      EXPECT_EQ(r.seq, seq++);
      EXPECT_EQ(r.seg_no, s);
      EXPECT_EQ(r.ts_us, f.ts_us);
      const uint8_t want = kFlagEncrypted | (f.key ? kFlagKey | kFlagConfig : 0) |
                           (f.discontinuity ? kFlagDiscontinuity : 0) | (f.clock_unsynced ? kFlagClockUnsynced : 0);
      EXPECT_EQ(r.flags, want) << fi;
      EXPECT_EQ(r.payload, f.data) << fi;
      EXPECT_EQ(r.offset, w.locations[fi].offset);
      EXPECT_EQ(r.length, kRecordHeaderSize + f.data.size() + kTagSize);
    }

    ASSERT_EQ(reader->nextRecord(r), ReadStatus::Ok);
    EXPECT_EQ(r.type, RecordType::SegEnd);
    EXPECT_EQ(r.seq, seq++);
    EXPECT_EQ(r.offset + r.length, w.segments[s].offset + w.segments[s].length);
    EXPECT_EQ(payloadJson(r)["frames"], w.segments[s].frames);
  }
  // FILE_END 가 마지막 레코드이고 그 뒤는 End(Tail 은 레코드가 아니다).
  ASSERT_EQ(reader->nextRecord(r), ReadStatus::Ok);
  EXPECT_EQ(r.type, RecordType::FileEnd);
  EXPECT_EQ(r.seq, seq);
  EXPECT_EQ(r.seq, w.summary.last_seq);
  EXPECT_EQ(r.tag, w.summary.file_end_tag);
  EXPECT_EQ(payloadJson(r)["reason"], "size");
  EXPECT_EQ(r.offset + r.length + kTailSize, std::filesystem::file_size(path));
  EXPECT_EQ(w.summary.size, std::filesystem::file_size(path));
  EXPECT_EQ(reader->nextRecord(r), ReadStatus::End);
  EXPECT_EQ(reader->nextRecord(r), ReadStatus::End);

  // 임의 위치 읽기
  ASSERT_EQ(reader->readRecordAt(w.locations[123].offset, r), ReadStatus::Ok);
  EXPECT_EQ(r.payload, w.frames[123].data);
}

INSTANTIATE_TEST_SUITE_P(Suites, RoundTrip, ::testing::Values(KC_SUITE_ARIA256_GCM, KC_SUITE_LEA256_GCM),
                         [](const auto& info) {
                           return info.param == KC_SUITE_ARIA256_GCM ? std::string("ARIA256") : std::string("LEA256");
                         });

TEST_F(StoreTest, ReadFileEndRestoresSegmentTable) {
  const auto key = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
  const auto path = tmp_.path() / "fe.nvb";
  const V2File w = writeV2File(path, key, 3, 100, 7, true);
  auto reader = BlockReader::open(path, resolverOf(key));
  Record first;
  ASSERT_EQ(reader->nextRecord(first), ReadStatus::Ok);
  const auto fe = reader->readFileEnd();
  ASSERT_TRUE(fe);
  EXPECT_EQ(fe->last_seq, w.summary.last_seq);
  EXPECT_EQ(fe->tag, w.summary.file_end_tag);
  EXPECT_EQ(fe->reason, "size");
  EXPECT_FALSE(fe->recovered);
  EXPECT_EQ(fe->start_us, w.segments.front().start_us);
  EXPECT_EQ(fe->end_us, w.segments.back().end_us);
  EXPECT_EQ(fe->frames, 300u);
  ASSERT_EQ(fe->segments.size(), w.segments.size());
  for (size_t s = 0; s < w.segments.size(); ++s) expectSameSegment(fe->segments[s], w.segments[s]);
  // readFileEnd 는 차례 읽기 커서를 옮기지 않는다.
  Record second;
  ASSERT_EQ(reader->nextRecord(second), ReadStatus::Ok);
  EXPECT_EQ(second.seq, 1u);

  // FILE_END 가 없는(닫히지 않은) 파일은 nullopt.
  const auto open_path = tmp_.path() / "open.nvb";
  V2File o = writeV2File(open_path, key, 1, 10, 7, false);
  EXPECT_FALSE(BlockReader::open(open_path, resolverOf(key))->readFileEnd());
}

TEST_F(StoreTest, CreateNeverOverwritesExistingFile) {
  const auto key = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
  const auto path = tmp_.path() / "x" / "000000000000002a.nvb";
  writeV2File(path, key, 1, 10, 7, true);
  const auto before = readBytes(path);
  EXPECT_THROW(BlockWriter::create(path, testHeader(), key), FileExists);
  {
    auto aead = makeAead(KC_SUITE_ARIA256_GCM);
#pragma warning(suppress : 4996)
    EXPECT_THROW(BlockWriter(path, testHeader(), aead.get()), FileExists);
  }
  EXPECT_EQ(readBytes(path), before);  // 덮어쓴 바이트 0
}

TEST_F(StoreTest, SameFileIdAndPlaintextGiveDifferentCiphertext) {
  const auto key = makeKey(KC_SUITE_LEA256_GCM, 1, 42);
  const auto a = tmp_.path() / "a.nvb";
  const auto b = tmp_.path() / "b.nvb";
  const V2File wa = writeV2File(a, key, 1, 30, 7, true);
  const V2File wb = writeV2File(b, key, 1, 30, 7, true);
  const auto ba = readBytes(a), bb = readBytes(b);
  ASSERT_EQ(ba.size(), bb.size());
  // file_salt 만 다르고 나머지 헤더 필드는 같다.
  EXPECT_TRUE(std::equal(ba.begin(), ba.begin() + 80, bb.begin()));
  EXPECT_FALSE(std::equal(ba.begin() + 80, ba.begin() + 112, bb.begin() + 80));
  // 같은 seq · 같은 평문의 FRAME 암호문이 다르다(파일 키가 다르다).
  const uint64_t off = wa.locations[0].offset + kRecordHeaderSize;
  ASSERT_EQ(wa.locations[0].offset, wb.locations[0].offset);
  EXPECT_FALSE(std::equal(ba.begin() + off, ba.begin() + off + 64, bb.begin() + off));
}

TEST_F(StoreTest, FileKeyHeaderTagAndNonceFollowSpec) {
  const auto key = makeKey(KC_SUITE_ARIA256_GCM, 4, 42);
  const auto path = tmp_.path() / "spec.nvb";
  const V2File w = writeV2File(path, key, 1, 5, 7, true);
  const auto bytes = readBytes(path);
  const std::vector<uint8_t> h(bytes.begin(), bytes.begin() + kFileHeaderSize);
  EXPECT_EQ(std::string(h.begin(), h.begin() + 8), "NVRB0002");
  EXPECT_EQ(h[8] | (h[9] << 8), 2);
  EXPECT_EQ(h[57], 1);  // kind rec
  EXPECT_EQ(h[58], 1);  // kdf KBKDF
  auto fk = specFileKey(h, *key);
  // 헤더 태그 = GCM(파일 키, 02 ‖ 0×11, aad = bytes[0..4064)) 의 태그
  const auto hn = specNonce(2, 0);
  uint8_t tag[16];
  ASSERT_EQ(fk.seal(hn.data(), h.data(), kHeaderTagOffset, nullptr, 0, nullptr, tag), KC_OK);
  EXPECT_TRUE(std::equal(tag, tag + 16, h.begin() + kHeaderTagOffset));
  // 첫 FRAME(seq 1) 은 domain 0 논스로 열린다.
  const auto& loc = w.locations[0];
  const uint8_t* rec = bytes.data() + loc.offset;
  const size_t n = w.frames[0].data.size();
  std::vector<uint8_t> out(n);
  const auto n0 = specNonce(0, 1);
  EXPECT_EQ(fk.open(n0.data(), rec, kRecordHeaderSize, rec + kRecordHeaderSize, n, out.data(),
                    rec + kRecordHeaderSize + n),
            KC_OK);
  EXPECT_EQ(out, w.frames[0].data);
}

TEST_F(StoreTest, EveryHeaderFieldByteIsAuthenticated) {
  const auto key = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
  // key_id 를 바꿔도 같은 DEK 를 주는 resolver — 헤더 태그만으로 잡는지 본다.
  const KeyResolver any = [key](uint64_t) { return key; };
  const auto orig = tmp_.path() / "orig.nvb";
  writeV2File(orig, key, 1, 5, 7, true);
  ASSERT_NO_THROW(BlockReader::open(orig, any));

  struct Case {
    const char* name;
    uint64_t offset;
    uint8_t x;
  };
  const Case auth[] = {{"cipher_suite", 10, 0x03},  // 1 → 2(LEA)
                       {"camera_uuid", 20, 0x01},  {"file_id", 33, 0x01},  {"key_id", 40, 0x01},
                       {"created_us", 50, 0x01},   {"stream", 56, 0x01},   {"kind", 57, 0x02},
                       {"reserved", 59, 0x01},     {"key_day", 60, 0x01},  {"node_uuid", 70, 0x01},
                       {"file_salt", 90, 0x01},    {"ref_uuid", 120, 0x01}, {"zero_fill", 128, 0x01},
                       {"zero_fill_end", 4063, 0x01}, {"header_tag", 4070, 0x01}};
  for (const auto& c : auth) {
    SCOPED_TRACE(c.name);
    const auto p = tmp_.path() / "t.nvb";
    std::filesystem::copy_file(orig, p, std::filesystem::copy_options::overwrite_existing);
    xorByte(p, c.offset, c.x);
    EXPECT_THROW(BlockReader::open(p, any), HeaderAuthFailed);
  }
  // 인증 전에 보는 형식 필드는 형식 오류로 거절한다.
  const Case format[] = {{"magic", 0, 0x01}, {"header_size", 13, 0x01}, {"kdf", 58, 0x04}, {"tail_zero", 4090, 0x01}};
  for (const auto& c : format) {
    SCOPED_TRACE(c.name);
    const auto p = tmp_.path() / "t.nvb";
    std::filesystem::copy_file(orig, p, std::filesystem::copy_options::overwrite_existing);
    xorByte(p, c.offset, c.x);
    EXPECT_THROW(BlockReader::open(p, any), BadHeader);
  }
  {
    const auto p = tmp_.path() / "t.nvb";
    std::filesystem::copy_file(orig, p, std::filesystem::copy_options::overwrite_existing);
    xorByte(p, 8, 0x03);  // version 2 → 1
    EXPECT_THROW(BlockReader::open(p, any), BadVersion);
  }
  // 다른 DEK · 없는 DEK
  EXPECT_THROW(BlockReader::open(orig, resolverOf(makeKey(KC_SUITE_ARIA256_GCM, 9, 42))), HeaderAuthFailed);
  EXPECT_THROW(BlockReader::open(orig, resolverOf(makeKey(KC_SUITE_ARIA256_GCM, 1, 7))), KeyMissing);
  // peekHeader 는 인증 없이 읽는다.
  const auto peek = BlockReader::peekHeader(orig);
  ASSERT_TRUE(peek);
  EXPECT_EQ(peek->key_id, 42u);
  EXPECT_EQ(peek->cipher_suite, KC_SUITE_ARIA256_GCM);
  EXPECT_EQ(peek->key_day, 20261001u);
}

TEST_F(StoreTest, PlaintextRecordInEncryptedFileIsDowngrade) {
  const auto key = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
  const auto path = tmp_.path() / "dg.nvb";
  const V2File w = writeV2File(path, key, 1, 30, 7, true);
  // ENCRYPTED 를 끄고 태그 16B 를 payload 로 넣어 길이를 맞춘 뒤 CRC 를 다시 계산한다(공격자가 할 수 있는 일).
  const uint64_t off = w.locations[5].offset;
  auto bytes = readBytes(path);
  uint8_t* h = bytes.data() + off;
  h[5] &= static_cast<uint8_t>(~kFlagEncrypted);
  const uint32_t len = (h[8] | (h[9] << 8) | (h[10] << 16) | (uint32_t{h[11]} << 24)) + kTagSize;
  for (int i = 0; i < 4; ++i) h[8 + i] = static_cast<uint8_t>(len >> (8 * i));
  const uint32_t crc = nvr::crc32(h, 28);
  for (int i = 0; i < 4; ++i) h[28 + i] = static_cast<uint8_t>(crc >> (8 * i));
  writeBytes(path, bytes);

  auto reader = BlockReader::open(path, resolverOf(key));
  Record r;
  EXPECT_EQ(reader->readRecordAt(off, r), ReadStatus::Downgrade);
  EXPECT_TRUE(r.payload.empty());
  // 길이는 맞으므로 다음 레코드는 그대로 읽힌다.
  ASSERT_EQ(reader->nextRecord(r), ReadStatus::Ok);
  EXPECT_EQ(r.payload, w.frames[6].data);
}

TEST_F(StoreTest, PlaintextSuiteZero) {
  const auto key = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
  const auto path = tmp_.path() / "plain.nvb";
  writeV2File(path, key, 1, 5, 7, true);
  xorByte(path, 10, 0x01);  // suite 1 → 0
#ifdef NVR_INSECURE_DEV
  EXPECT_THROW(BlockReader::open(path, resolverOf(key)), HeaderAuthFailed);
  // 시험 모드 빌드는 평문 파일을 쓰고 읽는다.
  const auto p2 = tmp_.path() / "plain2.nvb";
  auto w = BlockWriter::create(p2, testHeader(), nullptr, FsyncPolicy::None);
  std::mt19937 rng(1);
  w->beginSegment(SegmentInfo{});
  const auto f = makeFrame(rng, 1, true);
  w->writeFrame(f);
  w->close(CloseReason::Stop);
  auto r = BlockReader::open(p2, {});
  Record rec;
  ASSERT_EQ(r->nextRecord(rec), ReadStatus::Ok);
  ASSERT_EQ(r->nextRecord(rec), ReadStatus::Ok);
  EXPECT_EQ(rec.payload, f.data);
  EXPECT_EQ(rec.flags & kFlagEncrypted, 0);
#else
  // 운영 빌드는 평문 파일을 읽지도 쓰지도 않는다.
  EXPECT_THROW(BlockReader::open(path, resolverOf(key)), BadHeader);
  EXPECT_FALSE(BlockReader::peekHeader(path));
  EXPECT_THROW(BlockWriter::create(tmp_.path() / "p.nvb", testHeader(), nullptr), std::invalid_argument);
#pragma warning(suppress : 4996)
  EXPECT_THROW(BlockWriter(tmp_.path() / "q.nvb", testHeader(), nullptr), std::runtime_error);
#endif
}

TEST_F(StoreTest, BytesAfterTailOrBrokenTailAreBadTail) {
  const auto key = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
  const auto orig = tmp_.path() / "tail.nvb";
  const V2File w = writeV2File(orig, key, 1, 10, 7, true);
  const uint64_t size = std::filesystem::file_size(orig);
  const uint64_t fe_off = w.segments.back().offset + w.segments.back().length;  // FILE_END 는 마지막 세그먼트 바로 뒤

  auto check = [&](const std::filesystem::path& p) {
    auto reader = BlockReader::open(p, resolverOf(key));
    Record r;
    EXPECT_EQ(reader->readRecordAt(fe_off, r), ReadStatus::BadTail);
    EXPECT_EQ(r.type, RecordType::FileEnd);
    EXPECT_EQ(reader->nextRecord(r), ReadStatus::End);
    EXPECT_FALSE(reader->readFileEnd());
  };
  {
    const auto p = tmp_.path() / "extra.nvb";
    std::filesystem::copy_file(orig, p);
    auto b = readBytes(p);
    b.push_back(0);
    writeBytes(p, b);
    check(p);
  }
  {
    const auto p = tmp_.path() / "crc.nvb";
    std::filesystem::copy_file(orig, p);
    xorByte(p, size - 2, 0x01);
    check(p);
  }
  {
    const auto p = tmp_.path() / "short.nvb";
    std::filesystem::copy_file(orig, p);
    std::filesystem::resize_file(p, size - 3);
    check(p);
  }
}

TEST_F(StoreTest, OneFlippedCiphertextByteFailsOnlyThatRecord) {
  const auto key = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
  const auto path = tmp_.path() / "b.nvb";
  const V2File w = writeV2File(path, key, 3, 100, 7, true);
  const size_t victim = 150;
  xorByte(path, w.locations[victim].offset + kRecordHeaderSize + 10, 0x5a);

  auto reader = BlockReader::open(path, resolverOf(key));
  Record r;
  EXPECT_EQ(reader->readRecordAt(w.locations[victim].offset, r), ReadStatus::AuthFailed);
  EXPECT_TRUE(r.payload.empty());
  EXPECT_EQ(reader->readRecordAt(w.locations[victim + 1].offset, r), ReadStatus::Ok);
  EXPECT_EQ(r.payload, w.frames[victim + 1].data);
  reader->seek(kFileHeaderSize);
  size_t ok = 0, failed = 0;
  for (;;) {
    const ReadStatus st = reader->nextRecord(r);
    if (st == ReadStatus::End) break;
    ASSERT_TRUE(st == ReadStatus::Ok || st == ReadStatus::AuthFailed);
    (st == ReadStatus::Ok ? ok : failed)++;
  }
  EXPECT_EQ(failed, 1u);
  EXPECT_EQ(ok, w.frames.size() + 2 * w.segments.size() - 1 + 1);  // + FILE_END
}

TEST_F(StoreTest, FsyncCapWithFakeClock) {
  const auto key = makeKey(KC_SUITE_LEA256_GCM, 1, 42);
  struct Case {
    FsyncPolicy policy;
    int syncs;            // 20초(600프레임) 동안
    int64_t max_gap_us;   // 마지막 프레임과 durableUs 의 최대 간격
  };
  // 첫 프레임에서 한 번(만든 뒤 처음) 동기화한 다음 상한마다 한 번.
  const Case cases[] = {{FsyncPolicy::Segment, 4, 5'000'000}, {FsyncPolicy::Second, 20, 1'000'000},
                        {FsyncPolicy::None, 0, INT64_MAX}};
  int n = 0;
  for (const auto& c : cases) {
    SCOPED_TRACE(n);
    auto w = BlockWriter::create(tmp_.path() / ("clk" + std::to_string(n++) + ".nvb"), testHeader(), key, c.policy);
    // 가짜 시계는 실제 시계보다 한 시간 앞에서 시작한다 — writeFrame 안의 실제 시계 검사는 상한에 닿지 않는다.
    const auto t0 = std::chrono::steady_clock::now() + std::chrono::hours(1);
    std::mt19937 rng(5);
    const int64_t base = 1'792'000'000'000'000;
    w->beginSegment(SegmentInfo{base, nvr::Codec::H264, 640, 360, 30, kParams});
    int syncs = 0;
    int64_t durable = w->durableUs(), max_gap = 0;
    EXPECT_EQ(durable, 0);
    for (int i = 0; i < 600; ++i) {
      const int64_t ts = base + int64_t{i} * 33'333;
      w->writeFrame(makeFrame(rng, ts, i % 30 == 0));
      w->tick(t0 + std::chrono::milliseconds(i * 1000 / 30));
      if (w->durableUs() != durable) {
        ++syncs;
        durable = w->durableUs();
        EXPECT_EQ(durable, ts);  // 동기화는 그때까지 쓴 마지막 프레임까지 덮는다
      }
      if (durable != 0) max_gap = std::max(max_gap, ts - durable);
    }
    EXPECT_EQ(syncs, c.syncs);
    if (c.syncs > 0) EXPECT_LE(max_gap, c.max_gap_us);
    w->endSegment();
    if (c.policy == FsyncPolicy::Segment) EXPECT_EQ(w->durableUs(), base + 599 * 33'333);  // SEG_END 뒤 동기화
    w->close(CloseReason::Stop);
  }
}

TEST_F(StoreTest, TwoMegabyteIdrRecordAndPayloadLimit) {
  const auto key = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
  const auto path = tmp_.path() / "4k.nvb";
  auto w = BlockWriter::create(path, testHeader(), key);
  w->beginSegment(SegmentInfo{1, nvr::Codec::H265, 3840, 2160, 30, kParams});
  nvr::Frame idr;
  idr.ts_us = 1;
  idr.key = true;
  idr.codec = nvr::Codec::H265;
  idr.data.resize(2u << 20);
  std::mt19937 rng(9);
  for (auto& b : idr.data) b = static_cast<uint8_t>(rng() | 1);
  const auto loc = w->writeFrame(idr);
  EXPECT_EQ(loc.length, kRecordHeaderSize + idr.data.size() + kTagSize);
  nvr::Frame huge = idr;
  huge.data.resize(kMaxPayload + 1);
  EXPECT_THROW(w->writeFrame(huge), std::runtime_error);
  w->endSegment();
  w->close(CloseReason::Stop);

  auto reader = BlockReader::open(path, resolverOf(key));
  Record r;
  ASSERT_EQ(reader->readRecordAt(loc.offset, r), ReadStatus::Ok);
  EXPECT_EQ(r.payload, idr.data);
  EXPECT_EQ(r.codec, nvr::Codec::H265);
}

TEST_F(StoreTest, ReaderFollowsFileWhileWriterKeepsItOpen) {
  const auto key = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
  const auto path = tmp_.path() / "live.nvb";
  auto writer = BlockWriter::create(path, testHeader(), key, FsyncPolicy::None);
  std::mt19937 rng(3);
  writer->beginSegment(SegmentInfo{});
  writer->writeFrame(makeFrame(rng, 1, true));
  writer->endSegment();

  auto reader = BlockReader::open(path, resolverOf(key));
  Record r;
  for (int i = 0; i < 3; ++i) ASSERT_EQ(reader->nextRecord(r), ReadStatus::Ok);
  EXPECT_EQ(reader->nextRecord(r), ReadStatus::Eof);

  writer->beginSegment(SegmentInfo{});
  writer->writeFrame(makeFrame(rng, 2, false));
  writer->endSegment();
  for (int i = 0; i < 3; ++i) ASSERT_EQ(reader->nextRecord(r), ReadStatus::Ok);
  EXPECT_EQ(r.type, RecordType::SegEnd);
  EXPECT_EQ(reader->nextRecord(r), ReadStatus::Eof);
  writer->close(CloseReason::Stop);
  ASSERT_EQ(reader->nextRecord(r), ReadStatus::Ok);
  EXPECT_EQ(r.type, RecordType::FileEnd);
  EXPECT_EQ(reader->nextRecord(r), ReadStatus::End);
}

TEST_F(StoreTest, WriterRejectsMisuse) {
  const auto key = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
  auto writer = BlockWriter::create(tmp_.path() / "d.nvb", testHeader(), key, FsyncPolicy::None);
  EXPECT_THROW(writer->writeFrame(nvr::Frame{}), std::runtime_error);
  EXPECT_THROW(writer->endSegment(), std::runtime_error);
  writer->beginSegment(SegmentInfo{});
  EXPECT_TRUE(writer->inSegment());
  EXPECT_THROW(writer->beginSegment(SegmentInfo{}), std::runtime_error);
  writer->close(CloseReason::Stop);
  EXPECT_THROW(writer->close(CloseReason::Stop), std::runtime_error);
}

// 옛 BlockWriter(AeadContext*) · BlockReader(AeadContext*) 어댑터: v2 로 쓰고, 옛 리더는 FILE_END 에서 Eof 를
// 돌려주며, DEK 를 받는 새 리더도 같은 파일을 읽는다.
#pragma warning(push)
#pragma warning(disable : 4996)
TEST_F(StoreTest, LegacyAdapterWritesV2) {
  auto aead = makeAead(KC_SUITE_ARIA256_GCM, 3);
  const auto path = tmp_.path() / "legacy.nvb";
  const WrittenFile w = writeTestFile(path, aead.get(), 2, 40);
  const auto bytes = readBytes(path);
  EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 8), "NVRB0002");

  BlockReader legacy(path, aead.get());
  EXPECT_TRUE(legacy.headerMacOk());
  EXPECT_EQ(legacy.header().key_id, 42u);
  EXPECT_EQ(legacy.header().cipher_suite, KC_SUITE_ARIA256_GCM);
  EXPECT_EQ(legacy.header().key_day, static_cast<uint32_t>(std::stoul(nvr::dayOf(w.header.created_us))));
  Record r;
  size_t n = 0;
  ReadStatus st;
  while ((st = legacy.nextRecord(r)) == ReadStatus::Ok) ++n;
  EXPECT_EQ(st, ReadStatus::Eof);
  EXPECT_EQ(n, w.frames.size() + 2 * w.segments.size());
  EXPECT_FALSE(BlockReader(path, makeAead(KC_SUITE_ARIA256_GCM, 4).get()).headerMacOk());

  auto modern = BlockReader::open(path, resolverOf(makeKey(KC_SUITE_ARIA256_GCM, 3, 42)));
  ASSERT_EQ(modern->readRecordAt(w.locations[10].offset, r), ReadStatus::Ok);
  EXPECT_EQ(r.payload, w.frames[10].data);
  const auto fe = modern->readFileEnd();
  ASSERT_TRUE(fe);
  EXPECT_EQ(fe->reason, "stop");
  EXPECT_EQ(fe->segments.size(), w.segments.size());
  EXPECT_THROW(BlockReader::open(path, resolverOf(makeKey(KC_SUITE_ARIA256_GCM, 4, 42))), HeaderAuthFailed);

  // DEK 로 쓴 새 파일은 옛 리더(DEK 컨텍스트만 있음)가 열 수 없다 — 헤더 태그 실패 · 레코드 AuthFailed.
  const auto v2 = tmp_.path() / "v2.nvb";
  writeV2File(v2, makeKey(KC_SUITE_ARIA256_GCM, 3, 42), 1, 3, 7, true);
  BlockReader old(v2, aead.get());
  EXPECT_FALSE(old.headerMacOk());
  EXPECT_EQ(old.nextRecord(r), ReadStatus::AuthFailed);
}
#pragma warning(pop)

}  // namespace
}  // namespace nvr::store::test

namespace nvr::store::test {
namespace {

// 버리기(abandon): 버퍼의 레코드는 버리고 FILE_END 없이 닫는다 — 디스크에는 마지막으로 내보낸 바이트까지만 남고, 소멸자가 다시
// 닫지 않으며, recoverFile 이 그 앞 세그먼트까지 살린다(S5 R2).
TEST_F(StoreTest, AbandonKeepsOnlyFlushedBytesAndRecoverClosesIt) {
  const auto key = makeKey(KC_SUITE_ARIA256_GCM, 1, 42);
  const auto path = tmp_.path() / "abandon.nvb";
  std::mt19937 rng(3);
  uint64_t flushed = 0;
  {
    auto w = BlockWriter::create(path, testHeader(), key, FsyncPolicy::Segment);
    int64_t ts = testHeader().created_us;
    w->beginSegment(SegmentInfo{ts, nvr::Codec::H264, 640, 360, 30, kParams});
    for (int i = 0; i < 30; ++i, ts += 33'333) w->writeFrame(makeFrame(rng, ts, i == 0));
    w->endSegment();  // 정책 Segment — 여기까지 디스크로 내보냈다
    flushed = std::filesystem::file_size(path);
    w->beginSegment(SegmentInfo{ts, nvr::Codec::H264, 640, 360, 30, kParams});
    for (int i = 0; i < 5; ++i, ts += 33'333) w->writeFrame(makeFrame(rng, ts, i == 0));
    w->abandon();
    w->abandon();  // 두 번 불러도 된다
    EXPECT_EQ(std::filesystem::file_size(path), flushed);
  }
  EXPECT_EQ(std::filesystem::file_size(path), flushed);  // 소멸자가 FILE_END 를 덧붙이지 않았다
  EXPECT_FALSE(BlockReader::open(path, resolverOf(key))->readFileEnd());
  const RecoveryResult rr = recoverFile(path, resolverOf(key));
  EXPECT_EQ(rr.segments.size(), 1u);
  EXPECT_EQ(rr.auth_failed, 0u);
}

}  // namespace
}  // namespace nvr::store::test
