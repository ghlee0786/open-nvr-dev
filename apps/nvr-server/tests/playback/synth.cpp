#include "playback/synth.h"

#include <vector>

#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "nvrstore/block.h"
#include "nvrstore/file_id_allocator.h"

namespace nvr::test {

namespace store = nvr::store;

namespace {

const std::vector<uint8_t> kParams = {0, 0, 0, 1, 0x67, 0x42, 0x00, 0x1e, 0xab, 0, 0, 0, 1, 0x68, 0xce, 0x38, 0x80};

// key 면 SPS · PPS · IDR(5), 아니면 non-IDR(1) 슬라이스. 본문은 0 이 없는 바이트라 가짜 시작 코드가 생기지 않는다.
nvr::Frame makeFrame(int64_t ts, bool key, int64_t i) {
  nvr::Frame f;
  f.ts_us = ts;
  f.key = key;
  f.codec = nvr::Codec::H264;
  if (key) f.data = kParams;
  const uint8_t head[] = {0, 0, 0, 1, static_cast<uint8_t>(key ? 0x65 : 0x41)};
  f.data.insert(f.data.end(), head, head + sizeof head);
  f.data.resize(f.data.size() + (key ? 1500 : 300), static_cast<uint8_t>(1 + i % 250));
  return f;
}

std::string utf8(const std::filesystem::path& p) {
  auto u = p.u8string();
  return std::string(u.begin(), u.end());
}

}  // namespace

SynthStore::SynthStore(const std::filesystem::path& dir) : volume_(dir / "vol0") {
  std::filesystem::create_directories(volume_);
  index_ = store::RecIndex::open(dir / "recindex.db");
  volume_id_ = index_->ensureVolume(volume_, "record");
  store_ = store::KeyStore::openOrCreate(dir / "kek.bin", "synth-pass", 1000);
  keys_ = std::make_unique<store::KeyRing>(*index_, *store_);
}

SynthRecording SynthStore::write(const std::string& camera_id, int64_t start_us, int seconds,
                                 std::optional<int> gap_at_s, int gap_len_s) {
  const std::string day = nvr::dayOf(start_us);
  auto key = keys_->getOrCreate(camera_id, day, 1);

  const int64_t file_id = static_cast<int64_t>(store::FileIdAllocator(*index_).next());
  const auto path = store::recFilePath(volume_, camera_id, day, static_cast<uint64_t>(file_id));
  std::filesystem::create_directories(path.parent_path());
  store::FileRow row;
  row.id = file_id;
  row.camera_id = camera_id;
  row.volume_id = volume_id_;
  row.path = utf8(path);
  row.key_id = key.key_id;
  row.day = day;
  row.start_us = start_us;
  index_->createFile(row);

  store::FileHeaderInfo hdr;
  hdr.camera = *nvr::Uuid::parse(camera_id);
  hdr.file_id = static_cast<uint64_t>(file_id);
  hdr.key_id = static_cast<uint64_t>(key.key_id);
  hdr.created_us = start_us;
  hdr.node = *nvr::Uuid::parse("11111111-2222-4333-8444-555555555555");
  hdr.cipher_suite = key.suite;
  store::BlockWriter writer(path, hdr, key.aead.get());

  SynthRecording out;
  out.camera = camera_id;
  out.start_us = start_us;
  const int64_t total = int64_t{seconds} * 30, seg_frames = 4 * 30;
  int64_t in_seg = 0;
  auto close = [&] {
    if (!writer.inSegment()) return;
    const auto s = writer.endSegment();
    store::SegmentRow r;
    r.camera_id = camera_id;
    r.file_id = file_id;
    r.seg_no = s.seg_no;
    r.start_us = s.start_us;
    r.end_us = s.end_us;
    r.offset = static_cast<int64_t>(s.offset);
    r.length = static_cast<int64_t>(s.length);
    r.frames = s.frames;
    r.keyframes = s.keyframes;
    index_->addSegment(r);
    in_seg = 0;
  };
  for (int64_t i = 0; i < total; ++i) {
    const int64_t ts = frameTs(start_us, i);
    if (gap_at_s && i >= int64_t{*gap_at_s} * 30 && i < int64_t{*gap_at_s + gap_len_s} * 30) {
      if (writer.inSegment()) out.gap_from_us = frameTs(start_us, i - 1);
      close();
      out.gap_to_us = frameTs(start_us, int64_t{*gap_at_s + gap_len_s} * 30);
      continue;
    }
    if (in_seg == seg_frames) close();
    if (!writer.inSegment()) writer.beginSegment({ts, nvr::Codec::H264, 640, 360, 30, kParams});
    writer.writeFrame(makeFrame(ts, i % 30 == 0, i));
    ++in_seg;
    out.end_us = ts;
  }
  close();
  index_->updateFile(file_id, out.end_us, static_cast<int64_t>(writer.size()), "closed");
  writer.close();
  return out;
}

}  // namespace nvr::test
