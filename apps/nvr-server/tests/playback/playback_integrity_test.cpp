// 재생 경로의 키 경계 · 무결성: 클라이언트로 나가는 바이트에 키 자료가 없고, 헤더가 변조된 파일은 열지 않는다.
#include <gtest/gtest.h>
#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "nvrcore/media_protocol.h"
#include "nvrcore/time.h"
#include "nvrstore/block.h"
#include "nvrstore/event_index.h"
#include "playback/playback_session.h"
#include "playback/synth.h"
#include "support/test_support.h"

using namespace nvr::server;
namespace media = nvr::media;
namespace store = nvr::store;
using nvr::test::kSec;

namespace {

constexpr uint32_t kSid = 9;
const std::string kCam = "0b6f1c9e-4c1a-4a7e-9a55-1f7d9e3c2b10";

std::filesystem::path pathOf(const std::string& s) {
  return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

std::vector<uint8_t> readBytes(const std::filesystem::path& p, size_t n) {
  std::ifstream f(p, std::ios::binary);
  std::vector<uint8_t> b(n);
  f.read(reinterpret_cast<char*>(b.data()), static_cast<std::streamsize>(n));
  return b;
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

// 파일 형식이 정한 KBKDF context 로 시험 쪽에서 파일 키 바이트를 따로 만든다(구현 밖에서 얻을 길이 없으므로).
std::vector<uint8_t> specFileKey(const std::vector<uint8_t>& h, std::span<const uint8_t> dek) {
  std::vector<uint8_t> c = {'N', 'V', 'R', 'B'};
  auto take = [&](size_t at, size_t n) { c.insert(c.end(), h.begin() + at, h.begin() + at + n); };
  take(8, 2);     // u16 version
  take(16, 16);   // camera_uuid
  take(32, 8);    // u64 file_id
  take(56, 1);    // u8 stream
  take(57, 1);    // u8 kind
  take(60, 4);    // u32 key_day
  take(112, 16);  // ref_uuid
  take(80, 32);   // file_salt
  const std::string label = "nvr-rec-file/2";
  std::vector<uint8_t> out(32);
  EXPECT_EQ(kc_kbkdf_hmac_sha256(dek.data(), dek.size(), reinterpret_cast<const uint8_t*>(label.data()), label.size(),
                                 c.data(), c.size(), out.data(), out.size()),
            KC_OK);
  return out;
}

// 세션이 내보낸 메시지 바이트를 그대로 모은다.
struct Wire {
  std::mutex mu;
  std::vector<std::vector<uint8_t>> msgs;

  playback::PlaybackSession::Emit emit() {
    return [this](std::vector<uint8_t> b) {
      std::lock_guard lk(mu);
      msgs.push_back(std::move(b));
    };
  }
  std::vector<media::Message> decoded() {
    std::lock_guard lk(mu);
    std::vector<media::Message> out;
    for (const auto& b : msgs) {
      media::Decoder d;
      d.feed(b.data(), b.size());
      if (auto m = d.next()) out.push_back(std::move(*m));
    }
    return out;
  }
  bool parentEos() {
    for (const auto& m : decoded())
      if (m.header.type == media::MsgType::Eos && m.header.stream_id == kSid) return true;
    return false;
  }
};

class PlaybackIntegrityTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_EQ(kc_init(), KC_OK);
    synth_ = std::make_unique<nvr::test::SynthStore>(dir_.path());
  }

  // 4배속으로 끝(EOS)까지 재생한다.
  void playToEnd(int64_t from_us) {
    playback::PlaybackSession::Options o;
    o.stream_id = kSid;
    o.cameras = {kCam};
    o.start_us = from_us;
    o.speed = 4.0;
    playback::PlaybackSession s(synth_->index(), synth_->keys(), o, wire_.emit());
    s.start();
    ASSERT_TRUE(nvr::test::waitUntil([&] { return wire_.parentEos(); }, std::chrono::seconds(60)));
  }

  std::vector<nvr::dto::Event> integrityEvents() {
    store::EventIndex::Query q;
    q.types = {"recording.integrity"};
    return synth_->index().events().search(q).first;
  }

  store::FileRow fileAt(int64_t ts) {
    auto seg = synth_->index().segmentAtOrBefore(kCam, 0, ts);
    EXPECT_TRUE(seg);
    return *synth_->index().fileById(seg->file_id);
  }

  nvr::test::TempDir dir_;
  const int64_t start_ = nvr::dayStartUs("20261020") + 10 * 3600 * kSec;
  std::unique_ptr<nvr::test::SynthStore> synth_;
  Wire wire_;
};

}  // namespace

// STREAM_INFO · FRAME 등 클라이언트로 나가는 모든 바이트에 DEK · 파일 키 · 감싼 키(DEK · KEK)가 없다.
TEST_F(PlaybackIntegrityTest, NoKeyMaterialOnWire) {
  synth_->write(kCam, start_, 12);
  const auto file = fileAt(start_);
  const auto dk = synth_->keys().byId(file.key_id);
  ASSERT_TRUE(dk);
  const std::vector<uint8_t> dek(dk->dek.data(), dk->dek.data() + dk->dek.size());
  ASSERT_EQ(dek.size(), 32u);

  std::vector<std::vector<uint8_t>> secrets = {dek, specFileKey(readBytes(pathOf(file.path), store::kFileHeaderSize), dk->dek.span())};
  for (auto& w : synth_->wrappedKeys()) secrets.push_back(std::move(w));
  ASSERT_GE(secrets.size(), 4u);  // DEK · 파일 키 · 감싼 DEK · 감싼 KEK

  playToEnd(start_);

  size_t infos = 0, frames = 0;
  for (const auto& m : wire_.decoded()) {
    infos += m.header.type == media::MsgType::StreamInfo;
    frames += m.header.type == media::MsgType::Frame;
  }
  EXPECT_GT(infos, 0u);
  EXPECT_GT(frames, 300u);

  std::vector<uint8_t> all;
  for (const auto& b : wire_.msgs) all.insert(all.end(), b.begin(), b.end());
  // 키의 어느 16바이트 조각도 나가지 않는다(8바이트 간격으로 자른 창).
  for (size_t k = 0; k < secrets.size(); ++k) {
    const auto& s = secrets[k];
    ASSERT_GE(s.size(), 16u);
    for (size_t at = 0; at + 16 <= s.size(); at += 8)
      EXPECT_EQ(std::search(all.begin(), all.end(), s.begin() + at, s.begin() + at + 16), all.end())
          << "비밀 " << k << " 의 " << at << " 바이트 조각이 메시지에 있다";
  }
}

// 헤더 태그가 틀린 파일은 열지 않고 다음 파일로 넘어가며 recording.integrity 를 파일마다 한 번 남긴다.
TEST_F(PlaybackIntegrityTest, TamperedHeaderFileSkippedWithEvent) {
  synth_->write(kCam, start_, 12);
  synth_->write(kCam, start_ + 20 * kSec, 12);
  const auto bad = fileAt(start_);
  xorByte(pathOf(bad.path), 48, 0x01);  // created_us 한 비트 — 형식 · key_id 는 맞고 태그만 틀린다

  playToEnd(start_);

  for (const auto& m : wire_.decoded()) {
    if (m.header.type != media::MsgType::Frame) continue;
    const auto meta = media::decodeFrame(m.header, m.payload)->first;
    EXPECT_GE(meta.ts_us, start_ + 20 * kSec) << "변조된 파일의 프레임이 나갔다";
  }
  EXPECT_FALSE(wire_.decoded().empty());

  const auto evs = integrityEvents();
  ASSERT_EQ(evs.size(), 1u);  // 세그먼트가 3개라도 한 번
  EXPECT_EQ(evs[0].camera_id, kCam);
  EXPECT_EQ(evs[0].severity, 3);
  EXPECT_EQ(evs[0].data.value("file_id", int64_t{0}), bad.id);
  EXPECT_EQ(evs[0].data.value("reason", ""), "header_auth_failed");
}

// 레코드 하나가 변조되면 그 레코드만 건너뛰고 재생은 이어지며 이벤트를 남긴다.
TEST_F(PlaybackIntegrityTest, TamperedRecordSkippedWithEvent) {
  synth_->write(kCam, start_, 12);
  auto seg = synth_->index().segmentAtOrBefore(kCam, 0, start_ + 5 * kSec);
  ASSERT_TRUE(seg);
  ASSERT_FALSE(seg->keyframes.empty());
  const auto file = *synth_->index().fileById(seg->file_id);
  const int64_t bad_ts = seg->keyframes[0].first;
  xorByte(pathOf(file.path), seg->keyframes[0].second + store::kRecordHeaderSize + 10, 0x01);

  playToEnd(start_);

  size_t frames = 0;
  for (const auto& m : wire_.decoded()) {
    if (m.header.type != media::MsgType::Frame) continue;
    ++frames;
    EXPECT_NE(media::decodeFrame(m.header, m.payload)->first.ts_us, bad_ts);
  }
  EXPECT_GT(frames, 300u);

  const auto evs = integrityEvents();
  ASSERT_EQ(evs.size(), 1u);
  EXPECT_EQ(evs[0].data.value("reason", ""), "record_auth_failed");
  EXPECT_EQ(evs[0].data.value("file_id", int64_t{0}), file.id);
}

// 이미 배포된 판이 쓴 녹화(헤더 kdf 0x80)와 같은 DEK 의 새 형식(kdf 1) 파일이 한 날에 섞여 있어도 끝까지 이어서 재생한다.
TEST_F(PlaybackIntegrityTest, PlaysLegacyKdfFileThenCurrentFileOfTheSameDay) {
  synth_->useLegacyWriter(true);
  synth_->write(kCam, start_, 12);
  synth_->useLegacyWriter(false);
  synth_->write(kCam, start_ + 12 * kSec, 12);
  const auto legacy = fileAt(start_), current = fileAt(start_ + 13 * kSec);
  ASSERT_NE(legacy.id, current.id);
  ASSERT_EQ(legacy.key_id, current.key_id);
  ASSERT_EQ(int{readBytes(pathOf(legacy.path), store::kFileHeaderSize)[58]}, 0x80);
  ASSERT_EQ(int{readBytes(pathOf(current.path), store::kFileHeaderSize)[58]}, 1);

  playToEnd(start_);

  std::set<int64_t> got;
  for (const auto& m : wire_.decoded())
    if (m.header.type == media::MsgType::Frame) got.insert(media::decodeFrame(m.header, m.payload)->first.ts_us);
  ASSERT_EQ(got.size(), 24u * 30);
  EXPECT_EQ(*got.begin(), start_);
  EXPECT_EQ(*got.rbegin(), nvr::test::frameTs(start_ + 12 * kSec, 12 * 30 - 1));
  EXPECT_TRUE(integrityEvents().empty());
}
