#include "nvrstore/block.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

#include <nlohmann/json.hpp>

#include "block_internal.h"
#include "nvrcore/encoding.h"
#include "nvrcore/nal.h"
#include "nvrcore/time.h"

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#define NVR_FSEEK _fseeki64
#define NVR_FTELL _ftelli64
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#define NVR_FSEEK fseeko
#define NVR_FTELL ftello
#endif

namespace nvr::store {

namespace {

constexpr size_t kWriteBufferSize = 64 * 1024;
constexpr char kFileMagic[8] = {'N', 'V', 'R', 'B', '0', '0', '0', '2'};
constexpr uint16_t kFileVersion = 2;
// KBKDF context 길이: "NVRB" ‖ version ‖ camera ‖ file_id ‖ stream ‖ kind ‖ key_day ‖ ref ‖ file_salt
constexpr size_t kContextSize = 4 + 2 + 16 + 8 + 1 + 1 + 4 + 16 + 32;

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
using detail::get32;
using detail::get64;

// nonce = domain(1B) ‖ 0×7 ‖ seq(4B, BE)
void makeNonce(uint8_t domain, uint32_t seq, uint8_t nonce[12]) {
  std::memset(nonce, 0, 12);
  nonce[0] = domain;
  for (int i = 0; i < 4; ++i) nonce[8 + i] = static_cast<uint8_t>(seq >> (24 - 8 * i));
}

bool suiteSupported(uint16_t s) { return s >= KC_SUITE_ARIA256_GCM && s <= KC_SUITE_LEA128_GCM; }

// 헤더 바이트에서 KBKDF context 를 만든다(정수는 헤더에 이미 리틀 엔디언으로 들어 있다).
std::array<uint8_t, kContextSize> fileKeyContext(const uint8_t* h) {
  std::array<uint8_t, kContextSize> c{};
  uint8_t* p = c.data();
  auto take = [&p](const uint8_t* src, size_t n) {
    std::memcpy(p, src, n);
    p += n;
  };
  take(reinterpret_cast<const uint8_t*>("NVRB"), 4);
  take(h + 8, 2);    // version
  take(h + 16, 16);  // camera_uuid
  take(h + 32, 8);   // file_id
  take(h + 56, 1);   // stream
  take(h + 57, 1);   // kind
  take(h + 60, 4);   // key_day
  take(h + 112, 16);  // ref_uuid
  take(h + 80, 32);   // file_salt
  return c;
}

std::unique_ptr<kcrypto::AeadContext> deriveFileKey(uint16_t suite, const uint8_t* kdk, size_t kdkn, const uint8_t* h) {
  const auto ctx = fileKeyContext(h);
  return std::make_unique<kcrypto::AeadContext>(kcrypto::AeadContext::derived(
      static_cast<kc_suite>(suite), {kdk, kdkn}, detail::kFileKeyLabel, ctx));
}

// 헤더 태그 = GCM(파일 키, nonce = 02 ‖ 0×11, aad = bytes[0..4064), 평문 없음)
kc_rc headerTag(kcrypto::AeadContext& key, const uint8_t* h, uint8_t tag[16]) {
  uint8_t nonce[12];
  makeNonce(detail::kDomainHeader, 0, nonce);
  return key.seal(nonce, h, kHeaderTagOffset, nullptr, 0, nullptr, tag);
}

#ifdef NVR_INSECURE_DEV
// 평문(suite 0) 파일은 키가 없어 SHA-256(bytes[0..4064)) 앞 16B 를 둔다(우연한 손상만 잡는다).
void plainTag(const uint8_t* h, uint8_t tag[16]) {
  uint8_t d[32];
  kc_sha256(h, kHeaderTagOffset, d);
  std::memcpy(tag, d, 16);
}
#endif

bool sameTag(const uint8_t* a, const uint8_t* b) {
  uint8_t diff = 0;  // 상수 시간 비교
  for (int i = 0; i < 16; ++i) diff |= static_cast<uint8_t>(a[i] ^ b[i]);
  return diff == 0;
}

bool headerTagOk(kcrypto::AeadContext* key, const uint8_t* h) {
  uint8_t tag[16];
  if (key == nullptr) {
#ifdef NVR_INSECURE_DEV
    plainTag(h, tag);
#else
    return false;
#endif
  } else if (headerTag(*key, h, tag) != KC_OK) {
    return false;
  }
  return sameTag(tag, h + kHeaderTagOffset);
}

// 인증 전에 볼 수 있는 형식(magic · version · header_size · suite · kdf · 끝 16B)을 검사하고 info 를 채운다.
void parseHeader(const uint8_t* h, FileHeaderInfo& info) {
  if (std::memcmp(h, kFileMagic, 4) != 0) throw BadHeader("nvrstore: .nvb 파일 헤더가 아니다");
  if (std::memcmp(h, kFileMagic, 8) != 0 || get16(h + 8) != kFileVersion)
    throw BadVersion("nvrstore: .nvb 버전이 2 가 아니다(v1 은 읽지 않는다)");
  if (get32(h + 12) != kFileHeaderSize) throw BadHeader("nvrstore: header_size 가 4096 이 아니다");
  info.cipher_suite = get16(h + 10);
  if (info.cipher_suite == 0) {
#ifndef NVR_INSECURE_DEV
    throw BadHeader("nvrstore: 평문(suite 0) 파일은 NVR_INSECURE_DEV 빌드만 읽는다");
#endif
  } else if (!suiteSupported(info.cipher_suite)) {
    throw BadHeader("nvrstore: 모르는 cipher_suite");
  } else if (h[58] != detail::kKdfKbkdf && h[58] != detail::kKdfLegacyCompat) {
    throw BadHeader("nvrstore: 모르는 kdf");
  }
  for (uint32_t i = kHeaderTagOffset + 16; i < kFileHeaderSize; ++i)
    if (h[i] != 0) throw BadHeader("nvrstore: 헤더 끝 16B 가 0 이 아니다");
  std::memcpy(info.camera.bytes.data(), h + 16, 16);
  info.file_id = get64(h + 32);
  info.key_id = get64(h + 40);
  info.created_us = static_cast<int64_t>(get64(h + 48));
  info.stream = h[56];
  info.kind = static_cast<FileKind>(h[57]);
  info.key_day = get32(h + 60);
  std::memcpy(info.node.bytes.data(), h + 64, 16);
  std::memcpy(info.ref.bytes.data(), h + 112, 16);
}

// 헤더 태그가 덮는 나머지 형식(kind · reserved · 0 채움). 태그가 맞은 뒤에 보므로 실패는 쓴 쪽의 결함뿐이다.
bool authenticatedFieldsOk(const uint8_t* h) {
  if (h[57] < 1 || h[57] > 3 || h[59] != 0) return false;
  for (uint32_t i = 128; i < kHeaderTagOffset; ++i)
    if (h[i] != 0) return false;
  return true;
}

std::FILE* createExclusive(const std::filesystem::path& path) {
#ifdef _WIN32
  // 재생이 쓰는 중인 파일을 읽으므로 읽기 공유를 연다(옛 _wfopen 과 같은 공유).
  HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_NEW,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    const DWORD e = GetLastError();
    if (e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS) throw FileExists("nvrstore: 블록 파일이 이미 있다");
    throw std::runtime_error("nvrstore: 블록 파일을 만들 수 없다(오류 " + std::to_string(e) + ")");
  }
  const int fd = _open_osfhandle(reinterpret_cast<intptr_t>(h), _O_WRONLY | _O_BINARY);
  if (fd == -1) {
    CloseHandle(h);
    throw std::runtime_error("nvrstore: 블록 파일 핸들 변환 실패");
  }
  std::FILE* f = _fdopen(fd, "wb");
  if (f == nullptr) _close(fd);
#else
  const int fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0640);
  if (fd < 0) {
    if (errno == EEXIST) throw FileExists("nvrstore: 블록 파일이 이미 있다");
    throw std::runtime_error("nvrstore: 블록 파일을 만들 수 없다");
  }
  std::FILE* f = fdopen(fd, "wb");
  if (f == nullptr) ::close(fd);
#endif
  if (f == nullptr) throw std::runtime_error("nvrstore: 블록 파일 스트림을 열 수 없다");
  return f;
}

uint32_t dayNumber(int64_t us) { return static_cast<uint32_t>(std::stoul(nvr::dayOf(us))); }

}  // namespace

const char* closeReasonName(CloseReason r) {
  switch (r) {
    case CloseReason::Size: return "size";
    case CloseReason::Duration: return "duration";
    case CloseReason::Day: return "day";
    case CloseReason::ChannelDown: return "channel_down";
    case CloseReason::VolumeSwitch: return "volume_switch";
    case CloseReason::Stop: return "stop";
    case CloseReason::SizeHard: return "size_hard";
  }
  return "stop";
}

namespace detail {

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

void appendRecord(std::vector<uint8_t>& out, kcrypto::AeadContext* file_key, uint8_t domain, uint32_t seq,
                  uint32_t seg_no, RecordType type, uint8_t flags, nvr::Codec codec, nvr::Track track, int64_t ts_us,
                  const uint8_t* payload, size_t n, std::array<uint8_t, 16>* tag) {
  if (n > kMaxPayload) throw std::runtime_error("nvrstore: 레코드 payload 가 16 MiB 를 넘는다");
#ifndef NVR_INSECURE_DEV
  if (file_key == nullptr) throw std::runtime_error("nvrstore: 평문 레코드는 NVR_INSECURE_DEV 빌드만 쓴다");
#endif
  const bool enc = file_key != nullptr;
  if (enc) flags |= kFlagEncrypted;
  if (domain == kDomainRecovery) flags |= kFlagRecovered;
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
    if (tag != nullptr) tag->fill(0);
    return;
  }
  uint8_t nonce[12];
  makeNonce(domain, seq, nonce);
  const kc_rc rc = file_key->seal(nonce, h, kRecordHeaderSize, payload, n, body, body + n);
  if (rc != KC_OK) {
    out.resize(at);
    throw std::runtime_error("nvrstore: 레코드 암호화 실패(rc=" + std::to_string(rc) + ")");
  }
  if (tag != nullptr) std::memcpy(tag->data(), body + n, 16);
}

void appendTail(std::vector<uint8_t>& out, uint64_t file_end_offset) {
  const size_t at = out.size();
  out.resize(at + kTailSize);
  uint8_t* t = out.data() + at;
  put64(t, file_end_offset);
  put32(t + 8, kTailMagic);
  put32(t + 12, nvr::crc32(t, 12));
}

std::string segEndJson(const SegmentSummary& s) {
  nlohmann::json kf = nlohmann::json::array();
  for (const auto& [ts, off] : s.keyframes) kf.push_back(nlohmann::json::array({ts, off}));
  return nlohmann::json{{"seg_no", s.seg_no}, {"start_us", s.start_us}, {"end_us", s.end_us},
                        {"frames", s.frames}, {"bytes", s.bytes},       {"keyframes", std::move(kf)}}
      .dump();
}

int64_t fileEndUs(const std::vector<SegmentSummary>& segments, int64_t created_us) {
  int64_t end_us = segments.empty() ? created_us : segments.front().start_us;
  for (const auto& s : segments) end_us = std::max(end_us, s.end_us);
  return end_us;
}

std::string fileEndJson(const std::vector<SegmentSummary>& segments, int64_t created_us, uint32_t last_seq,
                        const std::string& reason) {
  nlohmann::json segs = nlohmann::json::array();
  const int64_t start_us = segments.empty() ? created_us : segments.front().start_us;
  uint64_t frames = 0, bytes = 0;
  for (const auto& s : segments) {
    nlohmann::json kf = nlohmann::json::array();
    for (const auto& [ts, off] : s.keyframes) kf.push_back(nlohmann::json::array({ts, off}));
    segs.push_back({{"seg_no", s.seg_no},
                    {"offset", s.offset},
                    {"length", s.length},
                    {"start_us", s.start_us},
                    {"end_us", s.end_us},
                    {"frames", s.frames},
                    {"bytes", s.bytes},
                    {"kind", s.kind},
                    {"keyframes", std::move(kf)}});
    frames += s.frames;
    bytes += s.bytes;
  }
  return nlohmann::json{{"v", 2},
                        {"last_seq", last_seq},
                        {"start_us", start_us},
                        {"end_us", fileEndUs(segments, created_us)},
                        {"frames", frames},
                        {"bytes", bytes},
                        {"reason", reason}, {"segments", std::move(segs)}}
      .dump();
}

std::optional<FileEnd> parseFileEnd(const Record& rec) {
  if (rec.type != RecordType::FileEnd) return std::nullopt;
  try {
    const auto j = nlohmann::json::parse(rec.payload.begin(), rec.payload.end());
    if (j.at("v").get<int>() != 2) return std::nullopt;
    FileEnd fe;
    fe.last_seq = j.at("last_seq").get<uint32_t>();
    fe.start_us = j.at("start_us").get<int64_t>();
    fe.end_us = j.at("end_us").get<int64_t>();
    fe.frames = j.at("frames").get<uint32_t>();
    fe.bytes = j.at("bytes").get<uint64_t>();
    fe.reason = j.at("reason").get<std::string>();
    for (const auto& js : j.at("segments")) {
      SegmentSummary s;
      s.seg_no = js.at("seg_no").get<uint32_t>();
      s.offset = js.at("offset").get<uint64_t>();
      s.length = js.at("length").get<uint64_t>();
      s.start_us = js.at("start_us").get<int64_t>();
      s.end_us = js.at("end_us").get<int64_t>();
      s.frames = js.at("frames").get<uint32_t>();
      s.bytes = js.at("bytes").get<uint64_t>();
      s.kind = js.at("kind").get<uint8_t>();
      for (const auto& kf : js.at("keyframes")) s.keyframes.emplace_back(kf.at(0).get<int64_t>(), kf.at(1).get<uint64_t>());
      fe.segments.push_back(std::move(s));
    }
    fe.recovered = (rec.flags & kFlagRecovered) != 0;
    fe.offset = rec.offset;
    fe.tag = rec.tag;
    return fe;
  } catch (const nlohmann::json::exception&) {
    return std::nullopt;
  }
}

uint8_t segBeginKind(const Record& rec) {
  const auto j = nlohmann::json::parse(rec.payload.begin(), rec.payload.end(), nullptr, false);
  if (!j.is_object() || !j.contains("kind") || !j["kind"].is_number_unsigned()) return 1;
  return j["kind"].get<uint8_t>();
}

kcrypto::SecretBytes compatKdk(kcrypto::AeadContext& dek_ctx) {
  // 이 논스는 이 평문(0)에만 쓰여 같은 DEK 면 언제나 같은 암호문이 나온다(키 스트림이 새지 않는다).
  static constexpr uint8_t kNonce[12] = {'N', 'V', 'R', '-', 'C', 'O', 'M', 'P', 'A', 'T', '/', '2'};
  static constexpr char kAad[] = "nvr-rec-file/2/legacy-kdk";
  const uint8_t zero[32] = {};
  kcrypto::SecretBytes kdk(32);
  uint8_t tag[16];
  const kc_rc rc = dek_ctx.seal(kNonce, reinterpret_cast<const uint8_t*>(kAad), sizeof(kAad) - 1, zero, sizeof zero,
                                kdk.data(), tag);
  if (rc != KC_OK) throw std::runtime_error("nvrstore: 옛 어댑터 KDK 유도 실패(rc=" + std::to_string(rc) + ")");
  return kdk;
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

bool truncateFile(std::FILE* f, uint64_t size) {
  if (std::fflush(f) != 0) return false;
#ifdef _WIN32
  return _chsize_s(_fileno(f), static_cast<__int64>(size)) == 0;
#else
  return ftruncate(fileno(f), static_cast<off_t>(size)) == 0;
#endif
}

void syncParentDir([[maybe_unused]] const std::filesystem::path& path) {
#ifndef _WIN32
  const auto dir = path.has_parent_path() ? path.parent_path() : std::filesystem::path(".");
  const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0) throw std::runtime_error("nvrstore: 부모 디렉터리를 열 수 없다");
  const int rc = ::fsync(fd);
  ::close(fd);
  if (rc != 0) throw std::runtime_error("nvrstore: 부모 디렉터리 동기화 실패");
#endif
}

}  // namespace detail

// ---------------------------------------------------------------- BlockWriter

BlockWriter::BlockWriter(const FileHeaderInfo& info, FsyncPolicy fsync)
    : info_(info), fsync_(fsync), last_sync_(std::chrono::steady_clock::now()) {}

std::unique_ptr<BlockWriter> BlockWriter::create(const std::filesystem::path& path, const FileHeaderInfo& info,
                                                 std::shared_ptr<const DataKey> key, FsyncPolicy fsync) {
  std::unique_ptr<BlockWriter> w(new BlockWriter(info, fsync));
  w->info_.key_id = key ? key->key_id : 0;
  w->info_.key_day = key ? key->day : 0;
#ifdef NVR_INSECURE_DEV
  if (!key || key->suite == 0) {
    w->info_.cipher_suite = 0;
    w->createFile(path, nullptr, 0, 0);
    return w;
  }
#endif
  if (!key || key->dek.empty()) throw std::invalid_argument("nvrstore: 파일을 쓸 DEK 가 없다");
  w->info_.cipher_suite = static_cast<uint16_t>(key->suite);
  w->createFile(path, key->dek.data(), key->dek.size(), detail::kKdfKbkdf);
  return w;
}

BlockWriter::BlockWriter(const std::filesystem::path& path, const FileHeaderInfo& info, kcrypto::AeadContext* aead,
                         FsyncPolicy fsync)
    : BlockWriter(info, fsync) {
  // 옛 호출부는 key_day 를 모른다 — 파일 날짜(created_us 의 UTC 날짜)가 곧 DEK 날짜다.
  if (info_.key_day == 0) info_.key_day = dayNumber(info_.created_us);
  if (aead == nullptr) {
#ifdef NVR_INSECURE_DEV
    info_.cipher_suite = 0;
    createFile(path, nullptr, 0, 0);
    return;
#else
    throw std::runtime_error("nvrstore: 평문 .nvb 는 NVR_INSECURE_DEV 빌드만 쓴다");
#endif
  }
  info_.cipher_suite = static_cast<uint16_t>(aead->suite());
  const auto kdk = detail::compatKdk(*aead);
  createFile(path, kdk.data(), kdk.size(), detail::kKdfLegacyCompat);
}

void BlockWriter::createFile(const std::filesystem::path& path, const uint8_t* kdk, size_t kdkn, uint8_t kdf) {
  std::vector<uint8_t> hdr(kFileHeaderSize, 0);
  uint8_t* h = hdr.data();
  std::memcpy(h, kFileMagic, 8);
  put16(h + 8, kFileVersion);
  put16(h + 10, info_.cipher_suite);
  put32(h + 12, kFileHeaderSize);
  std::memcpy(h + 16, info_.camera.bytes.data(), 16);
  put64(h + 32, info_.file_id);
  put64(h + 40, info_.key_id);
  put64(h + 48, static_cast<uint64_t>(info_.created_us));
  h[56] = info_.stream;
  h[57] = static_cast<uint8_t>(info_.kind);
  h[58] = kdf;
  put32(h + 60, info_.key_day);
  std::memcpy(h + 64, info_.node.bytes.data(), 16);
  std::memcpy(h + 112, info_.ref.bytes.data(), 16);
  if (!authenticatedFieldsOk(h)) throw std::invalid_argument("nvrstore: 파일 kind 가 1~3 이 아니다");
  if (kdk != nullptr) {
    // 파일마다 새 salt — file_id 가 겹쳐도(DB 롤백 · 재설치) 파일 키가 달라 논스가 겹치지 않는다.
    if (kc_random(h + 80, 32) != KC_OK) throw std::runtime_error("nvrstore: file_salt 난수 실패");
    file_key_ = deriveFileKey(info_.cipher_suite, kdk, kdkn, h);
    if (headerTag(*file_key_, h, h + kHeaderTagOffset) != KC_OK)
      throw std::runtime_error("nvrstore: 헤더 태그 계산 실패");
  } else {
#ifdef NVR_INSECURE_DEV
    plainTag(h, h + kHeaderTagOffset);
#endif
  }

  if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
  f_ = createExclusive(path);
  // 자체 64 KiB 버퍼를 쓰므로 CRT 버퍼는 끈다(두 번 복사하지 않게).
  std::setvbuf(f_, nullptr, _IONBF, 0);
  buf_.reserve(kWriteBufferSize * 2);
  buf_ = std::move(hdr);
  size_ = kFileHeaderSize;
  try {
    // 헤더는 바로 내보내 peekHeader 가 첫 세그먼트 전에도 key_id 를 읽게 한다.
    flushBuffer();
    if (fsync_ != FsyncPolicy::None) {
      syncToDisk(std::chrono::steady_clock::now());
      detail::syncParentDir(path);
    }
  } catch (...) {
    // 아무도 가리키지 않는 반쪽 파일이다 — 지워도 덮어쓰기가 아니다(번호는 호출자가 건너뛴다).
    std::fclose(f_);
    f_ = nullptr;
    std::error_code ec;
    std::filesystem::remove(path, ec);
    throw;
  }
}

void BlockWriter::abandon() {
  if (f_ == nullptr) return;
  buf_.clear();
  std::fclose(f_);
  f_ = nullptr;
}

BlockWriter::~BlockWriter() {
  if (f_ == nullptr) return;
  try {
    close(CloseReason::Stop);
  } catch (...) {
  }
  if (f_ != nullptr) std::fclose(f_);
}

uint64_t BlockWriter::appendRecord(RecordType type, uint8_t flags, nvr::Codec codec, nvr::Track track, int64_t ts_us,
                                   uint32_t seg_no, const uint8_t* payload, size_t n, std::array<uint8_t, 16>* tag) {
  if (f_ == nullptr) throw std::runtime_error("nvrstore: 닫힌 블록 파일");
  const uint64_t offset = size_;
  const size_t before = buf_.size();
  detail::appendRecord(buf_, file_key_.get(), detail::kDomainWriter, seq_, seg_no, type, flags, codec, track, ts_us,
                       payload, n, tag);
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
  seg_.kind = info.kind;
  seg_codec_ = info.codec;
  const std::string js = nlohmann::json{{"seg_no", seg_.seg_no},
                                        {"start_us", info.start_us},
                                        {"codec", nvr::codecName(info.codec)},
                                        {"width", info.width},
                                        {"height", info.height},
                                        {"fps", info.fps},
                                        {"params", nvr::base64Encode(info.params)},
                                        {"kind", info.kind}}
                             .dump();
  seg_.offset = appendRecord(RecordType::SegBegin, 0, info.codec, nvr::Track::Video, info.start_us, seg_.seg_no,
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
  if (frame.clock_unsynced) flags |= kFlagClockUnsynced;
  const uint64_t offset = appendRecord(RecordType::Frame, flags, frame.codec, frame.track, frame.ts_us, seg_.seg_no,
                                       frame.data.data(), frame.data.size());
  ++seg_.frames;
  seg_.bytes += frame.data.size();
  seg_.end_us = std::max(seg_.end_us, frame.ts_us);
  if (frame.key) seg_.keyframes.emplace_back(frame.ts_us, offset);
  last_frame_us_ = frame.ts_us;
  tick(std::chrono::steady_clock::now());
  return RecordLocation{info_.file_id, offset, static_cast<uint32_t>(size_ - offset)};
}

void BlockWriter::tick(std::chrono::steady_clock::time_point now) {
  if (f_ == nullptr || fsync_ == FsyncPolicy::None || size_ == synced_size_) return;
  const auto limit = fsync_ == FsyncPolicy::Second ? std::chrono::seconds(1) : kSyncInterval;
  if (now - last_sync_ >= limit) syncToDisk(now);
}

SegmentSummary BlockWriter::endSegment() {
  if (!in_segment_) throw std::runtime_error("nvrstore: 열린 세그먼트가 없다");
  const std::string js = detail::segEndJson(seg_);
  appendRecord(RecordType::SegEnd, 0, seg_codec_, nvr::Track::Video, seg_.end_us, seg_.seg_no,
               reinterpret_cast<const uint8_t*>(js.data()), js.size());
  seg_.length = size_ - seg_.offset;
  in_segment_ = false;
  segments_.push_back(seg_);
  flushBuffer();
  if (fsync_ == FsyncPolicy::Segment) syncToDisk(std::chrono::steady_clock::now());
  return std::move(seg_);
}

FileSummary BlockWriter::close(CloseReason reason) {
  if (f_ == nullptr) throw std::runtime_error("nvrstore: 이미 닫힌 블록 파일");
  if (in_segment_) endSegment();
  FileSummary sum;
  sum.last_seq = seq_;  // FILE_END 자신의 seq
  const std::string js = detail::fileEndJson(segments_, info_.created_us, sum.last_seq, closeReasonName(reason));
  const uint64_t fe = appendRecord(RecordType::FileEnd, 0, nvr::Codec::META, nvr::Track::Metadata,
                                   detail::fileEndUs(segments_, info_.created_us),
                                   next_seg_no_, reinterpret_cast<const uint8_t*>(js.data()), js.size(),
                                   &sum.file_end_tag);
  detail::appendTail(buf_, fe);
  size_ += kTailSize;
  flushBuffer();
  if (fsync_ != FsyncPolicy::None) syncToDisk(std::chrono::steady_clock::now());
  const int rc = std::fclose(f_);
  f_ = nullptr;
  if (rc != 0) throw std::runtime_error("nvrstore: 블록 파일 닫기 실패");
  sum.size = size_;
  return sum;
}

void BlockWriter::flushBuffer() {
  if (buf_.empty()) return;
  if (!detail::writeAll(f_, buf_.data(), buf_.size()) || std::fflush(f_) != 0)
    throw std::runtime_error("nvrstore: 블록 파일 쓰기 실패");
  buf_.clear();
}

void BlockWriter::syncToDisk(std::chrono::steady_clock::time_point now) {
  flushBuffer();
  if (!detail::syncFile(f_)) throw std::runtime_error("nvrstore: 블록 파일 동기화 실패");
  synced_size_ = size_;
  durable_us_ = last_frame_us_;
  last_sync_ = now;
}

// ---------------------------------------------------------------- BlockReader

void BlockReader::openFile(const std::filesystem::path& path, uint8_t h[kFileHeaderSize]) {
  f_ = detail::openFile(path, "rb");
  if (f_ == nullptr) throw std::runtime_error("nvrstore: 블록 파일을 열 수 없다");
  std::setvbuf(f_, nullptr, _IOFBF, kWriteBufferSize);
  if (std::fread(h, 1, kFileHeaderSize, f_) != kFileHeaderSize) throw BadHeader("nvrstore: .nvb 헤더가 잘렸다");
  file_pos_ = kFileHeaderSize;
}

std::unique_ptr<BlockReader> BlockReader::open(const std::filesystem::path& path, const KeyResolver& resolver) {
  std::unique_ptr<BlockReader> r(new BlockReader());
  uint8_t h[kFileHeaderSize];
  r->openFile(path, h);
  parseHeader(h, r->header_);
  if (r->header_.cipher_suite != 0) {
    const auto key = resolver ? resolver(r->header_.key_id) : nullptr;
    if (!key || key->dek.empty()) throw KeyMissing("nvrstore: DEK 가 없다(key_id " + std::to_string(r->header_.key_id) + ")");
    const auto suite = static_cast<kc_suite>(r->header_.cipher_suite);
    if (h[58] == detail::kKdfLegacyCompat) {
      kcrypto::AeadContext dek_ctx(suite, key->dek.data());
      const auto kdk = detail::compatKdk(dek_ctx);
      r->file_key_ = deriveFileKey(suite, kdk.data(), kdk.size(), h);
    } else {
      r->file_key_ = deriveFileKey(suite, key->dek.data(), key->dek.size(), h);
    }
  }
  if (!headerTagOk(r->file_key_.get(), h)) throw HeaderAuthFailed("nvrstore: 헤더 태그가 맞지 않는다");
  if (!authenticatedFieldsOk(h)) throw BadHeader("nvrstore: 헤더의 kind · reserved · 0 채움이 틀리다");
  r->header_ok_ = true;
  return r;
}

BlockReader::BlockReader(const std::filesystem::path& path, kcrypto::AeadContext* aead) : BlockReader() {
  legacy_ = true;
  uint8_t h[kFileHeaderSize];
  openFile(path, h);
  parseHeader(h, header_);
  // DEK 로 쓴 파일(kdf 1)은 원 DEK 가 없어 열 수 없다 — header_ok_ false, 레코드는 AuthFailed 가 된다.
  if (header_.cipher_suite != 0 && aead != nullptr && h[58] == detail::kKdfLegacyCompat) {
    const auto kdk = detail::compatKdk(*aead);
    file_key_ = deriveFileKey(header_.cipher_suite, kdk.data(), kdk.size(), h);
  }
  if (header_.cipher_suite == 0 || file_key_) header_ok_ = headerTagOk(file_key_.get(), h) && authenticatedFieldsOk(h);
}

BlockReader::~BlockReader() {
  if (f_ != nullptr) std::fclose(f_);
}

std::optional<FileHeaderInfo> BlockReader::peekHeader(const std::filesystem::path& path) {
  std::FILE* f = detail::openFile(path, "rb");
  if (f == nullptr) return std::nullopt;
  uint8_t h[kFileHeaderSize];
  const bool got = std::fread(h, 1, sizeof h, f) == sizeof h;
  std::fclose(f);
  if (!got) return std::nullopt;
  FileHeaderInfo info;
  try {
    parseHeader(h, info);
  } catch (const BadHeader&) {
    return std::nullopt;
  }
  return info;
}

bool BlockReader::seekTo(uint64_t offset) {
  if (file_pos_ == offset) return true;
  if (NVR_FSEEK(f_, static_cast<int64_t>(offset), SEEK_SET) != 0) return false;
  file_pos_ = offset;
  return true;
}

bool BlockReader::tailOk(uint64_t file_end_offset, uint64_t file_end_at) {
  uint8_t t[kTailSize + 1];
  if (!seekTo(file_end_at)) return false;
  std::clearerr(f_);
  const size_t got = std::fread(t, 1, sizeof t, f_);
  file_pos_ += got;
  return got == kTailSize && get64(t) == file_end_offset && get32(t + 8) == kTailMagic &&
         get32(t + 12) == nvr::crc32(t, 12);
}

ReadStatus BlockReader::read(uint64_t offset, Record& rec) {
  if (offset >= end_at_) return ReadStatus::End;
  if (!seekTo(offset)) return ReadStatus::Eof;
  // 쓰는 중인 파일을 따라 읽을 수 있게 앞선 EOF 표시를 지운다.
  std::clearerr(f_);
  uint8_t h[kRecordHeaderSize];
  size_t got = std::fread(h, 1, sizeof h, f_);
  file_pos_ += got;
  if (got == 0) return ReadStatus::Eof;
  if (got < sizeof h) return ReadStatus::Truncated;
  if (get32(h) != kRecordMagic || get32(h + 28) != nvr::crc32(h, 28) || h[4] < 1 || h[4] > 4 || (h[5] & 0xC0) != 0)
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
  rec.tag.fill(0);

  std::vector<uint8_t> body(static_cast<size_t>(len) + (enc ? kTagSize : 0));
  got = std::fread(body.data(), 1, body.size(), f_);
  file_pos_ += got;
  if (got < body.size()) return ReadStatus::Truncated;
  pos_ = offset + rec.length;

  // 암호 파일인데 ENCRYPTED 가 빠진 레코드는 평문으로 바꿔치운 것이다(다운그레이드 공격).
  if (header_.cipher_suite != 0 && !enc) return ReadStatus::Downgrade;
  if (enc) {
    if (!file_key_) return ReadStatus::AuthFailed;
    uint8_t nonce[12];
    makeNonce((rec.flags & kFlagRecovered) ? detail::kDomainRecovery : detail::kDomainWriter, rec.seq, nonce);
    // 제자리 복호화 — 태그는 암호문 뒤에 그대로 남는다.
    if (file_key_->open(nonce, h, kRecordHeaderSize, body.data(), len, body.data(), body.data() + len) != KC_OK)
      return ReadStatus::AuthFailed;
    std::memcpy(rec.tag.data(), body.data() + len, kTagSize);
    body.resize(len);
  }
  rec.payload = std::move(body);
  if (rec.type == RecordType::FileEnd) {
    end_at_ = pos_;
    if (!tailOk(offset, pos_)) return ReadStatus::BadTail;
  }
  return ReadStatus::Ok;
}

ReadStatus BlockReader::readRecordAt(uint64_t offset, Record& rec) {
  const ReadStatus st = read(offset, rec);
  if (!legacy_) return st;
  switch (st) {
    case ReadStatus::Ok: return rec.type == RecordType::FileEnd ? ReadStatus::Eof : ReadStatus::Ok;
    case ReadStatus::End: return ReadStatus::Eof;
    case ReadStatus::Downgrade: return ReadStatus::AuthFailed;
    case ReadStatus::BadTail: return ReadStatus::BadHeader;
    default: return st;
  }
}

ReadStatus BlockReader::nextRecord(Record& rec) { return readRecordAt(pos_, rec); }

std::optional<FileEnd> BlockReader::readFileEnd() {
  if (NVR_FSEEK(f_, 0, SEEK_END) != 0) return std::nullopt;
  const int64_t size = NVR_FTELL(f_);
  file_pos_ = static_cast<uint64_t>(size);
  if (size < static_cast<int64_t>(kFileHeaderSize + kRecordHeaderSize + kTailSize)) return std::nullopt;
  const uint64_t tail_at = static_cast<uint64_t>(size) - kTailSize;
  uint8_t t[kTailSize];
  if (!seekTo(tail_at)) return std::nullopt;
  std::clearerr(f_);
  const size_t got = std::fread(t, 1, sizeof t, f_);
  file_pos_ += got;
  if (got != kTailSize || get32(t + 8) != kTailMagic || get32(t + 12) != nvr::crc32(t, 12)) return std::nullopt;
  const uint64_t fe = get64(t);
  if (fe < kFileHeaderSize || fe >= tail_at) return std::nullopt;
  Record rec;
  const uint64_t keep = pos_;  // 차례 읽기 커서는 건드리지 않는다
  const ReadStatus st = read(fe, rec);
  pos_ = keep;
  if (st != ReadStatus::Ok || rec.type != RecordType::FileEnd || rec.offset + rec.length != tail_at) return std::nullopt;
  return detail::parseFileEnd(rec);
}

}  // namespace nvr::store
