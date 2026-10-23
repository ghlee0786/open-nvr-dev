// 키 계층: KeyStore(kek.bin) · KeyRing(카메라 × 날짜 DEK) · recFilePath(PRD R1.5 · R2.1).
#include <fstream>
#include <iterator>

#include <nlohmann/json.hpp>

#include "nvrcore/encoding.h"
#include "nvrstore/keys.h"
#include "test_util.h"

namespace nvr::store::test {
namespace {

constexpr uint32_t kIter = 1000;  // 시험은 PBKDF2 반복 수를 작게
const std::string kCam = "0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10";

std::vector<uint8_t> bytes(std::string_view s) { return {s.begin(), s.end()}; }

TEST_F(StoreTest, KeyStoreCreateReopenAndRejectWrongPassphrase) {
  const auto kek = tmp_.path() / "keys" / "kek.bin";
  std::string id;
  std::vector<uint8_t> sealed;
  {
    auto ks = KeyStore::openOrCreate(kek, "correct horse", kIter);
    id = ks->kekId();
    EXPECT_EQ(id.size(), 16u);
    sealed = ks->wrap("nvr-cred|" + kCam, bytes("camera-password"));
    EXPECT_EQ(sealed.size(), 12 + 15 + 16u);
  }
  ASSERT_TRUE(std::filesystem::exists(kek));
  {
    std::ifstream in(kek, std::ios::binary);
    const auto j = nlohmann::json::parse(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    EXPECT_EQ(j["v"], 1);
    EXPECT_EQ(j["kdf"], "pbkdf2-sha256");
    EXPECT_EQ(j["iter"], kIter);
    EXPECT_EQ(nvr::base64Decode(j["salt"].get<std::string>())->size(), 16u);
    EXPECT_EQ(nvr::base64Decode(j["nonce"].get<std::string>())->size(), 12u);
    EXPECT_EQ(nvr::base64Decode(j["wrapped"].get<std::string>())->size(), 48u);
    EXPECT_EQ(j["kek_id"], id);
  }

  // 다시 열면 같은 KEK(반복 수는 파일 값을 쓴다)
  auto ks = KeyStore::openOrCreate(kek, "correct horse", 999999);
  EXPECT_EQ(ks->kekId(), id);
  EXPECT_EQ(ks->unwrap("nvr-cred|" + kCam, sealed), bytes("camera-password"));
  EXPECT_FALSE(ks->unwrap("nvr-cred|other", sealed));
  sealed[20] ^= 1;
  EXPECT_FALSE(ks->unwrap("nvr-cred|" + kCam, sealed));
  EXPECT_FALSE(ks->unwrap("x", std::vector<uint8_t>(10)));

  EXPECT_THROW(KeyStore::openOrCreate(kek, "wrong horse", kIter), std::runtime_error);
}

TEST_F(StoreTest, KeyRingGivesSameDayKeyAndShreds) {
  auto idx = RecIndex::open(tmp_.path() / "recindex.db");
  auto ks = KeyStore::openOrCreate(tmp_.path() / "kek.bin", "pass", kIter);
  KeyRing ring(*idx, *ks);

  const auto a = ring.getOrCreate(kCam, "20261005", KC_SUITE_ARIA256_GCM);
  const auto b = ring.getOrCreate(kCam, "20261005", KC_SUITE_LEA256_GCM);  // 이미 있으면 그 suite 그대로
  EXPECT_EQ(a.key_id, b.key_id);
  EXPECT_EQ(b.suite, KC_SUITE_ARIA256_GCM);
  EXPECT_EQ(a.aead.get(), b.aead.get());
  const auto c = ring.getOrCreate(kCam, "20261006", KC_SUITE_LEA256_GCM);
  EXPECT_NE(c.key_id, a.key_id);
  EXPECT_EQ(c.suite, KC_SUITE_LEA256_GCM);
  EXPECT_EQ(c.aead->suite(), KC_SUITE_LEA256_GCM);
  EXPECT_THROW(ring.getOrCreate(kCam, "20261007", 7), std::invalid_argument);

  auto row = idx->keyFor(kCam, "20261005");
  ASSERT_TRUE(row);
  EXPECT_EQ(row->kek_id, ks->kekId());
  EXPECT_EQ(row->wrapped.size(), 12 + 32 + 16u);
  // DEK 는 "nvr-dek|cam|day" AAD 로 감싸져 있다
  EXPECT_TRUE(ks->unwrap("nvr-dek|" + kCam + "|20261005", row->wrapped));
  EXPECT_FALSE(ks->unwrap("nvr-dek|" + kCam + "|20261006", row->wrapped));

  // 새 KeyRing(캐시 없음)도 DB 에서 같은 키를 푼다: 한쪽에서 봉인한 것을 다른 쪽에서 연다.
  KeyRing fresh(*idx, *ks);
  auto again = fresh.byId(a.key_id);
  ASSERT_TRUE(again);
  EXPECT_EQ(again->suite, KC_SUITE_ARIA256_GCM);
  uint8_t nonce[12] = {}, tag[16];
  const auto msg = bytes("frame-bytes");
  std::vector<uint8_t> ct(msg.size()), pt(msg.size());
  ASSERT_EQ(a.aead->seal(nonce, nullptr, 0, msg.data(), msg.size(), ct.data(), tag), KC_OK);
  ASSERT_EQ(again->aead->open(nonce, nullptr, 0, ct.data(), ct.size(), pt.data(), tag), KC_OK);
  EXPECT_EQ(pt, msg);
  EXPECT_EQ(fresh.getOrCreate(kCam, "20261005", KC_SUITE_ARIA256_GCM).key_id, a.key_id);

  ring.shred(kCam, "20261005");
  EXPECT_FALSE(ring.byId(a.key_id));
  EXPECT_FALSE(idx->keyFor(kCam, "20261005"));
  EXPECT_TRUE(ring.byId(c.key_id));
  // 다음 getOrCreate 는 새 키를 만든다
  EXPECT_NE(ring.getOrCreate(kCam, "20261005", KC_SUITE_ARIA256_GCM).key_id, a.key_id);
}

TEST_F(StoreTest, BlockFileWithKeyRingDek) {
  auto idx = RecIndex::open(tmp_.path() / "recindex.db");
  auto ks = KeyStore::openOrCreate(tmp_.path() / "kek.bin", "pass", kIter);
  KeyRing ring(*idx, *ks);
  const auto dk = ring.getOrCreate(kCam, "20261005", KC_SUITE_LEA256_GCM);

  const auto path = recFilePath(tmp_.path() / "vol", kCam, "20261005", 0x2a);
  EXPECT_EQ(path, tmp_.path() / "vol" / "rec" / kCam / "20261005" / "000000000000002a.nvb");
  FileHeaderInfo h;
  h.camera = *nvr::Uuid::parse(kCam);
  h.file_id = 0x2a;
  h.key_id = static_cast<uint64_t>(dk.key_id);
  {
    BlockWriter w(path, h, dk.aead.get());
    w.beginSegment(SegmentInfo{1, nvr::Codec::H264, 640, 360, 15, kParams});
    std::mt19937 rng(1);
    w.writeFrame(makeFrame(rng, 2, true));
    w.endSegment();
  }
  // 재생 쪽 흐름: 헤더에서 key_id → byId → 읽기
  KeyRing other(*idx, *ks);
  auto peek = BlockReader::peekHeader(path);
  ASSERT_TRUE(peek);
  auto key = other.byId(static_cast<int64_t>(peek->key_id));
  ASSERT_TRUE(key);
  BlockReader r(path, key->aead.get());
  EXPECT_TRUE(r.headerMacOk());
  EXPECT_EQ(r.header().cipher_suite, KC_SUITE_LEA256_GCM);
  Record rec;
  EXPECT_EQ(r.nextRecord(rec), ReadStatus::Ok);
  EXPECT_EQ(r.nextRecord(rec), ReadStatus::Ok);
  EXPECT_EQ(rec.type, RecordType::Frame);
  EXPECT_EQ(r.nextRecord(rec), ReadStatus::Ok);
  EXPECT_EQ(r.nextRecord(rec), ReadStatus::Eof);
}

}  // namespace
}  // namespace nvr::store::test
