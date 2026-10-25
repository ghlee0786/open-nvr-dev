#include "cluster/cluster_config.h"

#include <stdexcept>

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
  c.peers = j.value("peers", std::vector<std::string>{});
  c.witness = j.value("witness", "");
  // 옛 tcp:// 증인(연결만 되면 보인다고 본 것)은 임대 표를 줄 수 없다 — 증인 nvr-server 의 REST 주소여야 한다.
  if (!c.witness.empty() && c.witness.rfind("http://", 0) != 0 && c.witness.rfind("https://", 0) != 0)
    throw std::runtime_error("cluster.witness 는 증인(cluster.role=witness) nvr-server 의 http(s):// 주소여야 한다");
  c.secret = j.value("secret", "");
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
