#include "nvrstore/block.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

#include "block_internal.h"
#include "nvrcore/encoding.h"
#include "nvrcore/nal.h"

#ifdef _WIN32
#include <io.h>
#include <windows.h>
#define NVR_FSEEK _fseeki64
#else
#include <unistd.h>
#define NVR_FSEEK fseeko
#endif

namespace nvr::store {

namespace {

constexpr size_t kWriteBufferSize = 64 * 1024;
// 헤더 CRC 가 맞아도 이보다 긴 payload 는 믿지 않는다(파일 상한 256 MiB 보다 클 수 없다).
constexpr uint32_t kMaxPayload = 256u << 20;
constexpr char kFileMagic[8] = {'N', 'V', 'R', 'B', '0', '0', '0', '1'};

void put16(uint8_t* p, uint16_t v) {
  for (int i = 0; i < 2; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
void put32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
void put64(uint8_t* p, uint64_t v) {
  for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>(v >> (8 * i));
}
uint16_t get16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t get32(const uint8_t* p) {
  uint32_t v = 0;
  for (int i = 3; i >= 0; --i) v = (v << 8) | p[i];
  return v;
}
uint64_t get64(const uint8_t* p) {
  uint64_t v = 0;
  for (int i = 7; i >= 0; --i) v = (v << 8) | p[i];
  return v;
}

// nonce = file_id(8B, BE) ‖ seq(4B, BE)
void makeNonce(uint64_t file_id, uint32_t seq, uint8_t nonce[12]) {
  for (int i = 0; i < 8; ++i) nonce[i] = static_cast<uint8_t>(file_id >> (56 - 8 * i));
  for (int i = 0; i < 4; ++i) nonce[8 + i] = static_cast<uint8_t>(seq >> (24 - 8 * i));
}

bool parseFileHeader(const uint8_t* h, FileHeaderInfo& info) {
  if (std::memcmp(h, kFileMagic, 8) != 0 || get32(h + 12) != kFileHeaderSize) return false;
  info.cipher_suite = get16(h + 10);
  std::memcpy(info.camera.bytes.data(), h + 16, 16);
  info.file_id = get64(h + 32);
  info.key_id = get64(h + 40);
  info.created_us = static_cast<int64_t>(get64(h + 48));
  info.stream = h[56];
  std::memcpy(info.node.bytes.data(), h + 64, 16);
  return true;
}

// 평문 파일은 SHA-256, 암호 파일은 DEK 로 HMAC-SHA256.
kc_rc headerMac(const uint8_t* h, uint16_t suite, kcrypto::AeadContext* aead, uint8_t out[32]) {
  if (suite == 0) return kc_sha256(h, kHeaderMacOffset, out);
  if (aead == nullptr) return KC_ERR_PARAM;
  return aead->hmacSha256(h, kHeaderMacOffset, out);
}

}  // namespace

namespace detail {

void appendRecord(std::vector<uint8_t>& out, kcrypto::AeadContext* aead, uint64_t file_id, uint32_t seq,
                  uint32_t seg_no, RecordType type, uint8_t flags, nvr::Codec codec, nvr::Track track, int64_t ts_us,
                  const uint8_t* payload, size_t n) {
  if (n > kMaxPayload) throw std::runtime_error("nvrstore: 레코드 payload 가 너무 크다");
  const bool enc = aead != nullptr;
  if (enc) flags |= kFlagEncrypted;
  const size_t at = out.size();
  out.resize(at + kRecordHeaderSize + n + (enc ? kTagSize : 0));
  uint8_t* h = out.data() + at;
  put32(h, kRecordMagic);
  h[4] = static_cast<uint8_t>(type);
  h[5] = flags;
  h[6] = static_cast<uint8_t>(codec);
  h[7] = static_cast<uint8_t>(track);
  put32(h + 8, static_cast<uint32_t>(n));
  put64(h + 12, static_cast<uint64_t>(ts_us));
  put32(h + 20, seq);
  put32(h + 24, seg_no);
  put32(h + 28, nvr::crc32(h, 28));
  uint8_t* body = h + kRecordHeaderSize;
  if (!enc) {
    if (n > 0) std::memcpy(body, payload, n);
    return;
  }
  uint8_t nonce[12];
  makeNonce(file_id, seq, nonce);
  const kc_rc rc = aead->seal(nonce, h, kRecordHeaderSize, payload, n, body, body + n);
  if (rc != KC_OK) {
    out.resize(at);
    throw std::runtime_error("nvrstore: 레코드 암호화 실패(rc=" + std::to_string(rc) + ")");
  }
}

std::string segEndJson(const SegmentSummary& s) {
  nlohmann::json kf = nlohmann::json::array();
  for (const auto& [ts, off] : s.keyframes) kf.push_back(nlohmann::json::array({ts, off}));
  return nlohmann::json{{"seg_no", s.seg_no}, {"start_us", s.start_us}, {"end_us", s.end_us},
                        {"frames", s.frames}, {"bytes", s.bytes},       {"keyframes", std::move(kf)}}
      .dump();
}

std::FILE* openFile(const std::filesystem::path& path, const char* mode) {
#ifdef _WIN32
  std::wstring wmode(mode, mode + std::strlen(mode));
  return _wfopen(path.c_str(), wmode.c_str());
#else
  return std::fopen(path.c_str(), mode);
#endif
}

bool writeAll(std::FILE* f, const uint8_t* p, size_t n) { return n == 0 || std::fwrite(p, 1, n, f) == n; }

bool syncFile(std::FILE* f) {
  if (std::fflush(f) != 0) return false;
#ifdef _WIN32
  return FlushFileBuffers(reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(f)))) != 0;
#else
  return fdatasync(fileno(f)) == 0;
#endif
}

}  // namespace detail

// ---------------------------------------------------------------- BlockWriter

BlockWriter::BlockWriter(const std::filesystem::path& path, const FileHeaderInfo& info, kcrypto::AeadContext* aead,
                         FsyncPolicy fsync)
    : info_(info), aead_(aead), fsync_(fsync), last_sync_(std::chrono::steady_clock::now()) {
  info_.cipher_suite = aead ? static_cast<uint16_t>(aead->suite()) : 0;
  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
  f_ = detail::openFile(path, "wb");
  if (f_ == nullptr) throw std::runtime_error("nvrstore: 블록 파일을 만들 수 없다");
  // 자체 64 KiB 버퍼를 쓰므로 CRT 버퍼는 끈다(두 번 복사하지 않게).
  std::setvbuf(f_, nullptr, _IONBF, 0);
  buf_.reserve(kWriteBufferSize * 2);

  buf_.assign(kFileHeaderSize, 0);
  uint8_t* h = buf_.data();
  std::memcpy(h, kFileMagic, 8);
  put16(h + 8, 1);
  put16(h + 10, info_.cipher_suite);
  put32(h + 12, kFileHeaderSize);
  std::memcpy(h + 16, info_.camera.bytes.data(), 16);
  put64(h + 32, info_.file_id);
  put64(h + 40, info_.key_id);
  put64(h + 48, static_cast<uint64_t>(info_.created_us));
  h[56] = info_.stream;
  std::memcpy(h + 64, info_.node.bytes.data(), 16);
  if (headerMac(h, info_.cipher_suite, aead_, h + kHeaderMacOffset) != KC_OK) {
    std::fclose(f_);
    f_ = nullptr;
    throw std::runtime_error("nvrstore: header_mac 계산 실패");
  }
  size_ = kFileHeaderSize;
  // 헤더는 바로 내보내 peekHeader 가 첫 세그먼트 전에도 key_id 를 읽게 한다.
  try {
    flushBuffer();
  } catch (...) {
    std::fclose(f_);
    f_ = nullptr;
    throw;
  }
}

BlockWriter::~BlockWriter() {
  try {
    close();
  } catch (...) {
  }
  if (f_ != nullptr) std::fclose(f_);
}

uint64_t BlockWriter::appendRecord(RecordType type, uint8_t flags, nvr::Codec codec, nvr::Track track, int64_t ts_us,
                                   const uint8_t* payload, size_t n) {
  if (f_ == nullptr) throw std::runtime_error("nvrstore: 닫힌 블록 파일");
  const uint64_t offset = size_;
  const size_t before = buf_.size();
  detail::appendRecord(buf_, aead_, info_.file_id, seq_, seg_.seg_no, type, flags, codec, track, ts_us, payload, n);
  ++seq_;
  size_ += buf_.size() - before;
  if (buf_.size() >= kWriteBufferSize) flushBuffer();
  return offset;
}

void BlockWriter::beginSegment(const SegmentInfo& info) {
  if (in_segment_) throw std::runtime_error("nvrstore: 이미 세그먼트가 열려 있다");
  seg_ = SegmentSummary{};
  seg_.seg_no = next_seg_no_;
  seg_.start_us = seg_.end_us = info.start_us;
  seg_codec_ = info.codec;
  const std::string js = nlohmann::json{{"seg_no", seg_.seg_no},
                                        {"start_us", info.start_us},
                                        {"codec", nvr::codecName(info.codec)},
                                        {"width", info.width},
                                        {"height", info.height},
                                        {"fps", info.fps},
                                        {"params", nvr::base64Encode(info.params)}}
                             .dump();
  seg_.offset = appendRecord(RecordType::SegBegin, 0, info.codec, nvr::Track::Video, info.start_us,
                             reinterpret_cast<const uint8_t*>(js.data()), js.size());
  ++next_seg_no_;
  in_segment_ = true;
}

RecordLocation BlockWriter::writeFrame(const nvr::Frame& frame) {
  if (!in_segment_) throw std::runtime_error("nvrstore: 세그먼트 밖에서 프레임을 쓸 수 없다");
  uint8_t flags = 0;
  if (frame.key) {
    flags |= kFlagKey;
    if (nvr::nal::hasParamSets(frame.codec, frame.data)) flags |= kFlagConfig;
  }
  if (frame.discontinuity) flags |= kFlagDiscontinuity;
  const uint64_t offset =
      appendRecord(RecordType::Frame, flags, frame.codec, frame.track, frame.ts_us, frame.data.data(), frame.data.size());
  ++seg_.frames;
  seg_.bytes += frame.data.size();
  seg_.end_us = std::max(seg_.end_us, frame.ts_us);
  if (frame.key) seg_.keyframes.emplace_back(frame.ts_us, offset);

  if (fsync_ == FsyncPolicy::Second && std::chrono::steady_clock::now() - last_sync_ >= std::chrono::seconds(1)) {
    flushBuffer();
    syncToDisk();
  }
  return RecordLocation{info_.file_id, offset, static_cast<uint32_t>(size_ - offset)};
}

SegmentSummary BlockWriter::endSegment() {
  if (!in_segment_) throw std::runtime_error("nvrstore: 열린 세그먼트가 없다");
  const std::string js = detail::segEndJson(seg_);
  appendRecord(RecordType::SegEnd, 0, seg_codec_, nvr::Track::Video, seg_.end_us,
               reinterpret_cast<const uint8_t*>(js.data()), js.size());
  seg_.length = size_ - seg_.offset;
  in_segment_ = false;
  flushBuffer();
  if (fsync_ == FsyncPolicy::Segment) syncToDisk();
  return std::move(seg_);
}

void BlockWriter::close() {
  if (f_ == nullptr) return;
  if (in_segment_) endSegment();
  flushBuffer();
  if (fsync_ != FsyncPolicy::None) syncToDisk();
  const int rc = std::fclose(f_);
  f_ = nullptr;
  if (rc != 0) throw std::runtime_error("nvrstore: 블록 파일 닫기 실패");
}

void BlockWriter::flushBuffer() {
  if (buf_.empty()) return;
  if (!detail::writeAll(f_, buf_.data(), buf_.size()) || std::fflush(f_) != 0)
    throw std::runtime_error("nvrstore: 블록 파일 쓰기 실패");
  buf_.clear();
}

void BlockWriter::syncToDisk() {
  if (!detail::syncFile(f_)) throw std::runtime_error("nvrstore: 블록 파일 동기화 실패");
  last_sync_ = std::chrono::steady_clock::now();
}

// ---------------------------------------------------------------- BlockReader

BlockReader::BlockReader(const std::filesystem::path& path, kcrypto::AeadContext* aead) : aead_(aead) {
  f_ = detail::openFile(path, "rb");
  if (f_ == nullptr) throw std::runtime_error("nvrstore: 블록 파일을 열 수 없다");
  std::setvbuf(f_, nullptr, _IOFBF, kWriteBufferSize);
  uint8_t h[kFileHeaderSize];
  if (std::fread(h, 1, sizeof h, f_) != sizeof h || !parseFileHeader(h, header_)) {
    std::fclose(f_);
    f_ = nullptr;
    throw std::runtime_error("nvrstore: .nvb 파일 헤더가 아니다");
  }
  file_pos_ = kFileHeaderSize;
  uint8_t mac[32];
  if (headerMac(h, header_.cipher_suite, aead_, mac) == KC_OK) {
    uint8_t diff = 0;  // 상수 시간 비교
    for (int i = 0; i < 32; ++i) diff |= static_cast<uint8_t>(mac[i] ^ h[kHeaderMacOffset + i]);
    header_mac_ok_ = diff == 0;
  }
}

BlockReader::~BlockReader() {
  if (f_ != nullptr) std::fclose(f_);
}

std::optional<FileHeaderInfo> BlockReader::peekHeader(const std::filesystem::path& path) {
  std::FILE* f = detail::openFile(path, "rb");
  if (f == nullptr) return std::nullopt;
  uint8_t h[kFileHeaderSize];
  FileHeaderInfo info;
  const bool ok = std::fread(h, 1, sizeof h, f) == sizeof h && parseFileHeader(h, info);
  std::fclose(f);
  if (!ok) return std::nullopt;
  return info;
}

ReadStatus BlockReader::readRecordAt(uint64_t offset, Record& rec) {
  if (file_pos_ != offset) {
    if (NVR_FSEEK(f_, static_cast<int64_t>(offset), SEEK_SET) != 0) return ReadStatus::Eof;
    file_pos_ = offset;
  }
  // 쓰는 중인 파일을 따라 읽을 수 있게 앞선 EOF 표시를 지운다.
  std::clearerr(f_);
  uint8_t h[kRecordHeaderSize];
  size_t got = std::fread(h, 1, sizeof h, f_);
  file_pos_ += got;
  if (got == 0) return ReadStatus::Eof;
  if (got < sizeof h) return ReadStatus::Truncated;
  if (get32(h) != kRecordMagic || get32(h + 28) != nvr::crc32(h, 28) || h[4] < 1 || h[4] > 3)
    return ReadStatus::BadHeader;
  const uint32_t len = get32(h + 8);
  if (len > kMaxPayload) return ReadStatus::BadHeader;

  rec.type = static_cast<RecordType>(h[4]);
  rec.flags = h[5];
  rec.codec = static_cast<nvr::Codec>(h[6]);
  rec.track = static_cast<nvr::Track>(h[7]);
  rec.ts_us = static_cast<int64_t>(get64(h + 12));
  rec.seq = get32(h + 20);
  rec.seg_no = get32(h + 24);
  rec.offset = offset;
  const bool enc = (rec.flags & kFlagEncrypted) != 0;
  rec.length = kRecordHeaderSize + len + (enc ? kTagSize : 0);
  rec.payload.clear();

  std::vector<uint8_t> body(static_cast<size_t>(len) + (enc ? kTagSize : 0));
  got = std::fread(body.data(), 1, body.size(), f_);
  file_pos_ += got;
  if (got < body.size()) return ReadStatus::Truncated;
  pos_ = offset + rec.length;

  if (enc) {
    if (aead_ == nullptr) return ReadStatus::AuthFailed;
    uint8_t nonce[12];
    makeNonce(header_.file_id, rec.seq, nonce);
    // 제자리 복호화 — 태그는 암호문 뒤에 그대로 남는다.
    if (aead_->open(nonce, h, kRecordHeaderSize, body.data(), len, body.data(), body.data() + len) != KC_OK)
      return ReadStatus::AuthFailed;
    body.resize(len);
  }
  rec.payload = std::move(body);
  return ReadStatus::Ok;
}

ReadStatus BlockReader::nextRecord(Record& rec) { return readRecordAt(pos_, rec); }

}  // namespace nvr::store
