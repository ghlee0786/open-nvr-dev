#pragma once
// MD5 · SHA-1 — 프로토콜 호환 전용(RTSP Digest 인증의 MD5, ONVIF WS-Security UsernameToken 의 SHA-1).
// 둘 다 깨진 해시이므로 데이터 보호 · 무결성 · 키 유도에 쓰지 않는다. 암호 연산은 kcrypto C API 로만 한다(PRD R1.1).
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace nvr {

std::array<uint8_t, 16> md5(const uint8_t* p, size_t n);
std::array<uint8_t, 16> md5(std::string_view s);
// 소문자 hex 32자(RTSP Digest response 계산용)
std::string md5Hex(std::string_view s);

std::array<uint8_t, 20> sha1(const uint8_t* p, size_t n);
std::array<uint8_t, 20> sha1(std::string_view s);

}  // namespace nvr
