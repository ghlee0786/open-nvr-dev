#pragma once
// nvr-server.json 의 "cluster" 절(PRD R7.1 · R7.2 · R14). app/config.cpp 가 parseClusterConfig 로 읽는다.
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace nvr::server::cluster {

struct ClusterSettings {
  // member(관리 + 녹화) · witness(임대 투표 · 보관함만) · archive(임대에 참여하지 않음).
  // peers · witness 가 모두 비면 단일 구성이다(임대 없이 언제나 Active, /cluster/* · 노드 간 리스너 없음 — R21.5).
  std::string role = "member";
  int priority = 0;            // 되돌림 대상 선호 · 찬 시동의 마지막 비교값일 뿐 — 시작할 때 Active 를 차지하지 않는다
  bool auto_failback = false;  // 자동 되돌림(기본 끔 — 되돌림은 수동 전환)
  int fenced_media_grace_s = 30;  // fenced 가 된 뒤 열린 Media 를 닫기까지
  // 노드 간(peer_port, mTLS) 상대. 설정은 [{"node_id","url":"https://h:7444"}] 이고 peers[i] 의 노드 id 가 peer_ids[i] 다.
  // 받는 쪽은 클라이언트 인증서의 node_id 가 peer_ids 에 있을 때만 받는다(증인은 peers 에 받을 member 노드를 둔다).
  std::vector<std::string> peers, peer_ids;
  std::string witness, witness_id;  // 증인 {"node_id","url"} — url 이 비면 증인 없음
  std::string self_url, media_url;  // self_url · media_url 이 비면 bind 와 포트로 만든다
  // 시간 상수(PRD R7.2 표). 시험은 줄여서 쓴다.
  int lease_ms = 5000, heartbeat_ms = 1000, grace_ms = 1000, cold_start_wait_ms = 10000;
  // 읽으며 남긴 경고(옛 값 별칭 등). 로그는 설정을 읽은 뒤에 열리므로 서버가 시작할 때 남긴다.
  std::vector<std::string> warnings;
};

// j 는 "cluster" 객체(없으면 null). 옛 role 값 primary · standby 는 member + priority 100 · 0 으로 읽고 경고를 남긴다.
// role 이 member|witness|archive 가 아니거나 시간 값이 0 이하면 std::runtime_error, 형식이 틀리면 json::exception.
ClusterSettings parseClusterConfig(const nlohmann::json& j);

}  // namespace nvr::server::cluster
