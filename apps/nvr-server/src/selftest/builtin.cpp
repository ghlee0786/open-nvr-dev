#include "selftest/builtin.h"

#include <kcrypto/kcrypto.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#include <asio/ssl/context.hpp>

#include <vector>

#include "auth/audit_log.h"
#include "auth/auth_service.h"
#include "db/database.h"
#include "nvrtls/tls_provider.h"

namespace nvr::server::selftest {

std::unique_ptr<SelfTestProvider> kcryptoSelfTest() {
  return makeSelfTest("kcrypto", [] {
    const kc_rc rc = kc_selftest();
    std::vector<kc_selftest_item> items(kc_selftest_report(nullptr, 0));
    kc_selftest_report(items.data(), items.size());
    if (rc == KC_OK) return SelfTestResult{true, "자가시험 " + std::to_string(items.size()) + "개 통과 — " + kc_module_info()};
    std::string failed;
    for (const auto& i : items)
      if (i.result == 0) failed += (failed.empty() ? "" : ", ") + std::string(i.name);
    return SelfTestResult{false, auth::kcRcName(rc) + (failed.empty() ? "" : " — 실패: " + failed) + " (" +
                                     kc_last_error() + ")"};
  });
}

std::unique_ptr<SelfTestProvider> authSelfTest(db::Database& db, auth::AuthService& auth) {
  return makeSelfTest("auth", [&db, &auth] {
    const auto rows = db.query("SELECT COUNT(*) AS n FROM users");
    const int64_t users = rows.empty() ? 0 : rows[0]["n"].get<int64_t>();
    const std::string pw = "nvr-selftest-" + std::to_string(users);
    const std::string hash = auth.hashPassword(pw);
    if (!auth.verifyPassword(pw, hash))
      return SelfTestResult{false, "비밀번호 해시 확인이 틀렸다"};
    return SelfTestResult{true, "사용자 " + std::to_string(users) + "명 · 비밀번호 해시 경로 통과"};
  });
}

std::unique_ptr<SelfTestProvider> auditSelfTest(auth::AuditLog& audit) {
  return makeSelfTest("audit", [&audit] {
    SelfTestResult r;
    r.ok = audit.selfTest(&r.detail);
    return r;
  });
}

std::unique_ptr<SelfTestProvider> tlsSelfTest(std::shared_ptr<nvr::tls::TlsProvider> tls) {
  return makeSelfTest("tls", [tls] {
    if (!tls) return SelfTestResult{true, "TLS 꺼짐(평문 개발 빌드)"};
    SSL_CTX* ctx = tls->asioServerContext().native_handle();
    X509* cert = SSL_CTX_get0_certificate(ctx);
    if (!cert) return SelfTestResult{false, "서버 인증서가 없다"};
    if (SSL_CTX_check_private_key(ctx) != 1) return SelfTestResult{false, "인증서와 개인 키가 짝이 아니다"};
    if (X509_cmp_current_time(X509_get0_notAfter(cert)) <= 0) return SelfTestResult{false, "인증서 유효 기간이 지났다"};
    if (X509_cmp_current_time(X509_get0_notBefore(cert)) > 0) return SelfTestResult{false, "인증서 유효 기간 전이다"};
    return SelfTestResult{true, "인증서 · 개인 키 짝 · 유효 기간 통과"};
  });
}

}  // namespace nvr::server::selftest
