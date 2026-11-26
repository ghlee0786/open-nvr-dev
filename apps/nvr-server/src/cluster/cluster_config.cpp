#include "cluster/cluster_config.h"

#include <stdexcept>
#include <tuple>
#include <utility>

namespace nvr::server::cluster {

using nlohmann::json;

ClusterSettings parseClusterConfig(const json& j) {
  ClusterSettings c;
  if (!j.is_object()) return c;
  c.role = j.value("role", c.role);
  // priority 를 함께 적었으면 그 값을 따른다 — 별칭은 옛 설정 파일을 그대로 읽게 하려는 것뿐이다.
  if (c.role == "primary" || c.role == "standby") {
    const int alias_priority = c.role == "primary" ? 100 : 0;
    c.warnings.push_back("cluster.role \"" + c.role + "\" 은 옛 값이다 — member + priority " +
                         std::to_string(alias_priority) + " 로 읽는다(시작은 언제나 standby)");
    c.priority = alias_priority;
    c.role = "member";
  }
  if (c.role != "member" && c.role != "witness" && c.role != "archive")
    throw std::runtime_error("cluster.role 은 member|witness|archive 중 하나여야 한다(옛 값 primary · standby 도 받는다)");
  c.priority = j.value("priority", c.priority);
  c.auto_failback = j.value("auto_failback", c.auto_failback);
  c.fenced_media_grace_s = j.value("fenced_media_grace_s", c.fenced_media_grace_s);
  // 노드 간 요청은 노드 인증서(mTLS)로만 확인한다 — 상대마다 인증서의 node_id 와 노드 간 리스너 주소를 둔다.
  auto endpoint = [](const json& e, const char* what) {
    if (!e.is_object() || !e.contains("node_id") || !e.contains("url"))
      throw std::runtime_error(std::string("cluster.") + what +
                               " 는 {\"node_id\", \"url\":\"https://<호스트>:<peer_port>\"} 이다(노드 간 mTLS — 주소만으로는 받을 노드를 정할 수 없다)");
    auto id = e.at("node_id").get<std::string>(), url = e.at("url").get<std::string>();
    // 옛 tcp:// 증인 · 평문 http:// 피어는 받지 않는다 — 노드 간은 TLS(노드 인증서)뿐이다.
    if (id.empty() || url.rfind("https://", 0) != 0)
      throw std::runtime_error(std::string("cluster.") + what + " 의 node_id 가 비었거나 url 이 https:// 가 아니다");
    return std::make_pair(std::move(id), std::move(url));
  };
  if (auto p = j.find("peers"); p != j.end() && !p->is_null()) {
    if (!p->is_array()) throw std::runtime_error("cluster.peers 는 배열이다");
    for (const auto& e : *p) {
      auto [id, url] = endpoint(e, "peers[]");
      c.peer_ids.push_back(std::move(id));
      c.peers.push_back(std::move(url));
    }
  }
  if (auto w = j.find("witness"); w != j.end() && !w->is_null()) std::tie(c.witness_id, c.witness) = endpoint(*w, "witness");
  if (j.contains("secret"))
    c.warnings.push_back("cluster.secret(공유 비밀)은 더 이상 쓰지 않는다 — 노드 간 요청은 노드 인증서(mTLS)로 확인한다");
  c.self_url = j.value("self_url", "");
  c.media_url = j.value("media_url", "");
  c.lease_ms = j.value("lease_ms", c.lease_ms);
  c.heartbeat_ms = j.value("heartbeat_ms", c.heartbeat_ms);
  c.grace_ms = j.value("grace_ms", c.grace_ms);
  c.cold_start_wait_ms = j.value("cold_start_wait_ms", c.cold_start_wait_ms);
  if (c.lease_ms <= 0 || c.heartbeat_ms <= 0 || c.grace_ms < 0 || c.cold_start_wait_ms < 0 ||
      c.fenced_media_grace_s < 0)
    throw std::runtime_error("cluster 의 시간 값(lease_ms · heartbeat_ms · grace_ms · cold_start_wait_ms · "
                             "fenced_media_grace_s)이 틀렸다");
  // 갱신 주기가 임대보다 길면 갱신 사이에 임대가 끝나 Active 가 스스로 격리된다.
  if (c.heartbeat_ms >= c.lease_ms) throw std::runtime_error("cluster.heartbeat_ms 는 lease_ms 보다 짧아야 한다");
  return c;
}

}  // namespace nvr::server::cluster
