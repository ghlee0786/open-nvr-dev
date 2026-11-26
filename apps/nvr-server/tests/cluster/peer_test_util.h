#pragma once
// 이중화 · 증인 시험 공용: 시험 PKI(nvrtls_testing)로 노드 인증서 · 노드 간 리스너(mTLS ApiServer)를 만든다.
#include <csignal>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "api/api_server.h"
#include "auth/auth.h"
#include "cluster/peer_link.h"
#include "nvrtls/test_pki.h"
#include "nvrtls/tls_provider.h"

namespace peertest {

namespace tpki = nvr::tls::testing;

// 상대가 끊은 TLS 연결에 close_notify 를 쓰는 httplib 클라이언트가 시험 프로세스를 SIGPIPE 로 죽이지 않게 한다
// (nvr-server 의 main 과 같다).
inline void ignoreSigpipe() {
#ifndef _WIN32
  std::signal(SIGPIPE, SIG_IGN);
#endif
}

// node_id 마다의 노드 인증서(URI SAN urn:nvr:node:<id>)와 그 CA
struct Pki {
  tpki::Pki pki;
  Pki(const std::filesystem::path& dir, const std::vector<std::string>& ids) : pki(tpki::makePki(dir, ids)) {}

  // id 의 노드 인증서로 만든 공급자 — 받는 쪽은 allowed 의 node_id 만 받는다(mTLS).
  std::shared_ptr<nvr::tls::TlsProvider> provider(const std::string& id, const std::vector<std::string>& allowed) const {
    auto c = tpki::loadConfig(pki.nodes.at(id), pki.ca_cert);
    c.mtls = true;
    c.allowed_node_ids = allowed;
    return nvr::tls::TlsProvider::create(c);
  }
  nvr::server::cluster::PeerTls tls(const std::string& id) const {
    auto c = tpki::loadConfig(pki.nodes.at(id), pki.ca_cert);
    return {nvr::tls::TlsProvider::create(c), c.ca_pem};
  }
};

struct Reply {
  int status = 0;  // 0 = 닿지 않았다(TLS 거절 포함)
  nlohmann::json body;
  std::string code() const {
    return body.is_object() && body.contains("error") ? body["error"].value("code", "") : "";
  }
};

// as 의 노드 인증서로 127.0.0.1:port 의 노드 expect 에게 요청한다.
inline Reply peerCall(const nvr::server::cluster::PeerTls& as, uint16_t port, const std::string& expect,
                      const std::string& method, const std::string& path, const std::string& body = {}) {
  auto r = nvr::server::cluster::peerRequest(as, "https://127.0.0.1:" + std::to_string(port), expect, method, path,
                                             body, 5000, 15000);
  Reply out;
  out.status = r.status;
  out.body = nlohmann::json::parse(r.body, nullptr, false);
  return out;
}

}  // namespace peertest
