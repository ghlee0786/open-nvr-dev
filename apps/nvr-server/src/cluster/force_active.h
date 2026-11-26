#pragma once
// 이중 장애 비상 수단(PRD R7.2): `nvr-server cluster force-active --reason "…"`.
// 노드 로컬 nvr.db 에 epoch + 1 · epoch_history(reason=force) · 강제 요청(cluster_state "cluster.force")을 남긴다.
// 도는 서버(또는 다음에 뜨는 서버)의 ClusterService 가 이 요청을 보고 임대 없이 Active 가 되며, 그때 감사
// cluster.force_active 를 남긴다(감사 키는 KEK 로 감싸 서버만 연다).
#include <filesystem>
#include <string>

namespace nvr::server::cluster {

// cluster_state 의 강제 요청 키 — 값은 {"epoch", "reason", "requested_us", "os_user", "local_admin"} JSON
inline constexpr const char* kForceKey = "cluster.force";

// 성공하면 0(새 epoch 를 로그로 남긴다), DB 를 열거나 쓰지 못하면 1, reason 이 비면 2.
// node_id 가 비면 nvr.db 의 node.uuid 를 쓴다(서버와 같은 규칙).
// who 는 명령을 친 OS 사용자 · 로컬 관리자 확인 방법 — 요청에 실어 적용하는 서버가 감사에 남긴다.
struct ForceRequester {
  std::string os_user, local_admin;
};
int forceActive(const std::filesystem::path& nvr_db, const std::string& node_id, const std::string& reason,
                const ForceRequester& who = {});

}  // namespace nvr::server::cluster
