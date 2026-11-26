#pragma once
// 감사 체크포인트를 이중화 피어로 보내는 싱크(PRD R8.11 노드 밖 앵커). 피어마다 노드 간 리스너(7444 mTLS)의
// POST /api/v1/cluster/audit-checkpoint 로 보내고, latest() 는 피어들이 이 노드 몫으로 받아 둔 것 가운데 seq 가 가장 큰
// 것을 GET 으로 되읽는다. 감사 쓰기 경로에서 불리므로 시간 초과를 짧게 둔다.
#include <optional>
#include <string>
#include <vector>

#include "auth/audit_log.h"
#include "cluster/cluster_service.h"

namespace nvr::server::cluster {

class PeerCheckpointSink : public auth::IAuditCheckpointSink {
 public:
  PeerCheckpointSink(std::vector<ClusterConfig::Endpoint> peers, PeerTls tls, int timeout_ms = 2000);
  // 피어 하나라도 받으면 true. 모두 실패하면 error 에 피어별 까닭.
  bool send(const auth::AuditCheckpoint& cp, std::string* error) override;
  std::optional<auth::AuditCheckpoint> latest() override;

 private:
  std::vector<ClusterConfig::Endpoint> peers_;
  PeerTls tls_;
  int timeout_ms_;
};

}  // namespace nvr::server::cluster
