#include "api/api_server.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <optional>
#include <stdexcept>

#include <kcrypto/kcrypto.h>
#include <openssl/ssl.h>

#include "db/database.h"
#include "nvrcore/dto.h"
#include "nvrcore/log.h"
#include "nvrtls/tls_provider.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using HandlerResponse = httplib::Server::HandlerResponse;
using nlohmann::json;

namespace {

bool startsWith(const std::string& s, std::string_view prefix) { return s.rfind(prefix, 0) == 0; }

// 핸들러가 본문을 채우지 않은 오류(httplib 이 스스로 낸 것 · 라우트 없음)의 code — 오류 코드 표에서 상태마다 하나.
const char* codeForStatus(int status) {
  switch (status) {
    case 400: return "bad_request";
    case 401: return "unauthorized";
    case 403: return "forbidden";
    case 404: return "not_found";
    case 409: return "conflict";
    case 410: return "oplog_truncated";
    case 413: return "payload_too_large";
    case 423: return "session_locked";
    case 429: return "rate_limited";
    case 503: return "not_active";
    case 504: return "replication_pending";
    default: return status >= 500 ? "internal" : "bad_request";
  }
}

std::optional<uint64_t> parseU64(const std::string& s) {
  uint64_t v = 0;
  if (s.empty() || std::from_chars(s.data(), s.data() + s.size(), v).ptr != s.data() + s.size()) return std::nullopt;
  return v;
}

// ---- IP 별 동시 연결. httplib 에는 accept 훅이 없어 TLS ClientHello 에서 세고, SSL 이 해제될 때 줄인다.
struct ConnSlot {
  ApiServer::ConnLimiter* limiter;
  std::string ip;
};

void freeSlot(void*, void* ptr, CRYPTO_EX_DATA*, int, long, void*) {
  auto* slot = static_cast<ConnSlot*>(ptr);
  if (!slot) return;
  slot->limiter->release(slot->ip);
  delete slot;
}

int slotIndex() {
  static const int idx = SSL_get_ex_new_index(0, nullptr, nullptr, nullptr, &freeSlot);
  return idx;
}

int limitPerIp(SSL* ssl, int* alert, void* arg) {
  // HelloRetryRequest(TLS 1.3)로 두 번 불려도 한 번만 센다.
  if (SSL_get_ex_data(ssl, slotIndex())) return SSL_CLIENT_HELLO_SUCCESS;
  auto* limiter = static_cast<ApiServer::ConnLimiter*>(arg);
  std::string ip;
  int port = 0;
  httplib::detail::get_remote_ip_and_port(static_cast<socket_t>(SSL_get_fd(ssl)), ip, port);
  if (!limiter->acquire(ip)) {
    *alert = SSL_AD_HANDSHAKE_FAILURE;
    return SSL_CLIENT_HELLO_ERROR;
  }
  SSL_set_ex_data(ssl, slotIndex(), new ConnSlot{limiter, ip});
  return SSL_CLIENT_HELLO_SUCCESS;
}

// ---- 접속 허용 · 차단 목록(V6). httplib 에는 accept 훅이 없어, SSL_accept 가 첫 바이트를 읽기 전에 오는 info 콜백
// (SSL_CB_HANDSHAKE_START)에서 출발지를 본다. 막을 출발지면 SSL 의 읽기 · 쓰기 BIO 를 null BIO 로 바꾼다 — 핸드셰이크는
// EOF 로 실패하고 경고(alert)도 버려져, 상대는 아무 바이트도 받지 못한 채 httplib 이 소켓을 닫는 것을 본다.
int filterIndex() {
  static const int idx = SSL_CTX_get_ex_new_index(0, nullptr, nullptr, nullptr, nullptr);
  return idx;
}

void filterOnHandshakeStart(const SSL* ssl, int where, int) {
  if (!(where & SSL_CB_HANDSHAKE_START)) return;
  auto* filter = static_cast<ApiServer::AcceptFilter*>(SSL_CTX_get_ex_data(SSL_get_SSL_CTX(ssl), filterIndex()));
  if (!filter) return;
  std::string ip;
  int port = 0;
  httplib::detail::get_remote_ip_and_port(static_cast<socket_t>(SSL_get_fd(ssl)), ip, port);
  if (filter->allows(ip)) return;
  auto* s = const_cast<SSL*>(ssl);
  SSL_set_bio(s, BIO_new(BIO_s_null()), BIO_new(BIO_s_null()));
}

// 잠긴 세션도 받는 요청(PRD R8.6 — 로그아웃 · 잠금 해제 · 활동 신호 · 비밀번호 변경). 조작 잠금(operation)은 조회를
// 받고 쓰기만 막는다.
bool blockedWhileLocked(const Request& req, const auth::Principal& p) {
  static const std::string_view kAllowed[] = {"/api/v1/auth/logout", "/api/v1/auth/unlock", "/api/v1/auth/activity",
                                              "/api/v1/auth/password", "/api/v1/auth/lock"};
  if (std::find(std::begin(kAllowed), std::end(kAllowed), req.path) != std::end(kAllowed)) return false;
  if (p.lock_mode != "operation") return true;
  // 조작 잠금은 라이브 관제를 유지한다(결정 N) — 그리드의 라이브 묶음 발급(POST /media-endpoints {mode:"live"})도 받는다.
  if (req.method == "POST" && req.path == "/api/v1/media-endpoints") {
    const auto j = nlohmann::json::parse(req.body, nullptr, false);
    return !(j.is_object() && j.value("mode", "") == "live");
  }
  return req.method != "GET";
}

// 비밀번호 변경 대기 세션이 받는 요청 — 변경 · 로그아웃 · 본인 정보, 그리고 잠금 · 활동 신호(바꾸는 중에 잠겨도 풀 수 있게)
bool allowedBeforePasswordChange(const Request& req) {
  if (req.method == "GET") return req.path == "/api/v1/me";
  static const std::string_view kAllowed[] = {"/api/v1/auth/password", "/api/v1/auth/logout", "/api/v1/auth/unlock",
                                              "/api/v1/auth/activity", "/api/v1/auth/lock"};
  return std::find(std::begin(kAllowed), std::end(kAllowed), req.path) != std::end(kAllowed);
}

}  // namespace

void sendJson(Response& res, int status, const json& body) {
  res.status = status;
  res.set_content(body.dump(), "application/json; charset=utf-8");
}

void sendError(Response& res, int status, const std::string& code, const std::string& message, const json& details) {
  if (!nvr::dto::isErrorCode(code)) {
    nvr::log::json({{"level", "error"}, {"event", "api.unknown_error_code"}, {"code", code}, {"status", status}});
    return sendJson(res, status, nvr::dto::errorJson(codeForStatus(status), message));
  }
  sendJson(res, status, nvr::dto::errorJson(code, message, details));
}

bool ApiServer::ConnLimiter::acquire(const std::string& ip) {
  std::lock_guard lk(mu);
  int& n = count[ip];
  if (n >= max) {
    if (n == 0) count.erase(ip);
    return false;
  }
  ++n;
  return true;
}

bool ApiServer::AcceptFilter::allows(const std::string& ip) {
  std::function<bool(const std::string&)> fn;
  {
    std::lock_guard lk(mu);
    fn = admit;
  }
  return !fn || fn(ip);
}

void ApiServer::ConnLimiter::release(const std::string& ip) {
  std::lock_guard lk(mu);
  auto it = count.find(ip);
  if (it != count.end() && --it->second <= 0) count.erase(it);
}

ApiServer::ApiServer(auth::AuthService& auth, std::shared_ptr<nvr::tls::TlsProvider> tls, ApiLimits limits)
    : ApiServer(auth, std::move(tls), limits, false) {}

ApiServer::ApiServer(auth::AuthService& auth) : ApiServer(auth, nullptr, ApiLimits{}, true) {}

ApiServer::ApiServer(auth::AuthService& auth, std::shared_ptr<nvr::tls::TlsProvider> tls, ApiLimits limits,
                     bool allow_plain)
    : auth_(auth), tls_(std::move(tls)), limits_(limits) {
  conns_.max = limits_.connections_per_ip;
  if (tls_) {
    svr_ = std::make_unique<httplib::SSLServer>([this](httplib::tls::ctx_t ctx) {
      if (!tls_->configureServer(ctx)) return false;
      SSL_CTX_set_client_hello_cb(static_cast<SSL_CTX*>(ctx), &limitPerIp, &conns_);
      SSL_CTX_set_ex_data(static_cast<SSL_CTX*>(ctx), filterIndex(), &accept_filter_);
      SSL_CTX_set_info_callback(static_cast<SSL_CTX*>(ctx), &filterOnHandshakeStart);
      return true;
    });
    // 기본 풀(최대 CPPHTTPLIB_THREAD_POOL_MAX_COUNT)로는 IP 하나가 64 연결에 닿기 전에 풀이 먼저 찬다.
    svr_->new_task_queue = [] { return new httplib::ThreadPool(CPPHTTPLIB_THREAD_POOL_COUNT, 256); };
  } else {
#ifndef NVR_INSECURE_DEV
    if (!allow_plain) throw std::invalid_argument("ApiServer: 평문 REST 는 NVR_INSECURE_DEV 빌드에서만 연다");
#endif
    (void)allow_plain;
    svr_ = std::make_unique<httplib::Server>();
  }
  svr_->set_payload_max_length(limits_.payload_max);
  svr_->set_read_timeout(limits_.read_timeout_s, 0);

  svr_->set_pre_routing_handler([this](const Request& req, Response& res) {
    // 피어 문(Q51): 인증서 없는 연결은 등록 경로 말고는 아무 데도 못 간다 — 라우트별 검사를 빠뜨려도 열리지 않게 한 곳에서.
    if (peer_cert_required_ && req.ssl &&
        !SSL_get0_peer_certificate(static_cast<const SSL*>(static_cast<const void*>(req.ssl))) &&
        !certless_routes_.count(req.method + " " + req.path)) {
      sendError(res, 403, "forbidden", "노드 인증서가 필요하다(인증서 없는 연결은 등록 경로만)");
      res.set_header("Connection", "close");
      return HandlerResponse::Handled;
    }
    // 상한을 넘은 요청은 남은 바이트를 읽지 않으므로 연결을 닫는다(다음 요청으로 잘못 읽지 않게).
    size_t header_bytes = 0;
    for (const auto& [k, v] : req.headers) header_bytes += k.size() + v.size() + 4;  // ": " · CRLF
    if (header_bytes > limits_.header_max) {
      res.status = 431;
      res.set_header("Connection", "close");
      return HandlerResponse::Handled;
    }
    // httplib 은 본문을 상한까지 읽은 뒤에야 413 을 내므로 Content-Length 로 먼저 거절한다(청크 본문은 httplib 이 본다).
    if (req.has_header("Content-Length")) {
      const auto len = parseU64(req.get_header_value("Content-Length"));
      if (len && *len > limits_.payload_max) {
        sendError(res, 413, "payload_too_large", "본문이 상한을 넘었다", {{"limit", limits_.payload_max}});
        res.set_header("Connection", "close");
        return HandlerResponse::Handled;
      }
    }

    if (req.method == "GET" || req.method == "HEAD" || req.method == "OPTIONS") return HandlerResponse::Unhandled;
    // 인증과 이중화 라우트는 대기 노드에서도 받아야 한다(로그인 · 하트비트 · 수동 전환).
    if (startsWith(req.path, "/api/v1/auth/") || startsWith(req.path, "/api/v1/cluster/"))
      return HandlerResponse::Unhandled;
    // 감사 저장소가 차면 감사 대상 행위(설정 변경 · 반출 · 권한 변경 …)는 기록 없이 하지 않는다. 감사 라우트는 예약
    // 영역에 쓰고, 감사자가 내보내기 · 정리로 공간을 되찾을 수 있어야 한다.
    if (auto* audit = audit_.load(); audit && audit->auditFull() && !startsWith(req.path, "/api/v1/audit")) {
      sendError(res, 503, "audit_full", "감사 저장소가 가득 차 이 요청을 받을 수 없다");
      return HandlerResponse::Handled;
    }
    std::function<bool()> guard, integrity_guard;
    {
      std::lock_guard lk(guard_mu_);
      guard = guard_;
      integrity_guard = integrity_guard_;
    }
    // 무결성 실패 뒤에도 감사자가 감사를 보고 관리자가 다시 검증할 수 있어야 한다.
    if (integrity_guard && !startsWith(req.path, "/api/v1/integrity/") && !startsWith(req.path, "/api/v1/audit") &&
        !integrity_guard()) {
      sendError(res, 503, "mgmt_readonly", "무결성 검사가 실패해 관리 쓰기를 받지 않는다(다음 시동은 거부된다)");
      return HandlerResponse::Handled;
    }
    if (!guard || guard()) return HandlerResponse::Unhandled;
    sendError(res, 503, "not_active", "이 노드는 활성(active)이 아니라 쓰기를 받지 않는다");
    return HandlerResponse::Handled;
  });
  svr_->set_exception_handler([](const Request&, Response& res, std::exception_ptr ep) {
    try {
      std::rethrow_exception(ep);
    } catch (const db::ReplicationPending& e) {
      // 반동기 확인이 시간 안에 끝나지 않았다 — 쓰기는 이 노드에 커밋됐다. 새 Active 에서 seq 로 다시 확인한다(R7.4).
      sendError(res, 504, "replication_pending", e.what(), {{"seq", e.seq}});
    } catch (const nlohmann::json::exception& e) {
      // 본문 JSON 이 깨졌거나 필드 형식이 틀렸다.
      sendError(res, 400, "bad_request", e.what());
    } catch (const std::logic_error& e) {
      // std::stoll 의 invalid_argument · out_of_range, DB 의 모르는 열 등 — 요청 값이 틀렸다.
      sendError(res, 400, "bad_request", e.what());
    } catch (const std::exception& e) {
      // 암호 모듈이 APPROVED 가 아니면 토큰 해시 · 감사 HMAC 부터 거부된다 — 그 상태를 알린다(R12.3 crypto_error).
      if (const kc_state st = kc_get_state(); st != KC_STATE_APPROVED)
        return sendError(res, 503, "crypto_error", e.what(),
                         {{"state", st == KC_STATE_ERROR ? "ERROR" : st == KC_STATE_SELF_TEST ? "SELF_TEST" : "POWER_OFF"}});
      sendError(res, 500, "internal", e.what());
    } catch (...) {
      sendError(res, 500, "internal", "알 수 없는 오류");
    }
  });
  // 라우트가 없거나 httplib 가 스스로 만든 오류에도 같은 오류 형식을 쓴다. 핸들러가 채운 본문은 그대로 둔다.
  svr_->set_error_handler([this](const Request&, Response& res) {
    if (!res.body.empty()) return HandlerResponse::Unhandled;
    // 431(헤더 상한) · 408(읽기 시간 제한)은 본문 없이 보낸다(오류 코드 표에 code 가 없는 상태다).
    if (res.status == 431 || res.status == 408) return HandlerResponse::Handled;
    json details;
    if (res.status == 413) details = {{"limit", limits_.payload_max}};
    if (res.status == 429)
      if (auto s = parseU64(res.get_header_value("Retry-After"))) details = {{"retry_after_s", *s}};
    sendError(res, res.status, codeForStatus(res.status), httplib::status_message(res.status), details);
    return HandlerResponse::Handled;
  });
}

ApiServer::~ApiServer() { stop(); }

std::string ApiServer::bearerToken(const Request& req) {
  auto h = req.get_header_value("Authorization");
  if (h.size() < 7) return {};
  std::string scheme = h.substr(0, 7);
  std::transform(scheme.begin(), scheme.end(), scheme.begin(), [](unsigned char c) { return std::tolower(c); });
  if (scheme != "bearer ") return {};
  auto token = h.substr(7);
  token.erase(0, token.find_first_not_of(' '));
  return token;
}

void ApiServer::add(const std::string& method, const std::string& pattern, httplib::Server::Handler h) {
  if (method == "GET")
    svr_->Get(pattern, std::move(h));
  else if (method == "POST")
    svr_->Post(pattern, std::move(h));
  else if (method == "PUT")
    svr_->Put(pattern, std::move(h));
  else if (method == "DELETE")
    svr_->Delete(pattern, std::move(h));
  else
    throw std::invalid_argument("ApiServer: 지원하지 않는 메서드 " + method);
  routes_.push_back(method + " " + pattern);
}

void ApiServer::route(const std::string& method, const std::string& pattern, const std::string& global_perm,
                      Handler h) {
  add(method, pattern, [this, global_perm, h = std::move(h)](const Request& req, Response& res) {
    // 사용자 행위(쓰기)만 유휴 시간을 다시 센다 — 백그라운드 폴링(GET) · SSE 는 세지 않는다. 사람 입력은 /auth/activity 로 온다.
    const auto token = bearerToken(req);
    auto p = auth_.validate(token, req.method == "GET" ? auth::Touch::None : auth::Touch::Activity);
    if (!p) {
      // 폐기 · 만료 · 모르는 토큰 — 재사용 시도 감사(34장 2.4.1 ④)
      if (!token.empty()) auth_.auditTokenReuse(auth::AuthService::tokenHash(token), req.remote_addr);
      return sendError(res, 401, "unauthorized", "로그인이 필요하다(토큰이 없거나 만료됐다)");
    }
    if (p->locked && blockedWhileLocked(req, *p)) {
      sendError(res, 423, "session_locked", "세션이 잠겼다. 잠금을 풀어야 한다");
    } else if (p->must_change_password && !allowedBeforePasswordChange(req)) {
      sendError(res, 403, "password_change_required", "비밀번호를 먼저 바꿔야 한다");
    } else if (p->must_rename && !allowedBeforePasswordChange(req) && req.path != "/api/v1/users/" + p->user_id) {
      // 인증 구성의 금지 이름 계정 — 비밀번호 변경 대기와 같은 요청에 자기 계정 이름 바꾸기(PUT /users/{자기 id})만
      sendError(res, 403, "rename_required", "계정 이름을 먼저 바꿔야 한다");
    } else if (!global_perm.empty() &&
               std::find(p->global.begin(), p->global.end(), global_perm) == p->global.end()) {
      sendError(res, 403, "forbidden", "권한이 없다: " + global_perm, {{"need", global_perm}});
    } else {
      h(req, res, *p);
    }
    // 전역 권한 거부와 라우트가 낸 거부(카메라 권한 · 잠김)를 한곳에서 남긴다. 대상은 경로(카메라 경로면 카메라 id 포함).
    if (res.status == 403 || res.status == 423) {
      if (auto* audit = audit_.load()) {
        const auto j = json::parse(res.body, nullptr, false);
        std::string code = codeForStatus(res.status);
        if (j.is_object() && j.contains("error") && j["error"].is_object())
          code = j["error"].value("code", code);
        // 직무 분리 · 부여 상한 위반은 라우트가 perm.denied 로 남긴다.
        if (code != "grant_exceeds_actor" && code != "self_change")
          audit->denied(p->user_id, p->username, req.remote_addr, req.method + " " + req.path, code);
      }
    }
  });
}

void ApiServer::publicRoute(const std::string& method, const std::string& pattern,
                            std::function<void(const Request&, Response&)> h) {
  add(method, pattern, std::move(h));
}

bool ApiServer::writesAllowed() {
  std::function<bool()> guard;
  {
    std::lock_guard lk(guard_mu_);
    guard = guard_;
  }
  return !guard || guard();
}

void ApiServer::setWriteGuard(std::function<bool()> is_active) {
  std::lock_guard lk(guard_mu_);
  guard_ = std::move(is_active);
}

void ApiServer::setIntegrityGuard(std::function<bool()> writes_allowed) {
  std::lock_guard lk(guard_mu_);
  integrity_guard_ = std::move(writes_allowed);
}

void ApiServer::setAudit(auth::AuditLog* audit) { audit_ = audit; }

void ApiServer::requirePeerCert(std::set<std::string> except) {
  peer_cert_required_ = true;
  certless_routes_ = std::move(except);
}

void ApiServer::setAcceptFilter(std::function<bool(const std::string& ip)> admit) {
  std::lock_guard lk(accept_filter_.mu);
  accept_filter_.admit = std::move(admit);
}

bool ApiServer::start(const std::string& host, uint16_t port) {
  if (thread_.joinable() || !svr_->is_valid()) return false;
  int bound = port == 0 ? svr_->bind_to_any_port(host) : (svr_->bind_to_port(host, port) ? port : -1);
  if (bound <= 0) return false;
  port_ = static_cast<uint16_t>(bound);
  thread_ = std::thread([this] { svr_->listen_after_bind(); });
  svr_->wait_until_ready();
  return true;
}

void ApiServer::stop() {
  if (!thread_.joinable()) return;
  svr_->stop();
  thread_.join();
}

}  // namespace nvr::server::api
