#include "media/ticket.h"

#include <kcrypto/kcrypto.h>

#include <array>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "auth/audit_log.h"
#include "nvrcore/encoding.h"

namespace nvr::server::media {

namespace {

constexpr const char* kKeyName = "media.ticket_key";
constexpr const char* kKeyAad = "nvr-ticket-key";

// RFC 4648 §5(채움 없음)
std::string b64url(std::span<const uint8_t> data) {
  std::string s = nvr::base64Encode(data);
  while (!s.empty() && s.back() == '=') s.pop_back();
  for (char& c : s) c = c == '+' ? '-' : c == '/' ? '_' : c;
  return s;
}

std::optional<std::vector<uint8_t>> unb64url(std::string_view in) {
  std::string s(in);
  for (char& c : s) {
    if (c == '+' || c == '/' || c == '=') return std::nullopt;  // 표준 알파벳 섞임은 거절
    c = c == '-' ? '+' : c == '_' ? '/' : c;
  }
  while (s.size() % 4) s.push_back('=');
  auto out = nvr::base64Decode(s);
  // 정규형만 받는다 — 마지막 글자의 버려지는 비트만 바꾼 변형이 같은 바이트로 풀려 통과하지 않게
  if (out && b64url(*out) != in) return std::nullopt;
  return out;
}

std::array<uint8_t, 32> mac(std::span<const uint8_t> key, std::string_view msg) {
  std::array<uint8_t, 32> out{};
  if (auth::cryptoCheck("mac", kc_hmac_sha256(key.data(), key.size(), reinterpret_cast<const uint8_t*>(msg.data()),
                                               msg.size(), out.data())) != KC_OK)
    throw std::runtime_error("미디어 티켓: HMAC 계산 실패(암호 모듈 상태 확인)");
  return out;
}

void setError(std::string* error, const char* code) {
  if (error) *error = code;
}

}  // namespace

std::string issueTicket(const MediaTicket& t, std::span<const uint8_t> key) {
  const std::string body = nlohmann::json{{"u", t.user},       {"sid", t.session}, {"cam", t.camera},  {"ops", t.ops},
                                          {"from", t.from_us}, {"to", t.to_us},    {"exp", t.exp_us},  {"rv", t.rv}}
                               .dump();
  const std::string head = b64url({reinterpret_cast<const uint8_t*>(body.data()), body.size()});
  const auto sig = mac(key, head);
  return head + "." + b64url(sig);
}

std::optional<MediaTicket> verifyTicket(std::string_view ticket, std::span<const uint8_t> key, int64_t now_us,
                                        std::string* error) {
  const size_t dot = ticket.find('.');
  if (dot == std::string_view::npos || dot == 0) return setError(error, "malformed"), std::nullopt;
  const std::string_view head = ticket.substr(0, dot);
  const auto sig = unb64url(ticket.substr(dot + 1));
  if (!sig || sig->size() != 32) return setError(error, "malformed"), std::nullopt;
  const auto expect = mac(key, head);
  uint8_t diff = 0;  // 상수 시간 비교
  for (size_t i = 0; i < 32; ++i) diff |= static_cast<uint8_t>(expect[i] ^ (*sig)[i]);
  if (diff) return setError(error, "bad_signature"), std::nullopt;
  const auto body = unb64url(head);
  if (!body) return setError(error, "malformed"), std::nullopt;
  const auto j = nlohmann::json::parse(body->begin(), body->end(), nullptr, false);
  MediaTicket t;
  try {
    t.user = j.at("u").get<std::string>();
    t.camera = j.at("cam").get<std::string>();
    t.ops = j.at("ops").get<uint32_t>();
    t.from_us = j.at("from").get<int64_t>();
    t.to_us = j.at("to").get<int64_t>();
    t.exp_us = j.at("exp").get<int64_t>();
  } catch (const nlohmann::json::exception&) {
    return setError(error, "malformed"), std::nullopt;
  }
  if (const auto sid = j.find("sid"); sid != j.end() && sid->is_string()) t.session = sid->get<std::string>();
  if (const auto rv = j.find("rv"); rv != j.end() && rv->is_number_integer()) t.rv = rv->get<int64_t>();
  if (t.session.empty()) return setError(error, "no_session"), std::nullopt;
  if (now_us >= t.exp_us) return setError(error, "expired"), std::nullopt;
  return t;
}

std::vector<uint8_t> DbTicketKeys::current() {
  std::lock_guard lk(mu_);
  if (!cached_.empty()) return cached_;
  const auto stored = db_.localGet(kKeyName);
  if (!stored.empty()) {
    auto sealed = nvr::base64Decode(stored);
    auto plain = sealed ? secrets_.open(kKeyAad, *sealed) : std::nullopt;
    if (!plain || plain->size() != 32) throw std::runtime_error("미디어 티켓 키를 풀지 못했다(KEK 가 바뀌었는가)");
    cached_ = std::move(*plain);
    return cached_;
  }
  std::vector<uint8_t> key(32);
  if (auth::keygenCheck("media_ticket", kc_random(key.data(), key.size())) != KC_OK) throw std::runtime_error("미디어 티켓 키를 만들지 못했다");
  db_.localSet(kKeyName, nvr::base64Encode(secrets_.seal(kKeyAad, key)));
  cached_ = std::move(key);
  return cached_;
}

}  // namespace nvr::server::media
