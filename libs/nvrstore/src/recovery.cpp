#include "nvrstore/recovery.h"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>

#include "block_internal.h"

namespace nvr::store {

RecoveryResult recoverFile(const std::filesystem::path& path, kcrypto::AeadContext* aead, uint64_t from_offset,
                           bool truncate) {
  RecoveryResult r;
  uint64_t valid_end = std::max<uint64_t>(from_offset, kFileHeaderSize);
  std::optional<SegmentSummary> open;
  nvr::Codec open_codec = nvr::Codec::Unknown;
  uint32_t next_seq = 0;
  FileHeaderInfo header;
  {
    BlockReader reader(path, aead);
    // 키가 틀리면 모든 레코드가 AuthFailed 가 되어 파일 전체를 잘라 내게 되므로 먼저 막는다.
    if (!reader.headerMacOk()) throw std::runtime_error("nvrstore: header_mac 이 맞지 않아 복구하지 않는다");
    header = reader.header();
    reader.seek(valid_end);
    Record rec;
    for (;;) {
      const ReadStatus st = reader.nextRecord(rec);
      // 잘라 낼 레코드의 seq 도 이미 디스크에 쓰인 논스이므로 다시 쓰지 않게 건너뛴다.
      if (st == ReadStatus::Ok || st == ReadStatus::AuthFailed || st == ReadStatus::Truncated)
        next_seq = std::max(next_seq, rec.seq + 1);
      if (st == ReadStatus::AuthFailed) {
        // 가운데의 손상 레코드는 길이를 믿고 건너뛴다. 끝에 남으면 valid_end 밖이라 잘린다.
        ++r.auth_failed;
        continue;
      }
      if (st != ReadStatus::Ok) break;
      valid_end = rec.offset + rec.length;
      switch (rec.type) {
        case RecordType::SegBegin:
          // SEG_END 가 손상돼 못 읽은 세그먼트는 다음 SEG_BEGIN 앞에서 닫는다.
          if (open) {
            open->length = rec.offset - open->offset;
            r.segments.push_back(std::move(*open));
          }
          open = SegmentSummary{};
          open->seg_no = rec.seg_no;
          open->start_us = open->end_us = rec.ts_us;
          open->offset = rec.offset;
          open_codec = rec.codec;
          break;
        case RecordType::Frame:
          if (!open) break;
          ++open->frames;
          open->bytes += rec.payload.size();
          open->end_us = std::max(open->end_us, rec.ts_us);
          if (rec.flags & kFlagKey) open->keyframes.emplace_back(rec.ts_us, rec.offset);
          break;
        case RecordType::SegEnd:
          if (!open) break;
          open->length = valid_end - open->offset;
          r.segments.push_back(std::move(*open));
          open.reset();
          break;
      }
    }
  }

  r.truncated = std::filesystem::file_size(path) > valid_end;
  if (truncate && r.truncated) std::filesystem::resize_file(path, valid_end);
  if (open) {
    if (truncate) {
      std::vector<uint8_t> buf;
      const std::string js = detail::segEndJson(*open);
      detail::appendRecord(buf, header.cipher_suite != 0 ? aead : nullptr, header.file_id, next_seq, open->seg_no,
                           RecordType::SegEnd, 0, open_codec, nvr::Track::Video, open->end_us,
                           reinterpret_cast<const uint8_t*>(js.data()), js.size());
      std::FILE* f = detail::openFile(path, "ab");
      if (f == nullptr) throw std::runtime_error("nvrstore: 복구할 파일을 쓰기로 열 수 없다");
      const bool ok = detail::writeAll(f, buf.data(), buf.size()) && detail::syncFile(f);
      std::fclose(f);
      if (!ok) throw std::runtime_error("nvrstore: SEG_END 덧붙이기 실패");
      valid_end += buf.size();
    }
    open->length = valid_end - open->offset;
    r.segments.push_back(std::move(*open));
  }
  r.valid_end = valid_end;
  return r;
}

}  // namespace nvr::store
