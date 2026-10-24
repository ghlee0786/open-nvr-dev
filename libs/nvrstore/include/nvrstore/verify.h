#pragma once
// .nvb 무결성 검증기(PRD R2.7). 반출(nvr-export · R16) · 재구축 · 관리자 검증이 같은 함수를 쓴다.
#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "nvrstore/block.h"

namespace nvr::store {

// R2.7 판정 표. 반출 보고의 종료 코드: Ok · OkOpen · Recovered = 0, Incomplete · Tampered = 3, KeyMissing = 1.
enum class Verdict { Ok, OkOpen, Recovered, Incomplete, Tampered, KeyMissing };
// "ok" · "ok_open" · "recovered" · "incomplete" · "tampered" · "key_missing"
const char* verdictName(Verdict v);

// 파일 밖 앵커. 닫힌 파일은 감사 행 rec.file_close{last_seq, file_end_tag}, 열린 파일은 Recorder 의 메모리 상태
// (현재 last_seq · durable 오프셋). recindex.db 는 캐시라 앵커로 쓰지 않는다.
struct FileAnchor {
  bool open = false;
  uint32_t last_seq = 0;
  std::array<uint8_t, 16> file_end_tag{};  // 닫힌 파일만
  uint64_t durable_offset = 0;             // 열린 파일만
};

struct VerifyReport {
  Verdict verdict = Verdict::Tampered;
  uint32_t records = 0;  // 인증된 레코드 수
  uint32_t auth_failed = 0, downgrade = 0, seq_gaps = 0, pairing_errors = 0;
  bool header_ok = false;    // 헤더 형식 · 태그 정상
  bool file_end_ok = false;  // FILE_END 인증 · Tail 정상
  uint32_t last_seq = 0;     // 마지막 인증 레코드의 seq
  uint64_t valid_end = 0;    // 마지막 인증 레코드의 끝(Tail 제외)
  std::vector<std::string> issues;  // 사람이 읽는 사유(반출 보고에 그대로 싣는다)
};

// 읽는 순서는 파일 안의 레코드 순서(seq)다. anchor 가 nullptr 이면 앵커 대조를 하지 않는다(FILE_END 가 없으면 incomplete).
VerifyReport verifyFile(const std::filesystem::path& path, const KeyResolver& resolver, const FileAnchor* anchor);

}  // namespace nvr::store
