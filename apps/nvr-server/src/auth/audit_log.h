#pragma once
// 감사 로그(PRD R8.5). 암호 연산은 kcrypto C API 로만 한다(먼저 kc_init).
#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "db/database.h"

namespace nvr::server::auth {

// PRD R8.5 — 각 행에 chain = HMAC-SHA256(audit_key, prev_chain ‖ row) 를 단다. audit 는 노드 로컬 테이블이다.
class AuditLog {
 public:
  AuditLog(db::Database& db, std::vector<uint8_t> audit_key);
  ~AuditLog();
  AuditLog(const AuditLog&) = delete;
  AuditLog& operator=(const AuditLog&) = delete;

  void write(const std::string& user_id, const std::string& username, const std::string& action,
             const std::string& target, const std::string& detail, const std::string& ip);
  bool verifyChain();
  // 계약 밖 — 조회(최근 것부터). 빈 문자열 · 0 은 거르지 않는다. 행은 {id,ts_us,user_id,username,action,target,
  // detail,ip,chain(hex)} 이다.
  nlohmann::json list(int64_t from_us, int64_t to_us, const std::string& user, const std::string& action, int limit);

 private:
  db::Database& db_;
  std::vector<uint8_t> key_;
};

}  // namespace nvr::server::auth
