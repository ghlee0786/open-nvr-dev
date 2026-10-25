#pragma once
// 증인(witness, PRD R7.2 · R7.4 · R7.9): 임대 투표(compare-and-swap) · epoch 이력 · 보안 변경 보관함(hold).
// 노드 사이 요청은 X-NVR-Cluster-Secret 헤더로 확인한다(노드 인증서 mTLS 는 T3 가 덧씌운다). 라우트는 생성자에서
// ApiServer 에 등록하므로 ApiServer::start 전에 만든다.
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#include "api/api_server.h"

struct sqlite3;

namespace nvr::server::cluster {

struct WitnessConfig {
  std::filesystem::path db_path;  // witness.db
  std::string secret;             // 비면 노드 사이 요청을 아무것도 받지 않는다
  int lease_ms = 5000;            // 임대 길이 L
  int grace_ms = 1000;            // 투표자 여유 Δ — 마지막 약속 + L + Δ 가 지나야 다른 노드에 표를 준다
};

// POST /api/v1/witness/lease · POST /api/v1/witness/hold · GET /api/v1/witness/holds?after=&limit=
// 임대 만료는 이 프로세스의 단조 시계로만 판단한다. 다시 띄우면 남은 시간을 알 수 없으므로 holder 가 있던 임대는
// 시작 시각부터 L + Δ 동안 유효한 것으로 본다(옛 holder 가 그동안 갱신하던 중일 수 있다).
class WitnessService {
 public:
  WitnessService(api::ApiServer& api, WitnessConfig cfg);
  // 라우트가 this 를 쓰므로 ApiServer 를 먼저 멈춘다.
  ~WitnessService();
  WitnessService(const WitnessService&) = delete;
  WitnessService& operator=(const WitnessService&) = delete;

 private:
  void registerRoutes();
  nlohmann::json lease(const nlohmann::json& body);
  nlohmann::json leaseJson(bool granted) const;
  void commitLease(const std::string& holder, int64_t epoch, const std::string& history_reason,
                   const std::string& prev_node, int64_t start_seq);

  WitnessConfig cfg_;
  api::ApiServer& api_;
  sqlite3* db_ = nullptr;
  std::mutex mu_;  // 임대 CAS 를 한 줄로 세운다(아래 상태 · witness.db 쓰기)
  std::string holder_;
  int64_t epoch_ = 0;
  int64_t deadline_us_ = 0;  // nvr::monotonicUs 기준 약속 만료(L + Δ 포함)
};

// WitnessClient 응답. reachable 은 증인이 HTTP 로 답했는가(상태 코드와 관계없이)이다 — 연결 · 시간 초과면 false.
struct WitnessLease {
  bool reachable = false;
  int status = 0;  // HTTP 상태(401 = 비밀 불일치). 닿지 않았으면 0
  bool granted = false;
  std::string holder;
  int64_t epoch = 0;
  int lease_ms = 0, remaining_ms = 0;
};

struct WitnessHold {
  int64_t epoch = 0, seq = 0;
  std::string node;
  std::vector<uint8_t> blob;  // CK 로 AEAD 한 암호문 — 증인은 해석하지 않는다
  int64_t created_us = 0;
};

struct WitnessHoldReply {
  bool reachable = false;
  int status = 0;
  bool stored = false;  // 200 이면 COMMIT(fsync) 뒤다
  std::string holder;   // 거절(409)이면 증인이 아는 holder · epoch
  int64_t epoch = 0;
};

struct WitnessHolds {
  bool reachable = false;
  int status = 0;
  std::vector<WitnessHold> holds;  // seq 오름차순(같은 seq 면 epoch 오름차순)
};

class WitnessClient {
 public:
  // base_url: http(s)://h:p. 임대 판단이 늦어지지 않게 연결 · 읽기 시간 초과를 짧게 둔다.
  // ca_pem 은 https 증인의 인증서를 검증할 CA(비면 시스템 신뢰 저장소).
  WitnessClient(std::string base_url, std::string secret, int timeout_ms = 1000, std::string ca_pem = {});

  WitnessLease acquire(const std::string& node, int64_t epoch_seen, int priority, int64_t oplog_seq,
                       const std::string& reason = {});
  WitnessLease renew(const std::string& node, int64_t epoch);
  WitnessLease transfer(const std::string& node, int64_t epoch, const std::string& to, int64_t start_seq,
                        const std::string& reason = "switchover");
  WitnessLease release(const std::string& node, int64_t epoch);
  WitnessHoldReply hold(const std::string& node, int64_t epoch, int64_t seq, const std::vector<uint8_t>& blob);
  WitnessHolds holds(int64_t after_seq, int limit = 1000);

 private:
  WitnessLease lease(const nlohmann::json& body);

  std::string base_, secret_, ca_pem_;
  int timeout_ms_;
};

}  // namespace nvr::server::cluster
