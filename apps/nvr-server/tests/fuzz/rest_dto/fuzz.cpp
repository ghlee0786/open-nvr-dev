// REST DTO 역직렬화(nvrcore dto.cpp from_json — PRD R23) — 요청 본문 JSON → 요청 구조체.
// 입력: [0] = 대상(0 LoginRequest(인증 전) · 1 Camera · 2 User · 3 RoleProfile), 그 뒤가 요청 본문.
// 서버처럼 본문을 읽고(틀린 JSON 은 400 — 여기선 끝), 새로 만들기(body.get<T>())와 고치기(merged — 기존 값에 덮기)를 둘 다
// 돈다. 필드 타입이 틀리면 nlohmann::json::exception(서버는 400). 읽은 값은 to_json → from_json 을 한 번 더 거쳐도 같아야 한다.
#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include <nlohmann/json.hpp>

#include "nvrcore/dto.h"

using nlohmann::json;

namespace {

template <class T>
void run(const json& body) {
  try {
    const T made = body.get<T>();
    json patched = T{};  // route_context.h merged(): 기존 값을 JSON 으로 바꿔 본문 키로 덮는다
    if (body.is_object()) patched.update(body);
    (void)patched.get<T>();
    const json once = made;
    const json twice = once.get<T>();
    if (once != twice) std::abort();
  } catch (const json::exception&) {
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size < 1) return 0;
  const json body = json::parse(data + 1, data + size, nullptr, false);
  if (body.is_discarded()) return 0;
  switch (data[0] & 3) {
    case 0: run<nvr::dto::LoginRequest>(body); break;
    case 1: run<nvr::dto::Camera>(body); break;
    case 2: run<nvr::dto::User>(body); break;
    case 3: run<nvr::dto::RoleProfile>(body); break;
  }
  return 0;
}
