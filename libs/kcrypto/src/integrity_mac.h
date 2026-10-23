// 모듈 바이너리 무결성 측정(HMAC-SHA256) — 공유 라이브러리와 빌드 도구가 함께 쓴다.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace kcrypto::internal {

// 파일 전체의 HMAC-SHA256(고정 공개 키). 읽기 실패면 false.
bool fileHmacSha256(const std::filesystem::path& file, uint8_t out[32]);
std::string toHex(const uint8_t* p, size_t n);

}  // namespace kcrypto::internal
