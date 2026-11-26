#pragma once
// BlockWriter · BlockReader · 검증기 · recoverFile 이 함께 쓰는 레코드 인코딩 · 파일 도구(nvrstore 내부 전용).
#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "nvrstore/block.h"

namespace nvr::store::detail {

inline constexpr uint8_t kKdfKbkdf = 1;
// 옛 BlockWriter(AeadContext*) 어댑터가 쓴 파일: KDK = compatKdk(DEK 컨텍스트)(PRD R2.2 kdf 0x80). 녹화기 v2(S5) 전의 판이
// 쓴 녹화가 디스크에 남아 있다 — 쓰기 생성자는 지워도 읽기 갈래(BlockReader::open)와 compatKdk 는 마지막 0x80 파일이 보존
// 기간 · 증거 잠금에서 풀릴 때까지 지우지 않는다(결정 R 2 추천안, U-004). 지키는 시험: tests/legacy_kdf_test.cpp.
inline constexpr uint8_t kKdfLegacyCompat = 0x80;
inline constexpr char kFileKeyLabel[] = "nvr-rec-file/2";
// 논스 영역: 0 = BlockWriter · 1 = 복구가 덧붙인 레코드 · 2 = 헤더 태그
inline constexpr uint8_t kDomainWriter = 0, kDomainRecovery = 1, kDomainHeader = 2;

// 헤더(32B) + payload(ENCRYPTED 면 암호문) + tag 를 out 끝에 덧붙인다. file_key 가 nullptr 이면 평문(NVR_INSECURE_DEV 빌드만,
// 아니면 std::runtime_error). domain 1 이면 flags 에 RECOVERED 를 더한다. 쓴 태그(평문이면 0)를 tag 에 돌려준다.
void appendRecord(std::vector<uint8_t>& out, kcrypto::AeadContext* file_key, uint8_t domain, uint32_t seq,
                  uint32_t seg_no, RecordType type, uint8_t flags, nvr::Codec codec, nvr::Track track, int64_t ts_us,
                  const uint8_t* payload, size_t n, std::array<uint8_t, 16>* tag = nullptr);
// FILE_END 레코드 바로 뒤의 Tail 16B 를 out 끝에 덧붙인다.
void appendTail(std::vector<uint8_t>& out, uint64_t file_end_offset);

// SEG_END · FILE_END payload(JSON). FILE_END 의 start_us · end_us · frames · bytes 는 segments 에서
// 계산한다(세그먼트가 없으면 created_us) — 복구가 같은 식으로 결정적인 FILE_END 를 만든다.
std::string segEndJson(const SegmentSummary& s);
// FILE_END 레코드의 ts_us · payload end_us(세그먼트 end_us 의 최댓값, 없으면 created_us).
int64_t fileEndUs(const std::vector<SegmentSummary>& segments, int64_t created_us);
std::string fileEndJson(const std::vector<SegmentSummary>& segments, int64_t created_us, uint32_t last_seq,
                        const std::string& reason);
// FILE_END 레코드(평문 payload)를 푼다. 형식이 틀리면 nullopt.
std::optional<FileEnd> parseFileEnd(const Record& rec);
// SEG_BEGIN payload 의 kind(없거나 틀리면 1).
uint8_t segBeginKind(const Record& rec);

struct ReaderAccess {
  // 파일 키 컨텍스트(복구 레코드를 같은 키로 봉인한다). 평문 파일이면 nullptr.
  static kcrypto::AeadContext* fileKey(BlockReader& r) { return r.file_key_.get(); }
  // 옛 생성자로 연 리더도 v2 상태(FILE_END · End · Downgrade · BadTail)를 그대로 돌려주게 한다.
  static void useV2Status(BlockReader& r) { r.legacy_ = false; }
};

// 옛 어댑터의 KDK(32B): DEK 컨텍스트로 고정 논스 · 0 평문을 봉인한 암호문. 원 DEK 가 없어도 같은 DEK 면 같은 값이다.
kcrypto::SecretBytes compatKdk(kcrypto::AeadContext& dek_ctx);

// Windows 는 한글 경로 때문에 _wfopen 을 쓴다. 실패하면 nullptr.
std::FILE* openFile(const std::filesystem::path& path, const char* mode);
bool writeAll(std::FILE* f, const uint8_t* p, size_t n);
// OS 버퍼까지 디스크로(fdatasync · Windows 는 FlushFileBuffers).
bool syncFile(std::FILE* f);
// 열린 파일을 size 로 자른다.
bool truncateFile(std::FILE* f, uint64_t size);
// 부모 디렉터리 fsync(Linux — 새 파일 · 이름 항목을 디스크에). Windows 는 할 일이 없다.
void syncParentDir(const std::filesystem::path& path);

uint32_t get32(const uint8_t* p);
uint64_t get64(const uint8_t* p);

}  // namespace nvr::store::detail
