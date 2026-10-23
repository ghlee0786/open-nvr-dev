#pragma once
#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace nvr {

struct Uuid {
  std::array<uint8_t, 16> bytes{};

  // 버전 4(무작위) UUID. 식별자일 뿐 비밀이 아니므로 kcrypto 를 쓰지 않는다.
  static Uuid generate();
  // 8-4-4-4-12 형식(대소문자 무관)만 받는다.
  static std::optional<Uuid> parse(std::string_view s);
  // 소문자 8-4-4-4-12
  std::string str() const;
  bool isNil() const;

  friend auto operator<=>(const Uuid&, const Uuid&) = default;
};

}  // namespace nvr
