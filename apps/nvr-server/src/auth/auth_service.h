#pragma once
// 사용자 인증 · 세션(계약 5, PRD R8). 암호 연산은 kcrypto C API 로만 한다(먼저 kc_init).
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "db/database.h"
#include "nvrcore/dto.h"

namespace nvr::server::auth {

struct Principal {
  std::string user_id, username, token_hash;
  std::vector<std::string> global;  // 모든 프로파일의 전역 권한 합
  std::vector<nvr::dto::RoleProfile> profiles;
};

struct AuthOptions {
  uint32_t password_iterations = 600000;
  int idle_timeout_s = 1800;
  int absolute_timeout_s = 43200;
  int lock_threshold = 5;
  int lock_minutes = 10;
};

// PRD R8.4: 9자 이상 · 영문 · 숫자 · 특수 문자 3종을 모두 담는다.
bool passwordPolicyOk(std::string_view pw);

class AuthService {
 public:
  AuthService(db::Database& db, AuthOptions opts);

  // 성공하면 (토큰, Principal). 실패하면 error_code 에 invalid_credentials | locked | disabled | ip_not_allowed |
  // session_limit 중 하나를 둔다.
  std::optional<std::pair<std::string, Principal>> login(const std::string& user, const std::string& password,
                                                         const std::string& ip, std::string* error_code);
  // 유휴 · 절대 시간이 지났거나 사용자가 없어졌 · 꺼졌으면 세션을 지우고 nullopt.
  std::optional<Principal> validate(const std::string& token);
  void logout(const std::string& token);
  // 실패하면 error_code 에 invalid_credentials | weak_password 를 둔다.
  bool changePassword(const std::string& user_id, const std::string& old_pw, const std::string& new_pw,
                      std::string* error_code);
  // users 가 비었을 때만 admin(role-sysadmin) 을 만든다.
  void bootstrapAdmin(const std::string& password);
  // "pbkdf2-sha256$<iter>$<b64 salt16>$<b64 hash32>"
  std::string hashPassword(const std::string& pw);
  bool verifyPassword(const std::string& pw, const std::string& stored);

  // 계약 밖 도우미 — DB 에 두는 세션 키 hex(SHA-256(token)), 사용자의 Principal(토큰 없이)
  static std::string tokenHash(const std::string& token);
  std::optional<Principal> principalFor(const std::string& user_id);
  // 사용자의 세션을 모두 끝낸다(삭제 · 비활성화 때).
  void dropSessions(const std::string& user_id);

 private:
  db::Database& db_;
  AuthOptions opts_;
};

}  // namespace nvr::server::auth
