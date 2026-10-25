#include "nvrstore/recovery.h"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>

#include "block_internal.h"

#ifdef _WIN32
#define NVR_FSEEK _fseeki64
#else
#define NVR_FSEEK fseeko
#endif

namespace nvr::store {

namespace {

RecoveryResult recoverWith(std::unique_ptr<BlockReader> reader, const std::filesystem::path& path,
                           uint64_t from_offset, bool truncate) {
  const FileHeaderInfo header = reader->header();
  RecoveryResult r;
  std::vector<SegmentSummary> segs;  // 파일의 모든 세그먼트(FILE_END 표)
  std::optional<SegmentSummary> open;
  nvr::Codec open_codec = nvr::Codec::Unknown;
  uint64_t valid_end = kFileHeaderSize;
  std::optional<uint32_t> last_seq;
  uint32_t expect_seq = 0;
  Record rec;
  reader->seek(kFileHeaderSize);
  for (;;) {
    const ReadStatus st = reader->nextRecord(rec);
    if (st == ReadStatus::AuthFailed || st == ReadStatus::Downgrade) {
      // 가운데의 손상 레코드는 길이를 믿고 건너뛴다. 끝에 남으면 valid_end 밖이라 잘린다.
      ++r.auth_failed;
      continue;
    }
    // BadTail(FILE_END 는 있으나 Tail 이 틀림)은 닫히지 않은 것으로 보고 FILE_END 도 잘라 낸다.
    if (st != ReadStatus::Ok) break;
    if (rec.type == RecordType::FileEnd) {
      r.closed = true;
      r.last_seq = rec.seq;
      r.file_end_tag = rec.tag;
      valid_end = rec.offset + rec.length + kTailSize;
      break;
    }
    if (rec.seq != expect_seq) ++r.seq_gaps;
    expect_seq = rec.seq + 1;
    last_seq = rec.seq;
    valid_end = rec.offset + rec.length;
    switch (rec.type) {
      case RecordType::SegBegin:
        // SEG_END 가 손상돼 못 읽은 세그먼트는 다음 SEG_BEGIN 앞에서 닫는다.
        if (open) {
          open->length = rec.offset - open->offset;
          segs.push_back(std::move(*open));
        }
        open = SegmentSummary{};
        open->seg_no = rec.seg_no;
        open->start_us = open->end_us = rec.ts_us;
        open->offset = rec.offset;
        open->kind = detail::segBeginKind(rec);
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
        segs.push_back(std::move(*open));
        open.reset();
        break;
      case RecordType::FileEnd:
        break;
    }
  }

  const uint64_t file_size = std::filesystem::file_size(path);
  r.truncated = !r.closed && file_size > valid_end;
  r.truncated_bytes = r.truncated ? file_size - valid_end : 0;
  auto pick = [&] {
    for (auto& s : segs)
      if (s.offset >= from_offset) r.segments.push_back(std::move(s));
  };
  if (r.closed || !truncate) {
    if (open) {
      open->length = valid_end - open->offset;
      segs.push_back(std::move(*open));
    }
    r.valid_end = valid_end;
    pick();
    return r;
  }

  // 덧붙일 레코드: 남은 정상 레코드에서만 정해지는 값(복구 시각 · 잘라 낸 길이는 넣지 않는다 — 감사 rec.recover 몫).
  // 논스 영역이 1 이라 잘라 낸 꼬리의 (영역 0, seq) 와 겹치지 않는다.
  kcrypto::AeadContext* key = detail::ReaderAccess::fileKey(*reader);
  uint32_t seq = last_seq ? *last_seq + 1 : 0;
  std::vector<uint8_t> buf;
  if (open) {
    const std::string js = detail::segEndJson(*open);
    detail::appendRecord(buf, key, detail::kDomainRecovery, seq++, open->seg_no, RecordType::SegEnd, 0, open_codec,
                         nvr::Track::Video, open->end_us, reinterpret_cast<const uint8_t*>(js.data()), js.size());
    open->length = valid_end + buf.size() - open->offset;
    segs.push_back(std::move(*open));
  }
  const uint64_t fe_offset = valid_end + buf.size();
  const std::string js = detail::fileEndJson(segs, header.created_us, seq, "recovered");
  detail::appendRecord(buf, key, detail::kDomainRecovery, seq, segs.empty() ? 0 : segs.back().seg_no + 1,
                       RecordType::FileEnd, 0, nvr::Codec::META, nvr::Track::Metadata,
                       detail::fileEndUs(segs, header.created_us), reinterpret_cast<const uint8_t*>(js.data()),
                       js.size(), &r.file_end_tag);
  detail::appendTail(buf, fe_offset);
  r.last_seq = seq;
  reader.reset();  // 파일을 고치기 전에 읽기 핸들을 닫는다

  std::FILE* f = detail::openFile(path, "r+b");
  if (f == nullptr) throw std::runtime_error("nvrstore: 복구할 파일을 쓰기로 열 수 없다");
  // 잘라 낸 뒤 바로 fsync — 덧붙이기 전에 끊겨도 디스크의 끝이 정상 레코드 경계다.
  bool ok = detail::truncateFile(f, valid_end) && detail::syncFile(f) &&
            NVR_FSEEK(f, static_cast<int64_t>(valid_end), SEEK_SET) == 0 &&
            detail::writeAll(f, buf.data(), buf.size()) && detail::syncFile(f);
  ok = std::fclose(f) == 0 && ok;
  if (!ok) throw std::runtime_error("nvrstore: 복구 쓰기 실패");
  r.valid_end = valid_end + buf.size();
  pick();
  return r;
}

}  // namespace

RecoveryResult recoverFile(const std::filesystem::path& path, const KeyResolver& resolver, uint64_t from_offset) {
  return recoverWith(BlockReader::open(path, resolver), path, from_offset, true);
}

// 옛 어댑터 안에서 옛 생성자 · headerMacOk 를 부른다.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4996)
#endif
RecoveryResult recoverFile(const std::filesystem::path& path, kcrypto::AeadContext* aead, uint64_t from_offset,
                           bool truncate) {
  std::unique_ptr<BlockReader> reader(new BlockReader(path, aead));
  // 키가 틀리면 모든 레코드가 AuthFailed 가 되어 파일 전체를 잘라 내게 되므로 먼저 막는다.
  if (!reader->headerMacOk()) throw std::runtime_error("nvrstore: 헤더 태그가 맞지 않아 복구하지 않는다");
  detail::ReaderAccess::useV2Status(*reader);
  return recoverWith(std::move(reader), path, from_offset, truncate);
}
#ifdef _MSC_VER
#pragma warning(pop)
#endif

}  // namespace nvr::store
