#pragma once
// 관리(설정) 이중화(계약 9, PRD R7.1 · R7.2): 하트비트 · 임대(lease) · 증인 · 승격 · 펜싱 · oplog 복제 · 스냅숏 재동기.
// 노드 사이 요청은 X-NVR-Cluster-Secret 헤더로 확인한다. 라우트는 생성자에서 ApiServer 에 등록하므로
// ApiServer::start 전에 만든다.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "api/api_server.h"
#include "db/database.h"
#include "nvrcore/dto.h"

namespace nvr::server::cluster {

struct ClusterConfig {
  std::string role;  // primary | standby | archive
  std::string node_id, node_name;
  std::string self_url;   // https://h:p
  std::string media_url;  // tls://h:p
  std::vector<std::string> peers;
  // 피어 REST(https://) 인증서를 검증할 CA PEM. 비면 시스템 신뢰 저장소만 쓴다.
  // 노드 간 통신이 전용 포트의 상호 인증 TLS(노드 인증서 · 클러스터 CA)로 옮겨 가면 없어질 임시 경로다.
  std::string ca_pem;
  std::string witness;  // http://… 면 HTTP 응답, tcp://h:p 면 연결이 되면 보이는 것
  std::string secret;
  int heartbeat_ms = 1000, lease_ms = 5000, fail_threshold = 3, resync_threshold = 10000;
};

class ClusterService {
 public:
  ClusterService(db::Database& db, api::ApiServer& api, ClusterConfig cfg);
  // stop 하고 쓰기 가드를 "거절"로 바꾼다. 라우트가 this 를 쓰므로 ApiServer 를 먼저 멈춘다.
  ~ClusterService();
  ClusterService(const ClusterService&) = delete;
  ClusterService& operator=(const ClusterService&) = delete;

  // primary 는 active(epoch=max(저장값,1)), 나머지는 standby 로 시작한다. 첫 하트비트는 돌아오기 전에 한 번 돈다 —
  // 다시 띄운 옛 active 가 더 큰 epoch 를 보고 쓰기를 받기 전에 내려오게 하려는 것이다. stop 뒤 다시 부를 수 있다.
  void start();
  void stop();
  bool isActive() const { return active_; }
  int64_t epoch() const { return epoch_; }
  // 자기와 피어의 {id, url, media, role}. role: active | standby | unknown(피어 하트비트 실패)
  std::vector<nvr::dto::ClusterNode> nodes() const;
  // 계약 밖 — GET /api/v1/cluster/status 본문(역할 · epoch · 피어 · 복제 지연)
  nlohmann::json status() const;
  // 역할이 바뀔 때(승격 · 펜싱 · 수동 전환) 작업 스레드나 요청 스레드에서 부른다. start 때의 처음 역할로는 부르지
  // 않는다(isActive() 를 본다). start 전에 정하고, 안에서 switchover 를 부르지 않는다(같은 잠금).
  std::function<void(bool active)> on_role_change;

 private:
  struct Peer {
    std::string url, node, media, role = "unknown";
    int64_t epoch = 0, oplog_seq = 0, last_ok_us = 0;
  };

  void registerRoutes();
  bool secretOk(const httplib::Request& req) const;
  nlohmann::json heartbeatJson() const;
  void run();
  void round();
  void replicateFrom(const std::string& url, int64_t active_seq);
  bool witnessVisible() const;
  void promote(const char* reason);
  void setRole(bool active, int64_t epoch, const char* reason);
  bool switchover(std::string* error);

  db::Database& db_;
  api::ApiServer& api_;
  ClusterConfig cfg_;

  std::atomic<bool> active_{false};
  std::atomic<int64_t> epoch_{0};

  // 하트비트 한 바퀴 · 승격 · 수동 전환을 한 줄로 세운다. 피어에게 답하는 라우트(heartbeat · oplog · snapshot)는
  // 이것을 잡지 않는다 — 두 노드가 서로 요청을 기다리며 막히지 않게.
  std::mutex work_mu_;
  mutable std::mutex mu_;  // 아래 상태
  std::vector<Peer> peers_;
  std::string active_url_;     // 마지막으로 본 active 피어
  int fails_ = 0;              // active 를 못 본 채 피어 하트비트가 실패한 연속 횟수
  int64_t last_active_us_ = 0;  // 마지막으로 active 를 본 시각(임대 계산)
  int64_t repl_lag_ = 0, repl_ok_us_ = 0, snapshots_ = 0;
  std::string repl_error_;

  std::mutex run_mu_;
  std::condition_variable run_cv_;
  bool stopping_ = false;
  std::thread thread_;
};

}  // namespace nvr::server::cluster
