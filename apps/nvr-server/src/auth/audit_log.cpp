#include <kcrypto/kcrypto.h>

#include <stdexcept>

#include "auth/auth.h"
#include "nvrcore/encoding.h"
#include "nvrcore/time.h"

namespace nvr::server::auth {

using nlohmann::json;

namespace {

std::vector<uint8_t> blob(const json& v) {
  if (!v.is_object() || !v.contains("$b64")) return {};
  return nvr::base64Decode(v["$b64"].get<std::string>()).value_or(std::vector<uint8_t>{});
}

std::string str(const json& v) { return v.is_string() ? v.get<std::string>() : std::string{}; }

// HMAC 입력의 row 부분 — 열 순서를 고정한 JSON 배열(UTF-8)
std::string canonicalRow(const json& r) {
  return json::array({r["id"], r["ts_us"], str(r["user_id"]), str(r["username"]), str(r["action"]),
                      str(r["target"]), str(r["detail"]), str(r["ip"])})
      .dump();
}

std::vector<uint8_t> chainOf(const std::vector<uint8_t>& key, const std::vector<uint8_t>& prev, const json& row) {
  std::string body = canonicalRow(row);
  std::vector<uint8_t> msg(prev);
  msg.insert(msg.end(), body.begin(), body.end());
  std::vector<uint8_t> out(32);
  if (kc_hmac_sha256(key.data(), key.size(), msg.data(), msg.size(), out.data()) != KC_OK)
    throw std::runtime_error(std::string("kcrypto kc_hmac_sha256 실패: ") + kc_last_error());
  return out;
}

}  // namespace

AuditLog::AuditLog(db::Database& db, std::vector<uint8_t> audit_key) : db_(db), key_(std::move(audit_key)) {}

AuditLog::~AuditLog() { kc_secure_zero(key_.data(), key_.size()); }

void AuditLog::write(const std::string& user_id, const std::string& username, const std::string& action,
                     const std::string& target, const std::string& detail, const std::string& ip) {
  // 앞 행의 chain 을 읽고 새 행을 넣는 사이에 다른 쓰기가 끼지 않도록 한 트랜잭션으로 한다.
  db_.transaction([&](db::Database& d) {
    auto last = d.query("SELECT chain FROM audit ORDER BY id DESC LIMIT 1");
    std::vector<uint8_t> prev = last.empty() ? std::vector<uint8_t>{} : blob(last[0]["chain"]);
    d.exec("INSERT INTO audit(ts_us, user_id, username, action, target, detail, ip) VALUES(?,?,?,?,?,?,?)",
           {nvr::nowUs(), user_id, username, action, target, detail, ip});
    auto row = d.query("SELECT * FROM audit WHERE id=?", {d.lastInsertRowid()})[0];
    auto chain = chainOf(key_, prev, row);
    d.exec("UPDATE audit SET chain=? WHERE id=?", {json{{"$b64", nvr::base64Encode(chain)}}, row["id"]});
  });
}

bool AuditLog::verifyChain() {
  std::vector<uint8_t> prev;
  for (const auto& r : db_.query("SELECT * FROM audit ORDER BY id")) {
    auto want = chainOf(key_, prev, r);
    auto got = blob(r["chain"]);
    if (got != want) return false;
    prev = std::move(got);
  }
  return true;
}

json AuditLog::list(int64_t from_us, int64_t to_us, const std::string& user, const std::string& action, int limit) {
  json out = json::array();
  for (auto r : db_.query("SELECT * FROM audit WHERE (?=0 OR ts_us>=?) AND (?=0 OR ts_us<?) "
                          "AND (?='' OR username=? OR user_id=?) AND (?='' OR action=?) ORDER BY id DESC LIMIT ?",
                          {from_us, from_us, to_us, to_us, user, user, user, action, action, limit})) {
    r["chain"] = nvr::hexEncode(blob(r["chain"]));
    out.push_back(std::move(r));
  }
  return out;
}

}  // namespace nvr::server::auth
