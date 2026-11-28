#include "app/join_token_command.h"

#include <cstdlib>

#include "app/node_keys.h"
#include "cluster/join_token.h"
#include "nvrcore/log.h"
#include "nvrtls/cert_store.h"

namespace nvr::server::app {

int runJoinTokenCommand(const Config& cfg, db::Database& db, nvr::store::KeyStore& keys, auth::AuditLog& audit,
                        std::ostream& out) {
  const std::string node_id = cfg.node_id.empty() ? keys.nodeId() : cfg.node_id;
  KekTlsKeyWrap wrap(keys, node_id, "node");
  nvr::tls::CertStore certs(cfg.data_dir / "tls" / "node", wrap);
  if (!certs.clusterCa()) certs.createClusterCa(cfg.node_name.empty() ? node_id : cfg.node_name);
  std::string url = cfg.cluster.self_url;
  if (url.empty()) {
    const char* host = std::getenv("COMPUTERNAME");
    if (!host) host = std::getenv("HOSTNAME");
    url = "https://" + std::string(host ? host : "localhost") + ":" + std::to_string(cfg.peer_port);
  }
  const std::string fp = cluster::caFingerprint(certs.clusterCaPem());
  const auto t = cluster::JoinTokenStore(db).issue(url, fp);
  auth::AuditEvent ev;
  ev.action = "cluster.join_token";
  ev.category = "security";
  ev.target = node_id;
  ev.detail = {{"url", url}, {"ca_fp", fp}, {"exp_us", t.exp_us}};
  audit.write(ev);
  nvr::log::json({{"event", "cluster.join_token"}, {"url", url}, {"exp_us", t.exp_us}});
  out << cluster::encodeJoinToken(t) << "\n";
  return 0;
}

}  // namespace nvr::server::app
