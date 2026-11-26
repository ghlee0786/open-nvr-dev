// 기존 녹화(헤더 kdf 0x80 — 옛 BlockWriter(AeadContext*) 생성자가 쓴 파일)를 DEK 를 받는 새 경로가 계속 읽는지:
// 열기 · 검증 · 복구 · 재구축 · 시작 때 맞추기 · 같은 DEK 아래 kdf 1 파일과 섞인 날. 이미 배포된 판이 쓴 파일이
// 보존 기간 동안 남으므로, 읽기 갈래(BlockReader::open 의 0x80)를 지우면 이 시험이 모두 실패해야 한다.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>

#include "nvrcore/time.h"
#include "nvrstore/file_id_allocator.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"
#include "nvrstore/recovery.h"
#include "nvrstore/verify.h"
#include "test_util.h"

namespace nvr::store::test {

// block_test.cpp 의 V2 시험 도구
std::shared_ptr<const DataKey> makeKey(kc_suite suite, uint8_t seed, uint64_t key_id);
KeyResolver resolverOf(std::shared_ptr<const DataKey> key);
std::vector<uint8_t> readBytes(const std::filesystem::path& p);
void xorByte(const std::filesystem::path& p, uint64_t offset, uint8_t x);
kcrypto::AeadContext specFileKey(const std::vector<uint8_t>& h, const DataKey& key);
std::array<uint8_t, 12> specNonce(uint8_t domain, uint32_t seq);

namespace {

namespace fs = std::filesystem;

constexpr int64_t kSec = 1'000'000;
constexpr uint8_t kLegacyKdf = 0x80;  // 이미 저장된 파일에 있는 값이라 구현 상수를 쓰지 않는다
constexpr int kFps = 30;
const std::string kCam = "0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10";
const std::string kDay = "20261001";  // makeKey 의 day

struct Legacy {
  uint64_t id = 0;
  fs::path path;
  std::vector<nvr::Frame> frames;
  std::vector<RecordLocation> locations;
  std::vector<SegmentSummary> segs;
  FileAnchor anchor;
};

class LegacyKdf : public StoreTest, public ::testing::WithParamInterface<kc_suite> {
 protected:
  void SetUp() override {
    StoreTest::SetUp();
    key_ = makeKey(GetParam(), 1, 42);
    vol_ = tmp_.path() / "vol0";
    start_ = nvr::dayStartUs(kDay) + 3600 * kSec;
  }

  // 옛 생성자로 1초 세그먼트 segments 개를 쓰고 닫는다. 헤더 kdf 가 0x80 인지 여기서 단언한다.
  Legacy writeLegacy(uint64_t id, int64_t from_us, int segments) {
    Legacy f;
    auto aead = kcrypto::AeadContext(key_->suite, key_->dek.data());
    FileHeaderInfo h = header(id, from_us);
    h.cipher_suite = static_cast<uint16_t>(key_->suite);
#pragma warning(suppress : 4996)
    auto w = std::make_unique<BlockWriter>(pathOf(id), h, &aead);
    write(f, *w, id, from_us, segments);
    expectKdf(f.path, kLegacyKdf);
    return f;
  }
  // 같은 DEK 로 지금 형식(kdf 1) 파일을 쓴다.
  Legacy writeCurrent(uint64_t id, int64_t from_us, int segments) {
    Legacy f;
    auto w = BlockWriter::create(pathOf(id), header(id, from_us), key_);
    write(f, *w, id, from_us, segments);
    expectKdf(f.path, 1);
    return f;
  }
  static void expectKdf(const fs::path& p, uint8_t kdf) {
    const auto b = readBytes(p);
    ASSERT_GE(b.size(), kFileHeaderSize);
    EXPECT_EQ(std::string(b.begin(), b.begin() + 8), "NVRB0002");
    EXPECT_EQ(int{b[58]}, int{kdf});
  }
  fs::path pathOf(uint64_t id) const { return recFilePath(vol_, kCam, kDay, id); }
  static FileHeaderInfo header(uint64_t id, int64_t from_us) {
    FileHeaderInfo h;
    h.camera = *nvr::Uuid::parse(kCam);
    h.node = *nvr::Uuid::parse("11111111-2222-4333-8444-555555555555");
    h.file_id = id;
    h.key_id = 42;
    h.created_us = from_us;
    return h;
  }

  // 프레임을 모두 읽어 쓴 것과 바이트까지 같은지 본다(앞 n 개).
  void expectFrames(const Legacy& f, size_t n, ReadStatus last = ReadStatus::End) {
    auto r = BlockReader::open(f.path, resolverOf(key_));
    Record rec;
    size_t i = 0;
    ReadStatus st;
    while ((st = r->nextRecord(rec)) == ReadStatus::Ok) {
      if (rec.type != RecordType::Frame) continue;
      ASSERT_LT(i, f.frames.size());
      EXPECT_EQ(rec.ts_us, f.frames[i].ts_us) << i;
      ASSERT_EQ(rec.payload, f.frames[i].data) << i;
      ++i;
    }
    EXPECT_EQ(st, last);
    EXPECT_EQ(i, n);
  }

  FileRow rowOf(const Legacy& f, int64_t vol_id, const std::string& state) {
    FileRow r;
    r.id = static_cast<int64_t>(f.id);
    r.camera_id = kCam;
    r.volume_id = vol_id;
    r.path = nvr::test::utf8Path(f.path);
    r.key_id = 42;
    r.day = kDay;
    r.start_us = f.frames.front().ts_us;
    r.state = state;
    return r;
  }
  static SegmentRow segRow(const Legacy& f, const SegmentSummary& s) {
    SegmentRow r;
    r.camera_id = kCam;
    r.file_id = static_cast<int64_t>(f.id);
    r.seg_no = s.seg_no;
    r.start_us = s.start_us;
    r.end_us = s.end_us;
    r.offset = static_cast<int64_t>(s.offset);
    r.length = static_cast<int64_t>(s.length);
    r.frames = s.frames;
    r.kind = s.kind;
    r.keyframes = s.keyframes;
    return r;
  }
  // 색인된 세그먼트가 쓸 때의 것과 같다(뒤쪽 잘린 파일은 앞 n 개만).
  static void expectSegments(const std::vector<SegmentRow>& got, const Legacy& f, size_t n) {
    ASSERT_GE(got.size(), n);
    for (size_t i = 0; i < n; ++i) {
      SCOPED_TRACE("segment " + std::to_string(i));
      EXPECT_EQ(got[i].start_us, f.segs[i].start_us);
      EXPECT_EQ(got[i].end_us, f.segs[i].end_us);
      EXPECT_EQ(static_cast<uint64_t>(got[i].offset), f.segs[i].offset);
      EXPECT_EQ(static_cast<uint64_t>(got[i].length), f.segs[i].length);
      EXPECT_EQ(got[i].frames, f.segs[i].frames);
      EXPECT_EQ(got[i].keyframes, f.segs[i].keyframes);
    }
  }
  // 마지막 세그먼트의 15번째 프레임 중간에서 끊긴 파일(전원 차단)로 만든다. 돌려주는 값은 살아남은 프레임 수.
  static size_t cutMidLastSegment(const Legacy& f) {
    const size_t n = f.frames.size() - kFps + 15;
    fs::resize_file(f.path, f.locations[n].offset + 9);
    return n;
  }

  std::shared_ptr<const DataKey> key_;
  fs::path vol_;
  int64_t start_ = 0;

 private:
  void write(Legacy& f, BlockWriter& w, uint64_t id, int64_t from_us, int segments) {
    f.id = id;
    f.path = pathOf(id);
    std::mt19937 rng(static_cast<uint32_t>(id));
    for (int s = 0; s < segments; ++s) {
      const int64_t seg_us = from_us + s * kSec;
      w.beginSegment(SegmentInfo{seg_us, nvr::Codec::H264, 640, 360, kFps, kParams});
      for (int i = 0; i < kFps; ++i) {
        f.frames.push_back(makeFrame(rng, seg_us + i * kSec / kFps, i == 0));
        f.locations.push_back(w.writeFrame(f.frames.back()));
      }
      f.segs.push_back(w.endSegment());
    }
    const FileSummary sum = w.close(CloseReason::Stop);
    f.anchor.last_seq = sum.last_seq;
    f.anchor.file_end_tag = sum.file_end_tag;
  }
};

INSTANTIATE_TEST_SUITE_P(Suites, LegacyKdf, ::testing::Values(KC_SUITE_ARIA256_GCM, KC_SUITE_LEA256_GCM),
                         [](const auto& i) { return i.param == KC_SUITE_ARIA256_GCM ? "ARIA256" : "LEA256"; });

// 저장소에 넣어 둔 표본(옛 생성자가 쓴 파일, data/legacy-kdf/README.md): 쓰기 생성자를 지운 뒤에도 그대로 남아
// 읽기 갈래를 지킨다. 프레임은 같은 시드로 다시 만들어 바이트까지 대조한다(file_salt 는 파일마다 달라 파일 자체는 대조하지 않는다).
constexpr uint64_t kSampleId = 7;
constexpr int kSampleSegments = 2;

std::string sampleName(kc_suite s) { return s == KC_SUITE_ARIA256_GCM ? "aria256.nvb" : "lea256.nvb"; }

TEST_P(LegacyKdf, CommittedSampleIsReadVerifiedRecoveredAndIndexed) {
  const fs::path sample = fs::path(NVRSTORE_TEST_DATA) / "legacy-kdf" / sampleName(GetParam());
  ASSERT_TRUE(fs::is_regular_file(sample)) << nvr::test::utf8Path(sample);
  // 같은 입력(같은 id · 시드 · 시각)으로 다시 써서 기대값을 얻고(파일 키는 다르다) 볼륨 밖으로 옮긴 뒤 표본을 놓는다.
  const auto want = writeLegacy(kSampleId, start_, kSampleSegments);
  fs::rename(want.path, tmp_.path() / "want.nvb");
  fs::copy_file(sample, pathOf(kSampleId));
  expectKdf(pathOf(kSampleId), kLegacyKdf);
  const Legacy& f = want;

  expectFrames(f, want.frames.size());
  const VerifyReport v = verifyFile(f.path, resolverOf(key_), nullptr);
  EXPECT_EQ(v.verdict, Verdict::Ok) << (v.issues.empty() ? "" : v.issues.front());
  // 잘린 사본의 복구
  const fs::path cut = tmp_.path() / "cut.nvb";
  fs::copy_file(f.path, cut);
  fs::resize_file(cut, want.locations[45].offset + 9);
  const RecoveryResult rr = recoverFile(cut, resolverOf(key_));
  EXPECT_EQ(rr.auth_failed, 0u);
  ASSERT_EQ(rr.segments.size(), 2u);
  EXPECT_EQ(rr.segments[1].frames, 15u);
  // 재구축
  auto idx = RecIndex::open(tmp_.path() / "db" / "recindex.db");
  idx->ensureVolume(vol_, "record");
  const auto st = idx->rebuild(resolverOf(key_));
  EXPECT_EQ(st.indexed, 1);
  EXPECT_EQ(st.damaged, 0);
  expectSegments(idx->segmentsOfFile(static_cast<int64_t>(kSampleId)), want, kSampleSegments);
}

// 표본을 다시 만든다(평소에는 돌지 않는다): NVR_WRITE_LEGACY_SAMPLES=<폴더> 로
//   nvrstore_test --gtest_also_run_disabled_tests --gtest_filter=*DISABLED_WriteCommittedSample*
TEST_P(LegacyKdf, DISABLED_WriteCommittedSample) {
  const char* dir = std::getenv("NVR_WRITE_LEGACY_SAMPLES");
  ASSERT_TRUE(dir && *dir) << "NVR_WRITE_LEGACY_SAMPLES 에 쓸 폴더를 준다";
  const auto f = writeLegacy(kSampleId, start_, kSampleSegments);
  fs::create_directories(dir);
  fs::copy_file(f.path, fs::path(dir) / sampleName(GetParam()), fs::copy_options::overwrite_existing);
}

TEST_P(LegacyKdf, OpenReadsEveryFrameWithDek) {
  const auto f = writeLegacy(1, start_, 3);
  expectFrames(f, 90);
  auto r = BlockReader::open(f.path, resolverOf(key_));
  EXPECT_EQ(r->header().key_day, 20261001u);
  const auto fe = r->readFileEnd();
  ASSERT_TRUE(fe);
  EXPECT_EQ(fe->segments.size(), 3u);
  // 임의 접근(재생의 시작 위치)
  Record rec;
  ASSERT_EQ(r->readRecordAt(f.locations[60].offset, rec), ReadStatus::Ok);
  EXPECT_EQ(rec.payload, f.frames[60].data);
  // 다른 DEK · 파기된 DEK 는 새 형식과 같은 오류다.
  EXPECT_THROW(BlockReader::open(f.path, resolverOf(makeKey(GetParam(), 2, 42))), HeaderAuthFailed);
  EXPECT_THROW(BlockReader::open(f.path, resolverOf(makeKey(GetParam(), 1, 43))), KeyMissing);
}

// 이미 저장된 파일의 유도식을 시험이 따로 계산해 고정한다 — 쓰기와 읽기를 함께 바꿔도(둘이 같은 함수를 쓴다) 잡는다.
// KDK = AEAD(DEK, "NVR-COMPAT/2", aad "nvr-rec-file/2/legacy-kdk", 0×32) 의 암호문, 파일 키 = KBKDF(KDK, …).
TEST_P(LegacyKdf, DerivationMatchesReleasedFiles) {
  const auto f = writeLegacy(1, start_, 1);
  const auto bytes = readBytes(f.path);
  const std::vector<uint8_t> h(bytes.begin(), bytes.begin() + kFileHeaderSize);

  const uint8_t nonce[12] = {'N', 'V', 'R', '-', 'C', 'O', 'M', 'P', 'A', 'T', '/', '2'};
  const std::string aad = "nvr-rec-file/2/legacy-kdk";
  const uint8_t zero[32] = {};
  uint8_t tag[16];
  DataKey kdk;
  kdk.suite = GetParam();
  kdk.dek = kcrypto::SecretBytes(32);
  kcrypto::AeadContext dek(GetParam(), key_->dek.data());
  ASSERT_EQ(dek.seal(nonce, reinterpret_cast<const uint8_t*>(aad.data()), aad.size(), zero, sizeof zero, kdk.dek.data(), tag),
            KC_OK);
  auto fk = specFileKey(h, kdk);
  const auto hn = specNonce(2, 0);
  ASSERT_EQ(fk.seal(hn.data(), h.data(), kHeaderTagOffset, nullptr, 0, nullptr, tag), KC_OK);
  EXPECT_TRUE(std::equal(tag, tag + 16, h.begin() + kHeaderTagOffset));
  const uint8_t* rec = bytes.data() + f.locations[0].offset;
  const size_t n = f.frames[0].data.size();
  std::vector<uint8_t> out(n);
  const auto n0 = specNonce(0, 1);
  EXPECT_EQ(fk.open(n0.data(), rec, kRecordHeaderSize, rec + kRecordHeaderSize, n, out.data(), rec + kRecordHeaderSize + n),
            KC_OK);
  EXPECT_EQ(out, f.frames[0].data);
}

TEST_P(LegacyKdf, VerifyFileIsOkAndDetectsTampering) {
  const auto f = writeLegacy(1, start_, 3);
  const VerifyReport v = verifyFile(f.path, resolverOf(key_), nullptr);
  EXPECT_EQ(v.verdict, Verdict::Ok) << (v.issues.empty() ? "" : v.issues.front());
  EXPECT_TRUE(v.header_ok);
  EXPECT_TRUE(v.file_end_ok);
  EXPECT_EQ(v.records, 90u + 2 * 3 + 1);
  EXPECT_EQ(verifyFile(f.path, resolverOf(key_), &f.anchor).verdict, Verdict::Ok);

  xorByte(f.path, f.locations[40].offset + kRecordHeaderSize + 3, 0x01);
  const VerifyReport bad = verifyFile(f.path, resolverOf(key_), nullptr);
  EXPECT_EQ(bad.verdict, Verdict::Tampered);
  EXPECT_EQ(bad.auth_failed, 1u);
}

TEST_P(LegacyKdf, RecoverClosesTruncatedFileAndKeepsEveryFrame) {
  const auto f = writeLegacy(1, start_, 3);
  const size_t kept = cutMidLastSegment(f);
  const RecoveryResult rr = recoverFile(f.path, resolverOf(key_));
  EXPECT_FALSE(rr.closed);
  EXPECT_TRUE(rr.truncated);
  EXPECT_EQ(rr.auth_failed, 0u);
  EXPECT_EQ(rr.seq_gaps, 0u);
  ASSERT_EQ(rr.segments.size(), 3u);
  EXPECT_EQ(rr.segments[2].frames, 15u);
  EXPECT_EQ(rr.valid_end, fs::file_size(f.path));
  expectKdf(f.path, kLegacyKdf);  // 헤더는 그대로다
  expectFrames(f, kept);
  EXPECT_EQ(verifyFile(f.path, resolverOf(key_), nullptr).verdict, Verdict::Recovered);

  const auto after = readBytes(f.path);
  EXPECT_TRUE(recoverFile(f.path, resolverOf(key_)).closed);  // 다시 돌려도 바뀌지 않는다
  EXPECT_EQ(readBytes(f.path), after);
}

// recindex.db 를 잃어도 0x80 파일과 같은 DEK 의 kdf 1 파일이 한 날에 섞인 볼륨을 다시 색인한다.
TEST_P(LegacyKdf, RebuildIndexesLegacyAndCurrentFilesOfTheSameDay) {
  const auto a = writeLegacy(1, start_, 3);
  const auto b = writeCurrent(2, start_ + 3 * kSec, 2);
  const auto c = writeLegacy(3, start_ + 600 * kSec, 2);
  auto idx = RecIndex::open(tmp_.path() / "db" / "recindex.db");
  idx->ensureVolume(vol_, "record");
  const auto st = idx->rebuild(resolverOf(key_));
  EXPECT_EQ(st.indexed, 3);
  EXPECT_EQ(st.damaged, 0);
  EXPECT_EQ(st.key_missing, 0);
  for (const auto* f : {&a, &b, &c}) {
    SCOPED_TRACE("file " + std::to_string(f->id));
    const auto row = idx->fileById(static_cast<int64_t>(f->id));
    ASSERT_TRUE(row);
    EXPECT_EQ(row->state, "closed");
    EXPECT_EQ(row->key_id, 42);
    EXPECT_EQ(row->day, kDay);
    EXPECT_EQ(row->size, static_cast<int64_t>(fs::file_size(f->path)));
    const auto segs = idx->segmentsOfFile(static_cast<int64_t>(f->id));
    EXPECT_EQ(segs.size(), f->segs.size());
    expectSegments(segs, *f, f->segs.size());
    expectFrames(*f, f->frames.size());
  }
  EXPECT_EQ(idx->spans(kCam, 0, 0, INT64_MAX).size(), 2u);  // a+b 는 형식이 달라도 이어진 녹화다
}

// 시작 때 맞추기: 닫힌 고아 · 잘린 고아 · 첫 세그먼트만 색인된 채 꺼진 open 행이 모두 0x80 이어도 되살아난다.
TEST_P(LegacyKdf, ReconcileIndexesOrphansAndRecoversOpenRow) {
  auto idx = RecIndex::open(tmp_.path() / "db" / "recindex.db");
  const int64_t vol = idx->ensureVolume(vol_, "record");
  const auto orphan = writeLegacy(1, start_, 2);
  const auto cut_orphan = writeLegacy(2, start_ + 100 * kSec, 3);
  const size_t kept2 = cutMidLastSegment(cut_orphan);
  const auto open = writeLegacy(3, start_ + 200 * kSec, 3);
  const size_t kept3 = cutMidLastSegment(open);
  idx->createFile(rowOf(open, vol, "open"));
  idx->addSegment(segRow(open, open.segs[0]));

  const auto st = idx->reconcile(resolverOf(key_));
  EXPECT_EQ(st.indexed, 2);
  EXPECT_EQ(st.recovered, 2);
  EXPECT_EQ(st.damaged, 0);
  EXPECT_EQ(st.key_missing, 0);
  EXPECT_EQ(st.missing_rows, 0);

  const std::map<int64_t, std::string> want = {{1, "closed"}, {2, "recovered"}, {3, "recovered"}};
  for (const auto& [id, state] : want) {
    const auto row = idx->fileById(id);
    ASSERT_TRUE(row) << id;
    EXPECT_EQ(row->state, state) << id;
  }
  expectSegments(idx->segmentsOfFile(1), orphan, 2);
  for (const auto* f : {&cut_orphan, &open}) {
    SCOPED_TRACE("file " + std::to_string(f->id));
    const auto segs = idx->segmentsOfFile(static_cast<int64_t>(f->id));
    ASSERT_EQ(segs.size(), 3u);
    expectSegments(segs, *f, 2);
    EXPECT_EQ(segs[2].frames, 15u);
  }
  expectFrames(orphan, 60);
  expectFrames(cut_orphan, kept2);
  expectFrames(open, kept3);
  const auto again = idx->reconcile(resolverOf(key_));
  EXPECT_EQ(again.indexed + again.recovered + again.damaged + again.missing_rows, 0);
}

}  // namespace
}  // namespace nvr::store::test
