#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace nvr {

// 표준 알파벳 · '=' 채움(RFC 4648 §4)
std::string base64Encode(std::span<const uint8_t> data);
std::string base64Encode(std::string_view data);
// 공백 · 줄바꿈은 건너뛴다. 채움은 있어도 없어도 된다. 그 밖의 잘못된 입력은 nullopt.
std::optional<std::vector<uint8_t>> base64Decode(std::string_view s);

// 소문자 hex
std::string hexEncode(std::span<const uint8_t> data);
std::optional<std::vector<uint8_t>> hexDecode(std::string_view s);

// IEEE 802.3 (반사 다항식 0xEDB88320) — zlib crc32(init, p, n) 과 같다. 이어 계산할 때 앞 결과를 init 으로 준다.
uint32_t crc32(const uint8_t* p, size_t n, uint32_t init = 0);

}  // namespace nvr
