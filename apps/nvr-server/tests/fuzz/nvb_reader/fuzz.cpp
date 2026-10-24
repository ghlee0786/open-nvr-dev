// .nvb 헤더 · 레코드 읽기(공개 BlockReader, PRD R2.2 · R23) — 디스크의 변조 가능한 파일.
// 입력 = 파일 전체. 임시 파일로 써서 고정 키(fuzz_key.h)로 연다 — 씨앗이 같은 키로 만들어져 있어 헤더 태그를 통과한
// 뒤의 레코드 경로(magic · CRC · 길이 · 태그 · FILE_END · Tail)가 변이를 받는다.
#include <kcrypto/kcrypto.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <random>
#include <string>

#include "fuzz_key.h"

using namespace nvr::store;

namespace {

// 병렬 퍼징(-jobs)의 다른 프로세스와 겹치지 않는 임시 파일. 끝날 때 지운다.
struct TempFile {
  std::filesystem::path path;
  TempFile() {
    std::random_device rd;
    path = std::filesystem::temp_directory_path() / ("nvr_fuzz_nvb_" + std::to_string(rd()) + std::to_string(rd()) + ".nvb");
  }
  ~TempFile() {
    std::error_code ec;
    std::filesystem::remove(path, ec);
  }
};

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  static const bool inited = kc_init() == KC_OK;
  if (!inited) std::abort();
  static const auto key = nvr_fuzz::fixedKey();
  static const KeyResolver resolver = [](uint64_t id) { return id == nvr_fuzz::kKeyId ? key : nullptr; };
  static TempFile tmp;

  std::FILE* f = std::fopen(tmp.path.string().c_str(), "wb");
  if (!f) std::abort();
  if (size) std::fwrite(data, 1, size, f);
  std::fclose(f);

  (void)BlockReader::peekHeader(tmp.path);
  try {
    auto reader = BlockReader::open(tmp.path, resolver);
    Record rec;
    // AuthFailed · Downgrade 는 다음 레코드로 넘어가므로 횟수로 끊는다(입력 크기 / 최소 레코드 48 B 보다 많이 돌 수 없다).
    for (size_t i = 0; i <= size / (kRecordHeaderSize + kTagSize) + 1; ++i) {
      auto st = reader->nextRecord(rec);
      if (st != ReadStatus::Ok && st != ReadStatus::AuthFailed && st != ReadStatus::Downgrade) break;
      if (rec.payload.size() > kMaxPayload) std::abort();
    }
    (void)reader->readFileEnd();
    (void)reader->readRecordAt(kFileHeaderSize, rec);
  } catch (const std::exception&) {
    // 헤더가 틀리면(BadHeader · HeaderAuthFailed · KeyMissing …) 여는 단계에서 거절된다 — 정상 경로다.
  }
  return 0;
}
