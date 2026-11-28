#pragma once
// .nvb 블록 파일 v2 쓰기 · 읽기. 바이트 위치는 고정된 파일 형식 그대로이고 모두 리틀 엔디언이다.
// 파일 키 = KBKDF(DEK, "nvr-rec-file/2", 헤더 context) — kc_aead_new_derived 로 kcrypto 안에서만 만든다.
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <kcrypto/aead_context.hpp>
#include <kcrypto/secret_bytes.hpp>

#include "nvrcore/types.h"
#include "nvrcore/uuid.h"

namespace nvr::store {

enum class RecordType : uint8_t { SegBegin = 1, Frame = 2, SegEnd = 3, FileEnd = 4 };
inline constexpr uint8_t kFlagKey = 1, kFlagEncrypted = 2, kFlagConfig = 4, kFlagDiscontinuity = 8,
                         kFlagRecovered = 16,      // 복구가 덧붙인 레코드(논스 영역 1)
                         kFlagClockUnsynced = 32;  // 서버 시계가 NTP 와 맞지 않을 때 쓴 레코드
enum class FsyncPolicy { Segment, Second, None };

inline constexpr uint32_t kFileHeaderSize = 4096;
inline constexpr uint32_t kHeaderTagOffset = 4064;
inline constexpr uint32_t kRecordHeaderSize = 32;
inline constexpr uint32_t kRecordMagic = 0x5252564E;  // "NVRR"
inline constexpr uint32_t kTagSize = 16;
inline constexpr uint32_t kTailSize = 16;
inline constexpr uint32_t kTailMagic = 0x4552564E;  // "NVRE"
inline constexpr uint32_t kMaxPayload = 16u << 20;  // 넘으면 쓰기 거부 · 읽기 BadHeader
// 열린 세그먼트가 있을 때 fdatasync 사이의 상한(fsync_policy segment)
inline constexpr std::chrono::seconds kSyncInterval{5};

// 키 — 평문 DEK 는 SecretBytes(잠금 메모리, 소멸 때 제로화)에만 있다. 반출 파일은 반출 키 · key_id 0 · day 0.
struct DataKey {
  uint64_t key_id = 0;
  kc_suite suite = KC_SUITE_ARIA256_GCM;
  uint32_t day = 0;  // yyyymmdd 정수(헤더 key_day)
  kcrypto::SecretBytes dek;
};
// key_id 의 DEK. 없으면(파기됨) nullptr.
using KeyResolver = std::function<std::shared_ptr<const DataKey>(uint64_t key_id)>;

enum class FileKind : uint8_t { Rec = 1, Clip = 2, Export = 3 };

struct FileHeaderInfo {
  nvr::Uuid camera, node, ref;  // ref: clip = event_id, export = export_id, rec = 0
  uint64_t file_id = 0;
  int64_t created_us = 0;
  uint8_t stream = 0;
  FileKind kind = FileKind::Rec;
  // 아래는 DataKey 에서 정해진다 — create 는 무시하고, peekHeader · BlockReader::header() 가 채운다.
  uint64_t key_id = 0;
  uint16_t cipher_suite = 0;  // 1=ARIA256-GCM, 2=LEA256-GCM(0=평문은 NVR_INSECURE_DEV 빌드만)
  uint32_t key_day = 0;
};

// params 는 Annex-B (VPS) SPS PPS 이다. kind: 1=continuous 2=schedule 3=event 4=manual
struct SegmentInfo {
  int64_t start_us = 0;
  nvr::Codec codec = nvr::Codec::Unknown;
  int width = 0, height = 0;
  double fps = 0;
  std::vector<uint8_t> params;
  uint8_t kind = 1;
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
  uint8_t kind = 1;
  std::vector<std::pair<int64_t, uint64_t>> keyframes;
};

enum class CloseReason { Size, Duration, Day, ChannelDown, VolumeSwitch, Stop, SizeHard };
// FILE_END "reason" 문자열("size" · "duration" · … · "size_hard")
const char* closeReasonName(CloseReason r);

// 앵커(감사 rec.file_close)에 남길 값. file_end_tag 는 FILE_END 레코드의 GCM 태그(평문 파일은 0).
struct FileSummary {
  uint32_t last_seq = 0;
  std::array<uint8_t, 16> file_end_tag{};
  uint64_t size = 0;
};

// FILE_END payload. offset · tag 는 FILE_END 레코드의 위치와 GCM 태그.
struct FileEnd {
  uint32_t last_seq = 0;
  int64_t start_us = 0, end_us = 0;
  uint32_t frames = 0;
  uint64_t bytes = 0;
  std::string reason;
  std::vector<SegmentSummary> segments;
  bool recovered = false;  // flags.RECOVERED
  uint64_t offset = 0;
  std::array<uint8_t, 16> tag{};
};

// 저장 계층 오류. 모두 std::runtime_error 라 옛 호출부의 catch 가 그대로 받는다.
struct FileExists : std::runtime_error {
  using std::runtime_error::runtime_error;
};
// 디스크 쓰기 · 동기화 실패(볼륨 장애 — 녹화기가 그 볼륨을 failed 로 둔다, PRD R2.6).
struct IoError : std::runtime_error {
  using std::runtime_error::runtime_error;
};
// magic · header_size · suite · kdf · 끝 16B 0 이 틀림(운영 빌드의 suite 0 포함).
struct BadHeader : std::runtime_error {
  using std::runtime_error::runtime_error;
};
// version 이 2 가 아님(v1 은 읽지 않는다).
struct BadVersion : BadHeader {
  using BadHeader::BadHeader;
};
// 헤더 태그가 맞지 않음 — 헤더 한 바이트 변조 · 다른 키.
struct HeaderAuthFailed : std::runtime_error {
  using std::runtime_error::runtime_error;
};
// resolver 가 key_id 의 DEK 를 돌려주지 않음(파기됨).
struct KeyMissing : std::runtime_error {
  using std::runtime_error::runtime_error;
};

namespace detail {
struct ReaderAccess;  // 검증기 · 복구가 리더의 파일 키를 쓴다(block_internal.h)
}  // namespace detail

class BlockWriter {
 public:
  // 배타 생성(CREATE_NEW · O_EXCL). 파일이 있으면 FileExists(호출자가 다음 file_id 로 다시). file_salt 를 새로 뽑아
  // 헤더 태그를 붙여 쓰고 fdatasync(+ Linux 부모 디렉터리 fsync)까지 한다. 그 밖의 실패는 std::runtime_error.
  static std::unique_ptr<BlockWriter> create(const std::filesystem::path& path, const FileHeaderInfo& info,
                                             std::shared_ptr<const DataKey> key,
                                             FsyncPolicy fsync = FsyncPolicy::Segment);

  // 옛 API(호출부가 새 API 로 옮겨 가면 지운다): DEK 로 만든 컨텍스트만 받는다. v2 로 쓰되 원 DEK 가 없어 파일 키의 KDK 를 그 컨텍스트에서 만든다
  // (헤더 kdf = 0x80, block_internal.h kKdfLegacyCompat). 옛 생성자로 연 BlockReader 와 DEK 를 받는 BlockReader::open 이 읽는다.
  // 파일이 이미 있으면 FileExists. aead 가 nullptr 이면 평문(NVR_INSECURE_DEV 빌드만, 아니면 std::runtime_error).
  [[deprecated("BlockWriter::create(path, info, DataKey, policy) 를 쓴다")]]
  BlockWriter(const std::filesystem::path& path, const FileHeaderInfo& info, kcrypto::AeadContext* aead,
              FsyncPolicy fsync = FsyncPolicy::Segment);
  // 닫지 않았으면 close(Stop) 을 해 보고 실패는 삼킨다.
  ~BlockWriter();
  // 버퍼에 남은 레코드를 버리고 FILE_END 없이 파일을 닫는다(암호 모듈 ERROR · 볼륨 장애 — 닫기를 시도하지 않는다).
  // 디스크에는 마지막으로 내보낸 바이트까지만 남고, 나중에 recoverFile 이 닫는다. 이미 닫혔으면 아무것도 하지 않는다.
  void abandon();
  BlockWriter(const BlockWriter&) = delete;
  BlockWriter& operator=(const BlockWriter&) = delete;

  void beginSegment(const SegmentInfo& info);
  // flags: KEY · CONFIG(IDR 앞 파라미터셋) · DISCONTINUITY · CLOCK_UNSYNCED. 정책에 따라 5초(Second 는 1초) 상한 동기화.
  RecordLocation writeFrame(const nvr::Frame& frame);
  // 버퍼를 OS 로 내보내고 정책이 Segment 면 디스크까지 동기화한다. 돌아온 뒤에는 다른 리더가 읽을 수 있다.
  SegmentSummary endSegment();
  bool inSegment() const { return in_segment_; }
  uint64_t size() const { return size_; }
  // 열린 세그먼트를 닫고 FILE_END(세그먼트 표) + Tail 을 쓴 뒤 fdatasync 하고 파일을 닫는다.
  FileSummary close(CloseReason reason);
  // 이미 닫혔으면 아무것도 하지 않는다.
  [[deprecated("close(CloseReason) 을 쓴다")]]
  void close() {
    if (f_ != nullptr) close(CloseReason::Stop);
  }
  // 마지막 fdatasync 가 덮는 마지막 프레임 ts_us(아직 없으면 0).
  int64_t durableUs() const { return durable_us_; }
  // 정책의 상한(Segment: 열린 세그먼트가 있으면 5초, Second: 1초)이 지났으면 동기화한다. now 는 단조 시계.
  void tick(std::chrono::steady_clock::time_point now);

 private:
  BlockWriter(const FileHeaderInfo& info, FsyncPolicy fsync);
  // 헤더(file_salt · 태그)를 만들어 배타 생성한 파일에 쓰고 동기화한다. kdk 가 nullptr 이면 평문(NVR_INSECURE_DEV).
  void createFile(const std::filesystem::path& path, const uint8_t* kdk, size_t kdkn, uint8_t kdf);
  uint64_t appendRecord(RecordType type, uint8_t flags, nvr::Codec codec, nvr::Track track, int64_t ts_us,
                        uint32_t seg_no, const uint8_t* payload, size_t n, std::array<uint8_t, 16>* tag = nullptr);
  void flushBuffer();
  // 버퍼를 내보내고 fdatasync 한다. durable_us_ 를 마지막 프레임 시각으로 올린다.
  void syncToDisk(std::chrono::steady_clock::time_point now);

  std::FILE* f_ = nullptr;
  FileHeaderInfo info_;
  std::unique_ptr<kcrypto::AeadContext> file_key_;  // nullptr = 평문(NVR_INSECURE_DEV)
  FsyncPolicy fsync_;
  std::vector<uint8_t> buf_;
  uint64_t size_ = 0;
  uint64_t synced_size_ = 0;
  uint32_t seq_ = 0;
  uint32_t next_seg_no_ = 0;
  bool in_segment_ = false;
  SegmentSummary seg_;
  nvr::Codec seg_codec_ = nvr::Codec::Unknown;
  std::vector<SegmentSummary> segments_;  // 닫은 세그먼트(FILE_END 의 표)
  int64_t last_frame_us_ = 0, durable_us_ = 0;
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
  std::array<uint8_t, 16> tag{};  // ENCRYPTED 레코드의 GCM 태그(평문이면 0) — FILE_END 태그는 앵커 대조에 쓴다
};

// AuthFailed: 태그 불일치. Downgrade: suite ≠ 0 인데 ENCRYPTED 가 없음. BadHeader: magic · CRC · type · 길이가 틀림.
// Truncated: 레코드가 파일 끝에서 잘림. Eof: 레코드 경계에서 파일 끝(FILE_END 없음). End: FILE_END 뒤.
// BadTail: FILE_END 뒤 Tail 이 틀리거나 Tail 뒤에 바이트가 있음(FILE_END 레코드는 rec 에 채워져 있다).
enum class ReadStatus { Ok, AuthFailed, Downgrade, BadHeader, Truncated, Eof, End, BadTail };

class BlockReader {
 public:
  // 헤더 → resolver(key_id) → 파일 키 → 헤더 태그. 열 수 없으면 std::runtime_error, 형식이 틀리면 BadHeader(BadVersion),
  // DEK 가 없으면 KeyMissing, 헤더 태그가 틀리면 HeaderAuthFailed. suite 0 은 NVR_INSECURE_DEV 빌드가 아니면 BadHeader.
  static std::unique_ptr<BlockReader> open(const std::filesystem::path& path, const KeyResolver& resolver);

  // 옛 API(호출부가 새 API 로 옮겨 가면 지운다): 형식이 틀리면 std::runtime_error, 헤더 태그는 headerMacOk() 로 알린다. 옛 소비자가 모르는 상태는
  // 옛 값으로 바꿔 준다 — FILE_END · End → Eof, Downgrade → AuthFailed, BadTail → BadHeader.
  [[deprecated("BlockReader::open(path, KeyResolver) 를 쓴다")]]
  BlockReader(const std::filesystem::path& path, kcrypto::AeadContext* aead);
  ~BlockReader();
  BlockReader(const BlockReader&) = delete;
  BlockReader& operator=(const BlockReader&) = delete;

  // 인증 전 값(표시용). 열 수 없거나 v2 헤더가 아니면 nullopt.
  static std::optional<FileHeaderInfo> peekHeader(const std::filesystem::path& path);
  const FileHeaderInfo& header() const { return header_; }
  [[deprecated("BlockReader::open 이 헤더 태그를 검증한다")]]
  bool headerMacOk() const { return header_ok_; }

  // 헤더 CRC 가 맞으면 길이를 믿으므로 AuthFailed · Downgrade 뒤에도 다음 레코드로 넘어간다.
  // BadHeader · Truncated · Eof 는 커서를 옮기지 않는다. Truncated 이면 rec 의 헤더 필드는 채워져 있다.
  // 쓰는 중인 파일을 따라 읽을 수 있다(Eof 뒤에 다시 부르면 덧붙은 레코드를 읽는다).
  ReadStatus readRecordAt(uint64_t offset, Record& rec);
  ReadStatus nextRecord(Record& rec);
  void seek(uint64_t offset) { pos_ = offset; }
  // Tail 로 FILE_END 를 바로 찾아 인증해 돌려준다. Tail · FILE_END 가 없거나 틀리면 nullopt.
  std::optional<FileEnd> readFileEnd();

 private:
  friend struct detail::ReaderAccess;
  BlockReader() = default;
  void openFile(const std::filesystem::path& path, uint8_t h[kFileHeaderSize]);
  ReadStatus read(uint64_t offset, Record& rec);
  bool seekTo(uint64_t offset);
  // file_end_at(FILE_END 레코드 끝)에 Tail 16B 가 있고 그 뒤가 파일 끝인지.
  bool tailOk(uint64_t file_end_offset, uint64_t file_end_at);

  std::FILE* f_ = nullptr;
  std::unique_ptr<kcrypto::AeadContext> file_key_;
  FileHeaderInfo header_;
  bool header_ok_ = false;
  bool legacy_ = false;
  uint64_t pos_ = kFileHeaderSize;
  uint64_t file_pos_ = 0;           // FILE* 의 현재 위치(같으면 fseek 를 건너뛴다)
  uint64_t end_at_ = UINT64_MAX;    // 읽은 FILE_END 레코드의 끝 — 그 뒤는 End
};

}  // namespace nvr::store
