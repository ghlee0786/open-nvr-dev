#pragma once
// 새 관리 라우트(E1 — routes_crypto · routes_keys · routes_tls · routes_storage)가 함께 쓰는 도우미:
// 재인증 · 감사 행 · 암호 모듈 상태 확인.
#include <kcrypto/kcrypto.h>

#include <exception>
#include <string>

#include "api/route_context.h"
#include "nvrcore/log.h"

namespace nvr::server::api {

inline const char* kcStateText(kc_state s) {
  switch (s) {
    case KC_STATE_POWER_OFF: return "POWER_OFF";
    case KC_STATE_SELF_TEST: return "SELF_TEST";
    case KC_STATE_APPROVED: return "APPROVED";
    case KC_STATE_ERROR: return "ERROR";
  }
  return "UNKNOWN";
}

inline void auditAdmin(const RouteContext& d, const httplib::Request& req, const auth::Principal& p,
                       const std::string& action, const std::string& target, const std::string& result,
                       const std::string& reason, const nlohmann::json& detail) {
  if (!d.audit) return;
  auth::AuditEvent e;
  e.action = action;
  e.user_id = p.user_id;
  e.username = p.username;
  e.ip = req.remote_addr;
  e.target = target;
  e.result = result;
  e.reason = reason;
  e.detail = detail;
  try {
    d.audit->write(e);
  } catch (const std::exception& ex) {
    // 암호 모듈이 방금 ERROR 로 갔으면(자가시험 실패 등) 감사 HMAC 을 만들 수 없다 — 응답은 보내고 로그에 남긴다.
    if (kc_get_state() == KC_STATE_APPROVED) throw;
    nvr::log::json({{"level", "critical"}, {"event", "audit.write_failed"}, {"action", action}, {"error", ex.what()}});
  }
}

// 재인증(PRD R12.1) — password 로 요청한 계정의 비밀번호를 다시 확인한다. 잠금 해제와 같은 확인이라 실패가 로그인과 같은
// 계수에 센다(routes_integrity.cpp 와 같다). 실패면 감사(action, denied)를 남기고 응답을 채운 뒤 false.
inline bool reauthenticate(const RouteContext& d, const httplib::Request& req, httplib::Response& res,
                           const auth::Principal& p, const std::string& password, const std::string& action,
                           const std::string& target) {
  const auto check = d.auth->unlock(ApiServer::bearerToken(req), password);
  if (check) return true;
  auditAdmin(d, req, p, action, target, "denied", check.error, nullptr);
  if (check.error == "account_locked") sendError(res, 423, "account_locked", "계정이 잠겼다", check.details);
  else if (check.error == "rate_limited") sendError(res, 429, "rate_limited", "잠시 뒤 다시 시도한다", check.details);
  else sendError(res, 401, "reauth_required", "비밀번호가 틀렸다", {{"reason", "password"}});
  return false;
}

// 암호 모듈이 APPROVED 가 아니면 503 crypto_error{state} 를 보내고 false.
inline bool cryptoApproved(httplib::Response& res) {
  const kc_state s = kc_get_state();
  if (s == KC_STATE_APPROVED) return true;
  sendError(res, 503, "crypto_error", "암호 모듈이 승인 상태가 아니다", {{"state", kcStateText(s)}});
  return false;
}

}  // namespace nvr::server::api
