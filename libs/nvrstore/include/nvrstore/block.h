#pragma once
// .nvb 블록 파일 쓰기 · 읽기(PRD R2.2, 계약 4). 바이트 위치는 PRD 표 그대로이고 모두 리틀 엔디언이다.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <utility>
#include <vector>

#include <kcrypto/aead_context.hpp>

#include "nvrcore/types.h"
#include "nvrcore/uuid.h"

namespace nvr::store {

enum class RecordType : uint8_t { SegBegin = 1, Frame = 2, SegEnd = 3 };
inline constexpr uint8_t kFlagKey = 1, kFlagEncrypted = 2, kFlagConfig = 4, kFlagDiscontinuity = 8;
enum class FsyncPolicy { Segment, Second, None };

inline constexpr uint32_t kFileHeaderSize = 4096;
inline constexpr uint32_t kHeaderMacOffset = 4064;
inline constexpr uint32_t kRecordHeaderSize = 32;
inline constexpr uint32_t kRecordMagic = 0x5252564E;  // "NVRR"
inline constexpr uint32_t kTagSize = 16;

struct FileHeaderInfo {
  nvr::Uuid camera;
  uint64_t file_id = 0;
  uint64_t key_id = 0;
  int64_t created_us = 0;
  uint8_t stream = 0;
  nvr::Uuid node;
  uint16_t cipher_suite = 0;  // 0=평문(시험 전용), 1=ARIA256-GCM, 2=LEA256-GCM
};

// params 는 Annex-B (VPS) SPS PPS 이다.
struct SegmentInfo {
  int64_t start_us = 0;
  nvr::Codec codec = nvr::Codec::Unknown;
  int width = 0, height = 0;
  double fps = 0;
  std::vector<uint8_t> params;
};

// length 는 헤더 + payload + tag 이다.
struct RecordLocation {
  uint64_t file_id = 0;
  uint64_t offset = 0;
  uint32_t length = 0;
};

// offset 은 SEG_BEGIN 레코드의 오프셋, length 는 SEG_BEGIN 시작부터 SEG_END 끝까지이다.
// keyframes 의 오프셋은 key FRAME 레코드 헤더의 파일 절대 오프셋이다.
struct SegmentSummary {
  uint32_t seg_no = 0;
  int64_t start_us = 0, end_us = 0;
  uint32_t frames = 0;
  uint64_t bytes = 0;  // FRAME payload(평문) 바이트 합
  uint64_t offset = 0;
  uint64_t length = 0;
  std::vector<std::pair<int64_t, uint64_t>> keyframes;
};

class BlockWriter {
 public:
  // aead 가 nullptr 이면 평문(suite 0)이다. 실패하면 std::runtime_error 를 던진다.
  BlockWriter(const std::filesystem::path& path, const FileHeaderInfo& info, kcrypto::AeadContext* aead,
              FsyncPolicy fsync = FsyncPolicy::Segment);
  ~BlockWriter();
  BlockWriter(const BlockWriter&) = delete;
  BlockWriter& operator=(const BlockWriter&) = delete;

  void beginSegment(const SegmentInfo& info);
  RecordLocation writeFrame(const nvr::Frame& frame);
  // 버퍼를 OS 로 내보내고 정책이 Segment 면 디스크까지 동기화한다. 돌아온 뒤에는 다른 리더가 읽을 수 있다.
  SegmentSummary endSegment();
  bool inSegment() const { return in_segment_; }
  uint64_t size() const { return size_; }
  // 열린 세그먼트가 있으면 닫고 파일을 닫는다.
  void close();

 private:
  uint64_t appendRecord(RecordType type, uint8_t flags, nvr::Codec codec, nvr::Track track, int64_t ts_us,
                        const uint8_t* payload, size_t n);
  void flushBuffer();
  void syncToDisk();

  std::FILE* f_ = nullptr;
  FileHeaderInfo info_;
  kcrypto::AeadContext* aead_;
  FsyncPolicy fsync_;
  std::vector<uint8_t> buf_;
  uint64_t size_ = 0;
  uint32_t seq_ = 0;
  uint32_t next_seg_no_ = 0;
  bool in_segment_ = false;
  SegmentSummary seg_;
  nvr::Codec seg_codec_ = nvr::Codec::Unknown;
  std::chrono::steady_clock::time_point last_sync_;
};

// payload 는 복호화한 평문이다.
struct Record {
  RecordType type = RecordType::Frame;
  uint8_t flags = 0;
  nvr::Codec codec = nvr::Codec::Unknown;
  nvr::Track track = nvr::Track::Video;
  int64_t ts_us = 0;
  uint32_t seq = 0, seg_no = 0;
  uint64_t offset = 0;
  uint32_t length = 0;
  std::vector<uint8_t> payload;
};

enum class ReadStatus { Ok, AuthFailed, BadHeader, Truncated, Eof };

class BlockReader {
 public:
  // 파일을 열 수 없거나 FileHeader 의 magic · header_size 가 틀리면 std::runtime_error 를 던진다.
  BlockReader(const std::filesystem::path& path, kcrypto::AeadContext* aead);
  ~BlockReader();
  BlockReader(const BlockReader&) = delete;
  BlockReader& operator=(const BlockReader&) = delete;

  // 인증 없이 key_id 등을 얻는 용도. 열 수 없거나 magic 이 틀리면 nullopt.
  static std::optional<FileHeaderInfo> peekHeader(const std::filesystem::path& path);
  const FileHeaderInfo& header() const { return header_; }
  // 암호 파일은 HMAC-SHA256(DEK, bytes[0..4064)), 평문 파일은 SHA-256(bytes[0..4064)) 과 비교한 결과.
  bool headerMacOk() const { return header_mac_ok_; }

  // 헤더 CRC 가 맞으면 길이를 믿으므로 AuthFailed 뒤에도 다음 레코드로 넘어간다.
  // BadHeader · Truncated · Eof 는 커서를 옮기지 않는다. Truncated 이면 rec 의 헤더 필드는 채워져 있다.
  ReadStatus readRecordAt(uint64_t offset, Record& rec);
  ReadStatus nextRecord(Record& rec);
  void seek(uint64_t offset) { pos_ = offset; }

 private:
  std::FILE* f_ = nullptr;
  kcrypto::AeadContext* aead_;
  FileHeaderInfo header_;
  bool header_mac_ok_ = false;
  uint64_t pos_ = kFileHeaderSize;
  uint64_t file_pos_ = 0;  // FILE* 의 현재 위치(같으면 fseek 를 건너뛴다)
};

}  // namespace nvr::store
