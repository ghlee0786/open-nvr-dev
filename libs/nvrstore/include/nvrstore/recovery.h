#pragma once
// 잘린 · 닫히지 않은 .nvb 파일 복구 스캔(PRD R2.2 "복구 스캔", 계약 4).
#include <cstdint>
#include <filesystem>
#include <vector>

#include "nvrstore/block.h"

namespace nvr::store {

struct RecoveryResult {
  uint64_t valid_end = 0;  // 복구 뒤 정상 데이터의 끝(덧붙인 SEG_END 포함)
  std::vector<SegmentSummary> segments;
  uint32_t auth_failed = 0;
  bool truncated = false;  // valid_end 뒤에 깨진 데이터가 있었다
};

// from_offset 부터 헤더 CRC → 태그 검증으로 훑는다. truncate 면 끝의 깨진 레코드를 잘라 내고,
// SEG_END 가 없는 마지막 세그먼트를 마지막 정상 프레임으로 닫아 SEG_END 를 덧붙인다.
// truncate 가 false 면 파일을 고치지 않고 결과만 돌려준다.
// 돌려주는 segments 는 from_offset 이후의 전체 세그먼트이다.
// 키가 맞지 않으면(header_mac 불일치 · 암호 파일인데 aead 없음) 파일을 지우지 않도록 std::runtime_error 를 던진다.
RecoveryResult recoverFile(const std::filesystem::path& path, kcrypto::AeadContext* aead,
                           uint64_t from_offset = kFileHeaderSize, bool truncate = true);

}  // namespace nvr::store
