#pragma once
// 자기 영역 폴더가 없는(또는 다른 카드가 맡은) 항목의 자체시험 제공자(V8): kcrypto · auth · audit · tls.
// record · media · integrity 는 각 영역의 selftest.h 가 낸다.
#include <memory>

#include "selftest/provider.h"

namespace nvr::tls {
class TlsProvider;
}
namespace nvr::server {
namespace auth {
class AuditLog;
class AuthService;
}  // namespace auth
namespace db {
class Database;
}
}  // namespace nvr::server

namespace nvr::server::selftest {

// kc_selftest(KAT 전부 · 무결성) — 실패하면 모듈이 ERROR 로 간다(R21.7 의 기존 대응). detail 은 틀린 항목 이름.
std::unique_ptr<SelfTestProvider> kcryptoSelfTest();
// 설정 DB 열림 · 사용자 표 읽기 · 비밀번호 해시 경로 1회(만들고 맞춰 보기)
std::unique_ptr<SelfTestProvider> authSelfTest(db::Database& db, auth::AuthService& auth);
// AuditLog::selfTest — 쓰기 → 체인 확인 · 용량
std::unique_ptr<SelfTestProvider> auditSelfTest(auth::AuditLog& audit);
// REST 서버 인증서 · 개인 키 짝과 인증서 유효 기간. tls 가 nullptr(평문 개발 빌드)이면 통과 · "TLS 꺼짐".
std::unique_ptr<SelfTestProvider> tlsSelfTest(std::shared_ptr<nvr::tls::TlsProvider> tls);

}  // namespace nvr::server::selftest
