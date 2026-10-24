#pragma once
// 비정상 종료로 닫히지 않은 .nvb 파일 복구(서버 시작 때 마지막 열린 파일에 FILE_END 를 덧붙여 닫는다).
#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "nvrstore/block.h"

namespace nvr::store {

struct RecoveryResult {
  uint64_t valid_end = 0;  // 복구 뒤 파일 크기(덧붙인 SEG_END · FILE_END · Tail 포함)
  std::vector<SegmentSummary> segments;  // from_offset 이후에 시작하는 세그먼트(복구가 닫은 세그먼트 포함)
  uint32_t auth_failed = 0;  // 인증 실패 · Downgrade 레코드 수(손상 — 정상 종료의 결과가 아니다)
  uint32_t seq_gaps = 0;     // seq 가 0 부터 1씩 이어지지 않은 곳(손상)
  bool truncated = false;    // 마지막 정상 레코드 뒤를 잘라 냈다
  uint64_t truncated_bytes = 0;  // 감사 rec.recover 용
  bool closed = false;       // 이미 FILE_END · Tail 이 정상이라 고치지 않았다
  uint32_t last_seq = 0;     // FILE_END 의 seq
  std::array<uint8_t, 16> file_end_tag{};
};

// 헤더 태그를 검증하고(틀리면 HeaderAuthFailed · KeyMissing 등 BlockReader::open 의 예외 — 파일은 건드리지 않는다)
// 처음부터 레코드를 차례로 인증한다. 마지막 정상 레코드 뒤를 잘라 내고 fsync 한 뒤, 열린 세그먼트가 있으면 SEG_END,
// 그리고 FILE_END(reason "recovered")를 논스 영역 1 · flags.RECOVERED 로 덧붙이고 Tail 을 쓴 다음 fsync 한다.
// 덧붙이는 내용은 남은 정상 레코드만으로 정해진다 — 중간에 끊겨 다시 돌아도 같은 바이트가 나온다.
// FILE_END 는 Tail 까지 맞아야 닫힌 것으로 본다(Tail 이 틀리면 FILE_END 도 잘라 내고 다시 닫는다).
// from_offset 은 돌려줄 segments 만 고른다(FILE_END 의 세그먼트 표는 파일 전체로 만든다).
RecoveryResult recoverFile(const std::filesystem::path& path, const KeyResolver& resolver,
                           uint64_t from_offset = kFileHeaderSize);

// 옛 API(호출부가 새 API 로 옮겨 가면 지운다): 옛 BlockWriter 어댑터가 쓴 파일을 DEK 컨텍스트로 복구한다. truncate 가 false 면 파일을 고치지 않고
// 결과만 돌려준다(valid_end = 마지막 정상 레코드 끝). 헤더 태그가 맞지 않거나 키가 없으면 std::runtime_error.
[[deprecated("recoverFile(path, KeyResolver, from_offset) 을 쓴다")]]
RecoveryResult recoverFile(const std::filesystem::path& path, kcrypto::AeadContext* aead,
                           uint64_t from_offset = kFileHeaderSize, bool truncate = true);

}  // namespace nvr::store
