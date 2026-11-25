#pragma once
// 노드 간 연결(PRD R7.9 · R17.4): peer_port(7444) 의 상호 인증 TLS. 거는 쪽은 자기 노드 인증서를 내고 상대 인증서가
// 클러스터 CA 서명 + 기대한 node_id 인지 본다. 받는 쪽은 TlsProvider(mtls · allowed_node_ids)가 핸드셰이크에서 거르고,
// 라우트는 처리 앞에서 peerNodeId 로 한 번 더 본다. 공유 비밀 헤더는 없다.
#include <httplib.h>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace nvr::tls {
class TlsProvider;
}

namespace nvr::server::cluster {

// 거는 쪽 TLS — 노드 인증서 · 키 · 클러스터 CA 로 만든 공급자와 그 CA PEM(httplib 이 시스템 신뢰 저장소를 더하지 않게).
struct PeerTls {
  std::shared_ptr<nvr::tls::TlsProvider> provider;
  std::string ca_pem;
};

struct PeerReply {
  int status = 0;  // 0 = 닿지 않았다(연결 · TLS · 상대 node_id 불일치 · 시간 초과)
  std::string error;  // status 0 의 까닭(peer_fault_log.h 의 reason). 닿았으면 ""
  std::string body;
};

// base_url(https://h:p) 의 노드 expect_node 에게 요청 한 번. method 는 GET|POST, POST 본문은 JSON.
PeerReply peerRequest(const PeerTls& tls, const std::string& base_url, const std::string& expect_node,
                      const std::string& method, const std::string& path, const std::string& body, int connect_ms,
                      int read_ms);

// 노드 간 리스너가 받은 요청의 클라이언트 인증서 node_id(URI SAN urn:nvr:node:<id>). TLS 가 아니거나 없으면 nullopt.
std::optional<std::string> peerNodeId(const httplib::Request& req);

// peerNodeId 가 allowed 에 있으면 그 id. 아니면 403 forbidden 으로 답하고 nullopt.
std::optional<std::string> requirePeer(const httplib::Request& req, httplib::Response& res,
                                       const std::vector<std::string>& allowed);

}  // namespace nvr::server::cluster
