#include "cluster/peer_link.h"

#include <algorithm>
#include <cctype>
#include <chrono>

#include <openssl/err.h>

#include "api/api_server.h"
#include "cluster/peer_fault_log.h"
#include "nvrtls/tls_provider.h"

namespace nvr::server::cluster {

namespace {

// "https://h:p[/…]" → (h, p). IPv6 는 [addr]:p. 틀리면 포트 0.
std::pair<std::string, int> hostPort(const std::string& url) {
  constexpr std::string_view kScheme = "https://";
  if (url.rfind(kScheme, 0) != 0) return {{}, 0};
  std::string rest = url.substr(kScheme.size());
  rest = rest.substr(0, rest.find('/'));
  std::string host;
  std::string port;
  if (!rest.empty() && rest[0] == '[') {
    const auto end = rest.find(']');
    if (end == std::string::npos) return {{}, 0};
    host = rest.substr(1, end - 1);
    if (end + 1 < rest.size() && rest[end + 1] == ':') port = rest.substr(end + 2);
  } else {
    const auto colon = rest.rfind(':');
    host = rest.substr(0, colon);
    if (colon != std::string::npos) port = rest.substr(colon + 1);
  }
  int p = 443;
  if (!port.empty()) {
    if (!std::all_of(port.begin(), port.end(), [](unsigned char c) { return std::isdigit(c); }) || port.size() > 5)
      return {{}, 0};
    p = std::stoi(port);
  }
  return {host, host.empty() || p <= 0 || p > 65535 ? 0 : p};
}

// 닿지 못한 까닭을 정하고 노드별로 묶어 남긴다.
PeerReply failed(const std::string& node, const std::string& reason, const std::string& detail = {}) {
  PeerFaultLog::instance().fault("out", node, reason, detail);
  PeerReply out;
  out.error = reason;
  return out;
}

}  // namespace

PeerReply peerRequest(const PeerTls& tls, const std::string& base_url, const std::string& expect_node,
                      const std::string& method, const std::string& path, const std::string& body, int connect_ms,
                      int read_ms) {
  PeerReply out;
  const auto [host, port] = hostPort(base_url);
  if (port == 0 || !tls.provider || tls.ca_pem.empty() || expect_node.empty()) return failed(expect_node, "config");
  httplib::SSLClient cli(host, port);
  // 정책 · 노드 인증서 · 클러스터 CA 는 공급자가 건다. CA 를 다시 넣는 것은 httplib 이 시스템 신뢰 저장소를 더하지
  // 않게 하려는 것이다(공인 CA 가 발급한 인증서를 노드로 받지 않는다).
  if (!tls.provider->configureClient(cli.tls_context())) return failed(expect_node, "config");
  cli.load_ca_cert_store(tls.ca_pem.data(), tls.ca_pem.size());
  // 노드 인증서에는 호스트 이름이 없을 수 있다 — 상대는 주소가 아니라 인증서의 node_id 로 확인한다(체인 검증은 그대로).
  cli.enable_server_hostname_verification(false);
  std::string refused, refused_detail;  // 검증에서 거절한 까닭
  cli.set_session_verifier([&](httplib::tls::session_t s) {
    const auto info = nvr::tls::TlsProvider::sessionInfo(s);
    // session_verifier 를 걸면 httplib 은 핸드셰이크 중 체인 검증을 끄고 이 뒤에 결과만 본다 — 그 검사에만 기대지 않고 여기서도 본다.
    if (!info.verify_error.empty()) {
      refused = "cert_untrusted";
      refused_detail = info.verify_error;
      return httplib::SSLVerifierResponse::CertificateRejected;
    }
    if (info.peer_node_id == expect_node) return httplib::SSLVerifierResponse::NoDecisionMade;
    refused = "node_id_mismatch";
    return httplib::SSLVerifierResponse::CertificateRejected;
  });
  cli.set_connection_timeout(std::chrono::milliseconds(connect_ms));
  cli.set_read_timeout(std::chrono::milliseconds(read_ms));
  cli.set_write_timeout(std::chrono::milliseconds(read_ms));
  auto r = method == "GET" ? cli.Get(path) : cli.Post(path, body, "application/json");
  if (!r) {
    if (!refused.empty()) return failed(expect_node, refused, refused_detail);
    switch (r.error()) {
      case httplib::Error::Connection:
      case httplib::Error::ConnectionTimeout: return failed(expect_node, "unreachable");
      case httplib::Error::SSLConnection: {
        const char* why = ERR_reason_error_string(static_cast<unsigned long>(r.ssl_backend_error()));
        return failed(expect_node, "tls", why ? why : "");
      }
      default: return failed(expect_node, "no_reply", httplib::to_string(r.error()));
    }
  }
  out.status = r->status;
  out.body = r->body;
  return out;
}

std::optional<std::string> peerNodeId(const httplib::Request& req) {
  // 받는 쪽 SSL 세션(OpenSSL SSL*) — 평문 서버면 null
  void* ssl = const_cast<void*>(static_cast<const void*>(req.ssl));
  if (!ssl) return std::nullopt;
  return nvr::tls::TlsProvider::sessionInfo(ssl).peer_node_id;
}

std::optional<std::string> requirePeer(const httplib::Request& req, httplib::Response& res,
                                       const std::vector<std::string>& allowed) {
  auto id = peerNodeId(req);
  if (id && std::find(allowed.begin(), allowed.end(), *id) != allowed.end()) return id;
  PeerFaultLog::instance().fault("in", id.value_or("-"), "not_listed");
  api::sendError(res, 403, "forbidden", "피어 목록에 없는 노드다(노드 인증서의 node_id)");
  return std::nullopt;
}

}  // namespace nvr::server::cluster
