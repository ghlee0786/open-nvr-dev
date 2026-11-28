#pragma once
// REST 서버 틀: httplib::SSLServer(TLS 문맥은 TlsProvider)를 감싸 Bearer 인증 ·
// 전역 권한 검사 · 오류 형식 · 요청 상한 · 쓰기 막기(WriteGuard)를 한곳에서 한다. 라우트는 start 전에 등록한다.
#include <httplib.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "auth/auth.h"

namespace nvr::tls {
class TlsProvider;
}

namespace nvr::server::api {

void sendJson(httplib::Response& res, int status, const nlohmann::json& body);
// {"error":{"code","message","details"?}} — code 는 오류 코드 표(nvr::dto::kErrorCodes)의 값만. 표 밖의 code 는
// 프로그램 오류라 internal 로 바꿔 보낸다. details 는 코드마다 정해진 필드만(예: 413 {limit} · 429 {retry_after_s} ·
// 423 account_locked {locked_until_us} · 504 {seq}).
void sendError(httplib::Response& res, int status, const std::string& code, const std::string& message,
               const nlohmann::json& details = nullptr);

// REST 요청 상한.
struct ApiLimits {
  size_t payload_max = 1 << 20;   // 본문 1 MiB → 413 payload_too_large
  size_t header_max = 16 << 10;   // 헤더 합 16 KiB → 431(본문 없음). 한 줄이 8 KiB 를 넘으면 httplib 이 먼저 400
  int read_timeout_s = 30;        // 요청 줄 · 헤더 · 본문 읽기 → 408
  int connections_per_ip = 64;    // IP 하나의 동시 연결(TLS) → 핸드셰이크 거절
};

class ApiServer {
 public:
  // tls 가 있으면 HTTPS, nullptr 이면 평문 — 평문은 NVR_INSECURE_DEV 빌드에서만 받는다(아니면 std::invalid_argument).
  ApiServer(auth::AuthService& auth, std::shared_ptr<nvr::tls::TlsProvider> tls, ApiLimits limits = {});
  // 옛 API — 프로세스 안 시험이 쓰는 평문 서버(요청 상한 · 오류 형식은 같다). 옛 API 어댑터를 정리할 때 지운다.
  [[deprecated("ApiServer(auth, tls, limits) 를 쓴다")]] explicit ApiServer(auth::AuthService& auth);
  ~ApiServer();
  ApiServer(const ApiServer&) = delete;
  ApiServer& operator=(const ApiServer&) = delete;

  using Handler = std::function<void(const httplib::Request&, httplib::Response&, const auth::Principal&)>;
  // method: GET|POST|PUT|DELETE, pattern: "/api/v1/cameras/:id". global_perm 이 "" 이면 로그인만 요구한다.
  // 세션 상태 가드를 먼저 본다: 잠긴 세션은 423 session_locked(로그아웃 · 잠금 해제 · 활동 신호 · 비밀번호 변경 제외,
  // 조작 잠금은 GET 도 받는다), 비밀번호 변경 대기 세션은 403 password_change_required(변경 · 로그아웃 · GET /me 제외).
  void route(const std::string& method, const std::string& pattern, const std::string& global_perm, Handler h);
  void publicRoute(const std::string& method, const std::string& pattern,
                   std::function<void(const httplib::Request&, httplib::Response&)> h);
  // false 를 돌려주는 동안 /api/v1/auth/* · /api/v1/cluster/* 를 뺀 GET 외 요청을 503 not_active 로 거절한다.
  void setWriteGuard(std::function<bool()> is_active);
  // 쓰기 가드가 이 노드를 활성으로 보는가(가드가 없으면 단일 노드 — 참). 가드 밖 라우트(/auth/*)가 스스로 본다.
  bool writesAllowed();
  // false 를 돌려주는 동안(운영 중 무결성 실패, PRD R21.7) /api/v1/auth/* · /api/v1/integrity/* · /api/v1/audit* ·
  // /api/v1/cluster/* 를 뺀 GET 외 요청을 503 mgmt_readonly 로 거절한다. setWriteGuard 와 따로 둔다.
  void setIntegrityGuard(std::function<bool()> writes_allowed);
  // 감사 로그를 붙이면 403 · 423 응답을 access.denied 로 남기고, 감사 저장소가 가득 찬 동안(auditFull)
  // /api/v1/auth/* · /api/v1/audit* · /api/v1/cluster/* 를 뺀 GET 외 요청을 503 audit_full 로 거절한다.
  void setAudit(auth::AuditLog* audit);
  // 접속 허용 · 차단 목록(netfilter, V6) — TCP 를 받은 직후 · TLS 핸드셰이크가 바이트를 읽기 전에 출발지 IP 로 부른다.
  // false 면 아무것도 보내지 않고 끊는다. TLS 서버에만 걸린다(평문 개발 서버는 보지 않는다). nullptr 이면 모두 받는다.
  void setAcceptFilter(std::function<bool(const std::string& ip)> admit);
  // 노드 간 리스너(7444)의 피어 문 한 곳(Q51 · Q17) — 부르면 클라이언트 인증서 없는 TLS 연결(TlsConfig::enroll_open 으로
  // 받은 것)은 except 의 "METHOD 경로"(정확히 같은 것)만 통과하고 나머지는 라우트 전에 403 forbidden 이다(없는 경로 포함).
  // 인증서를 낸 연결은 그대로 라우트로 간다(라우트의 requirePeer 가 한 번 더 본다). start 전에 부른다.
  void requirePeerCert(std::set<std::string> except);
  // 별도 스레드에서 연다. port 0 이면 OS 가 고른다. TLS 문맥을 만들지 못했거나 열지 못하면 false.
  bool start(const std::string& host, uint16_t port);
  void stop();
  uint16_t port() const { return port_; }
  bool tls() const { return tls_ != nullptr; }
  // 등록한 라우트 "METHOD pattern"(등록 순서) — nvr-server --print-routes(PRD R21.5 구성별 라우트 목록)가 쓴다.
  std::vector<std::string> routes() const { return routes_; }

  // 계약 밖 — "Authorization: Bearer <token>" 의 토큰(없으면 "")
  static std::string bearerToken(const httplib::Request& req);

  // IP 별 동시 연결 수(TLS 세션이 살아 있는 동안 1)
  struct ConnLimiter {
    int max = 0;
    std::mutex mu;
    std::map<std::string, int> count;
    bool acquire(const std::string& ip);
    void release(const std::string& ip);
  };
  // setAcceptFilter 의 판정(TLS 문맥의 info 콜백이 핸드셰이크 시작 때 부른다)
  struct AcceptFilter {
    std::mutex mu;
    std::function<bool(const std::string&)> admit;
    bool allows(const std::string& ip);
  };

  // 재인증 등 라우트 밖에서 같은 인증 서비스를 쓴다(이중화 해소 명령 — R7.4).
  auth::AuthService& auth() { return auth_; }

 private:
  ApiServer(auth::AuthService& auth, std::shared_ptr<nvr::tls::TlsProvider> tls, ApiLimits limits, bool allow_plain);
  void add(const std::string& method, const std::string& pattern, httplib::Server::Handler h);

  auth::AuthService& auth_;
  std::shared_ptr<nvr::tls::TlsProvider> tls_;
  ApiLimits limits_;
  // SSL 세션이 해제될 때(ex_data 해제 콜백) 줄인다 — svr_ 보다 먼저 선언해 나중에 사라지게 한다.
  ConnLimiter conns_;
  AcceptFilter accept_filter_;
  std::unique_ptr<httplib::Server> svr_;
  std::mutex guard_mu_;
  std::function<bool()> guard_;
  std::function<bool()> integrity_guard_;
  std::atomic<auth::AuditLog*> audit_{nullptr};
  std::thread thread_;
  std::atomic<uint16_t> port_{0};
  std::vector<std::string> routes_;  // start 전에만 바뀐다
  bool peer_cert_required_ = false;        // start 전에만 바뀐다(requirePeerCert)
  std::set<std::string> certless_routes_;  // "METHOD 경로"
};

}  // namespace nvr::server::api
