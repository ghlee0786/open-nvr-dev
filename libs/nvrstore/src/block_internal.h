#pragma once
// BlockWriter 와 recoverFile 이 함께 쓰는 레코드 인코딩 · 파일 도구(nvrstore 내부 전용).
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "nvrstore/block.h"

namespace nvr::store::detail {

// 헤더(32B) + payload(ENCRYPTED 면 암호문) + tag 를 out 끝에 덧붙인다. aead 가 nullptr 이면 평문.
void appendRecord(std::vector<uint8_t>& out, kcrypto::AeadContext* aead, uint64_t file_id, uint32_t seq,
                  uint32_t seg_no, RecordType type, uint8_t flags, nvr::Codec codec, nvr::Track track, int64_t ts_us,
                  const uint8_t* payload, size_t n);

// SEG_END payload(PRD R2.2 JSON)
std::string segEndJson(const SegmentSummary& s);

// Windows 는 한글 경로 때문에 _wfopen 을 쓴다. 실패하면 nullptr.
std::FILE* openFile(const std::filesystem::path& path, const char* mode);
bool writeAll(std::FILE* f, const uint8_t* p, size_t n);
// OS 버퍼까지 디스크로(fdatasync · Windows 는 FlushFileBuffers).
bool syncFile(std::FILE* f);

}  // namespace nvr::store::detail
