// 미디어 티켓 verifyTicket(PRD R19.5 · R23) — HELLO · OPEN 이 싣는 티켓 문자열은 인증 전 입력이다.
// 입력: [0] bit0 = 0 이면 나머지를 티켓 문자열 그대로, 1 이면 나머지를 티켓 본문(JSON 자리)으로 보고 고정 시험 키로 바르게 서명해
// 서명 뒤의 본문 읽기(base64url · JSON · 필드 타입)까지 들어간다. 받아들인 티켓은 다시 발급 → 검증해 같은 값이 나와야 한다.
// 시험 키는 고정 값이다(비밀 아님 — 퍼징 전용).
#include <kcrypto/kcrypto.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "media/ticket.h"
#include "nvrcore/encoding.h"

using namespace nvr::server::media;

namespace {

constexpr std::array<uint8_t, 32> kKey = {'n', 'v', 'r', '-', 'f', 'u', 'z', 'z', '-', 't', 'i', 'c', 'k', 'e', 't', '-',
                                          'k', 'e', 'y', '-', 'n', 'o', 't', '-', 'a', '-', 's', 'e', 'c', 'r', 'e', 't'};
constexpr int64_t kNow = 1'792'800'000'000'000;

std::string b64url(const uint8_t* p, size_t n) {
  std::string s = nvr::base64Encode({p, n});
  while (!s.empty() && s.back() == '=') s.pop_back();
  for (char& c : s) c = c == '+' ? '-' : c == '/' ? '_' : c;
  return s;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  static const bool ready = kc_init() == KC_OK;
  if (!ready) std::abort();
  if (size < 1) return 0;
  std::string ticket;
  if (data[0] & 1) {
    ticket = b64url(data + 1, size - 1);
    std::array<uint8_t, 32> sig{};
    if (kc_hmac_sha256(kKey.data(), kKey.size(), reinterpret_cast<const uint8_t*>(ticket.data()), ticket.size(),
                       sig.data()) != KC_OK)
      std::abort();
    ticket += "." + b64url(sig.data(), sig.size());
  } else {
    ticket.assign(reinterpret_cast<const char*>(data + 1), size - 1);
  }
  std::string why;
  const auto t = verifyTicket(ticket, kKey, kNow, &why);
  if (!t) {
    if (why.empty()) std::abort();  // 거절에는 늘 사유가 있다
    return 0;
  }
  if (t->session.empty() || t->exp_us <= kNow) std::abort();
  const auto again = verifyTicket(issueTicket(*t, kKey), kKey, kNow);
  if (!again || again->user != t->user || again->camera != t->camera || again->ops != t->ops ||
      again->from_us != t->from_us || again->to_us != t->to_us || again->exp_us != t->exp_us ||
      again->session != t->session || again->rv != t->rv)
    std::abort();
  return 0;
}
