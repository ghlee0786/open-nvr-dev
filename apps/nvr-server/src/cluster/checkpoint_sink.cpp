#include "cluster/checkpoint_sink.h"

#include <nlohmann/json.hpp>

namespace nvr::server::cluster {

using nlohmann::json;

PeerCheckpointSink::PeerCheckpointSink(std::vector<ClusterConfig::Endpoint> peers, PeerTls tls, int timeout_ms)
    : peers_(std::move(peers)), tls_(std::move(tls)), timeout_ms_(timeout_ms) {}

bool PeerCheckpointSink::send(const auth::AuditCheckpoint& cp, std::string* error) {
  const std::string body = json(cp).dump();
  bool ok = false;
  std::string why;
  for (const auto& p : peers_) {
    const auto r = peerRequest(tls_, p.url, p.node_id, "POST", "/api/v1/cluster/audit-checkpoint", body, timeout_ms_,
                               timeout_ms_);
    if (r.status == 200) {
      ok = true;
      continue;
    }
    why += (why.empty() ? "" : "; ") + p.node_id + ": " + (r.status ? "HTTP " + std::to_string(r.status) : "닿지 않음");
  }
  if (!ok && error) *error = peers_.empty() ? "피어가 없다" : why;
  return ok;
}

std::optional<auth::AuditCheckpoint> PeerCheckpointSink::latest() {
  std::optional<auth::AuditCheckpoint> best;
  for (const auto& p : peers_) {
    const auto r = peerRequest(tls_, p.url, p.node_id, "GET", "/api/v1/cluster/audit-checkpoint", {}, timeout_ms_,
                               timeout_ms_);
    if (r.status != 200) continue;
    const auto j = json::parse(r.body, nullptr, false);
    if (!j.is_object()) continue;
    auto cp = j.get<auth::AuditCheckpoint>();
    if (!best || cp.seq > best->seq) best = std::move(cp);
  }
  return best;
}

}  // namespace nvr::server::cluster
