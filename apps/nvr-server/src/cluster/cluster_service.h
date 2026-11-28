#pragma once
// 관리(설정) 이중화(PRD R7.1 · R7.2 · R7.3): 하트비트 · 임대(lease) · 증인 · 자기 펜싱 · 승격 · 수동 전환 · oplog 복제 ·
// 스냅숏 재동기 · 감사 체크포인트 보관(R8.11). 노드 사이 요청은 노드 간 리스너(peer_port 7444, mTLS)에만 등록하고
// 클라이언트 인증서의 node_id 가 피어 목록에 있을 때만 받는다(R7.9 · R17.4). 사용자 경로(status · switchover)는 REST(7443).
// 단일 구성은 /cluster/* 를 하나도 등록하지 않는다(R21.5). 라우트는 생성자에서 등록하므로 ApiServer::start 전에 만든다.
//
// 임대: 자기 표 + 투표자(피어 · 증인) 1곳 이상. Active 는 heartbeat_ms 마다 투표자 모두에 병렬로 갱신하고, 받아 준
// 마지막 갱신을 "보낸" 시각(단조 시계) + lease_ms 가 지나면 곧바로 fenced 가 된다. 획득은 증인의 CAS 로만 한다(epoch 가
// 한 곳에서만 오른다). peers · witness 가 모두 비면 단일 구성으로 보고 임대 없이 언제나 Active 다.
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "api/api_server.h"
#include "auth/audit_log.h"
#include "cluster/peer_link.h"
#include "cluster/witness_service.h"
#include "db/database.h"
#include "nvrcore/dto.h"

namespace nvr::server::cluster {

// R7.1 의 실행 상태. 하트비트 · 상태 응답에는 stateName 으로 낸다.
enum class State { Standby, Candidate, Active, Fenced, Syncing };
const char* stateName(State s);

// 노드 로컬(cluster_state) 키 — Standby 의 표(임대 기록). 다시 띄우면 기록된 holder 는 시작부터 L + Δ 동안 유효로 본다.
inline constexpr const char* kVoteHolderKey = "lease.holder";
inline constexpr const char* kVoteEpochKey = "lease.epoch";
// 노드 로컬(cluster_state) 키 접두 — 피어가 보낸 감사 체크포인트(R8.11 노드 밖 앵커). 뒤에 보낸 노드 id 를 붙인다.
inline constexpr const char* kPeerCheckpointKey = "audit.checkpoint.";

// epoch_history(0031) 한 행. 같은 epoch 가 있으면 덮어쓴다(증인과 같은 값을 다시 적는 경우).
void recordEpoch(db::Database& db, int64_t epoch, const std::string& node, int64_t start_seq, const std::string& reason,
                 const std::string& prev_node);

struct ClusterConfig {
  std::string role = "member";  // member | archive(임대에 참여하지 않는다)
  std::string node_id, node_name;
  std::string self_url;   // https://h:p — 클라이언트에 알리는 REST 주소(하트비트 url)
  std::string media_url;  // tls://h:p
  // 노드 간 상대(노드 간 리스너 https://h:7444 와 그 노드 인증서의 node_id). 받는 쪽도 이 목록의 node_id 만 받는다.
  struct Endpoint {
    std::string node_id, url;
  };
  std::vector<Endpoint> peers;
  Endpoint witness;  // url 이 비면 증인 없음(role=witness 인 nvr-server)
  PeerTls tls;       // 거는 쪽 노드 인증서 · 클러스터 CA
  int priority = 0;
  bool auto_failback = false;  // 자동 되돌림(R7.2, 설정 cluster.auto_failback — 기본 끔)
  // 시간 상수(PRD R7.2). 시험은 줄여서 쓴다.
  int heartbeat_ms = 1000, lease_ms = 5000, grace_ms = 1000, fail_threshold = 3, acquire_retry_ms = 500,
      cold_start_wait_ms = 10000, switchover_catchup_ms = 10000, crypto_fail_ms = 60000;
  // 암호 모듈 상태. 비면 kc_get_state() == KC_STATE_APPROVED(시험이 바꿔 넣는다).
  std::function<bool()> crypto_ok;
  // 반동기(PRD R7.4): 보안 쓰기는 Standby 확인을 ack_wait_ms 기다리고, 없으면 증인 보관함에 맡긴다. 전체 상한
  // replication_timeout_ms 를 넘기면 504 replication_pending. hold_seal 은 보관함 항목을 CK 로 AEAD 하는 함수(서버 —
  // ConfigSecretBox). 비면 보관함을 쓰지 않는다.
  int ack_wait_ms = 1000, replication_timeout_ms = 2000;
  int hold_page = 1000;  // 승격 때 증인 보관함을 이만큼씩 끝까지 읽는다
  // 이보다 오래된 보관 항목(증인 created_us)은 보지 않는다 — oplog 보존(7일)과 같은 나이: 그때면 복제 · 앞 승격이 처리했고
  // 그 seq · origin 은 보존 정리로 지워져 가졌는지 알 수 없다(리뷰 F2).
  int64_t hold_max_age_ms = int64_t{7} * 24 * 3600 * 1000;
  // oplog 보존(R7.4): Active 만 oplog_prune_interval_ms 마다 최근 oplog_retention_ms 와 최소 oplog_min_keep 건을 남기고
  // 그 앞을 잘라 낸다(oplog_base_seq). 시험은 줄여서 쓴다.
  int64_t oplog_retention_ms = int64_t{7} * 24 * 3600 * 1000;
  int64_t oplog_min_keep = 100000;
  int oplog_prune_interval_ms = 600000;
  int64_t oplog_prune_batch = 5000;  // 한 트랜잭션에 지우는 상한 — 쪽 사이에 쓰기 · 복제가 지나간다
  int discarded_tail_max = 10;       // 버린 꼬리 로컬 보관 개수 상한(넘으면 오래된 것부터 지우고 감사)
  int promote_blocked_rounds = 5;    // 승격이 연속 이만큼 실패하면 감사 cluster.promote_blocked · status promote_blocked
  // CK 합류 배포(R1.5): ck_export 는 이 노드의 CK 버전들 {keys:[{version, state, key(base64)}]}(Active 가 노드 간 API 로
  // 내준다), ck_import 는 Active 에서 받은 묶음을 같은 버전으로 자기 KEK 에 감싼다. 비면 배포하지 않는다.
  std::function<nlohmann::json()> ck_export;
  std::function<void(const nlohmann::json&)> ck_import;
  // 받은 뒤 이 노드에서 CK 로 열리지 않는 봉인 수(카메라 비밀번호 등 — 서버가 센다). 비면 세지 않는다.
  std::function<int()> ck_check;
  std::function<std::vector<uint8_t>(std::string_view aad, const std::vector<uint8_t>& plain)> hold_seal;
  // 보관함 항목 열기(승격 때 재기록 — R7.4). 열 수 없으면 nullopt.
  std::function<std::optional<std::vector<uint8_t>>(std::string_view aad, const std::vector<uint8_t>& blob)> hold_open;
};

class ClusterService {
 public:
  // api 는 REST(7443 — status · switchover), peer_api 는 노드 간 리스너(7444 mTLS — heartbeat · lease · oplog · snapshot ·
  // audit-checkpoint). 단일 구성이면 아무것도 등록하지 않고 peer_api 는 nullptr 이어도 된다(아니면 std::invalid_argument).
  ClusterService(db::Database& db, api::ApiServer& api, api::ApiServer* peer_api, ClusterConfig cfg);
  // stop 하고 쓰기 가드를 "거절"로 바꾼다. 라우트가 this 를 쓰므로 ApiServer 를 먼저 멈춘다.
  ~ClusterService();
  ClusterService(const ClusterService&) = delete;
  ClusterService& operator=(const ClusterService&) = delete;

  // 언제나 standby 로 시작한다(저장된 epoch · priority 로 Active 가 되지 않는다). 첫 하트비트는 돌아오기 전에 한 번
  // 돈다 — 다시 띄운 옛 Active 가 지금의 epoch 를 곧바로 따르게. 단일 구성만 곧바로 Active 다. stop 뒤 다시 부를 수 있다.
  void start();
  void stop();
  State state() const { return state_; }
  // 임대를 가진 Active 인가(설정 쓰기 · 로그인 · 티켓 · 규칙 엔진의 조건). 마감은 부를 때마다 단조 시계로 본다 —
  // 작업 스레드가 늦어도 마감이 지나면 곧바로 false 다.
  bool holdsLease() const;
  // 옛 이름 — holdsLease() 와 같다(api 라우트가 쓴다).
  bool isActive() const { return holdsLease(); }
  int64_t epoch() const { return epoch_; }
  // 자기와 피어의 {id, url, media, role}. role 은 실행 상태(stateName) — 피어 하트비트가 실패하면 unknown
  std::vector<nvr::dto::ClusterNode> nodes() const;
  // GET /api/v1/cluster/status 본문(상태 · epoch · 임대 · 표 · 피어 · 복제 지연)
  nlohmann::json status() const;
  // SSE cluster 본문(on_event 와 같은 모양)
  nlohmann::json clusterEvent(const std::string& event) const;
  // conflict 대장이 바뀌었다 — SSE cluster event conflict_ledger{pending}(H2-B2). DB 트랜잭션 밖에서 부른다.
  void emitLedger();

  // 상태가 바뀔 때(승격 · 펜싱 · 내려옴 · 수동 전환) 작업 스레드나 요청 스레드에서 부른다. start 때의 처음 상태로는
  // 부르지 않는다. start 전에 정하고, 안에서 이 객체의 상태를 바꾸지 않는다(같은 잠금).
  std::function<void(State)> on_state_change;
  // 감사 이벤트(cluster.acquire · cluster.fenced · cluster.switchover · cluster.force_active ·
  // cluster.split_brain_detected). start 전에 정한다.
  std::function<void(const auth::AuditEvent&)> on_audit;
  // SSE cluster 본문(R12.4) {state, epoch, active_node, nodes:[{id, state}], event, peer?} — 상태가 바뀔 때(event:
  // switchover · failover · fenced · conflict)와 피어 하트비트가 끊기거나 돌아올 때(peer_down · peer_up, peer = 그 노드).
  // start 전에 정한다. 상태 전이는 전이 잠금 안에서 부르므로 이 객체의 상태를 바꾸지 않는다.
  std::function<void(const nlohmann::json&)> on_event;
  // 이 노드가 카메라별로 연 RTSP 세션 수 {camera_id: n} — 하트비트 camera_sessions(R20.2). start 전에 정한다. 없으면 빈 값.
  std::function<nlohmann::json()> camera_sessions;
  // 이 노드가 지금 녹화하고 있는 카메라 id 배열 — 하트비트 recording_digest(R7.3). start 전에 정한다. 없으면 빈 배열.
  std::function<nlohmann::json()> recording_digest;
  // 녹화 채널이 세션 한도로 막힌 카메라 id 배열 — 하트비트 record_blocked(H5-4). start 전에 정한다. 없으면 빈 배열.
  std::function<nlohmann::json()> record_blocked;
  // 이 노드의 녹화 카메라 수 · 라이브 중계 수 · 부하 {cameras, live_relay, cpu_pct, rx_mbps, write_mbs} — 하트비트와
  // GET /cluster/status 에 싣는다(S14). 없는 값은 뺀다.
  std::function<nlohmann::json()> node_load;

  // 피어가 하트비트로 알린 그 카메라의 세션 수 합(R20.2 — 모든 노드의 세션 합). 마지막으로 하트비트를 받은 지 max_age_us 안의
  // 피어만 센다(끊긴 노드의 세션은 카메라의 Session timeout 동안 남으므로 부르는 쪽이 그 길이를 정한다).
  int peerCameraSessions(const std::string& camera_id, int64_t max_age_us) const;
  // Active 피어의 마지막 하트비트 recording_digest. Active 피어가 없거나 그 하트비트가 max_age_us 보다 오래되면 nullopt
  // (확인할 수 없음 — 내려간 노드는 계속 녹화한다, R7.3).
  std::optional<std::set<std::string>> activeRecordingDigest(int64_t max_age_us) const;
  // Active 피어의 마지막 하트비트 record_blocked 와 그 하트비트를 받은 시각(벽시계 µs — 하트비트마다 다르다). 없거나 오래되면
  // nullopt(H5-4 양보는 같은 하트비트를 두 번 세지 않는다).
  struct ActiveBlocked {
    std::set<std::string> cameras;
    int64_t heartbeat_us = 0;
  };
  std::optional<ActiveBlocked> activeRecordBlocked(int64_t max_age_us) const;
  // node 가 하트비트 recording_digest 에 카메라를 마지막으로 넣은 시각(벽시계 µs) — 그 노드가 사라져도 남는다(전환 공백 H5-2).
  std::map<std::string, int64_t> peerRecordingSeen(const std::string& node) const;
  // 마지막으로 Active 가 된 까닭(bootstrap · reacquire · failover · switchover · force), 그 앞 Active(모르거나 자기면 빈 값), epoch.
  struct Activation {
    std::string reason, from;
    int64_t epoch = 0;
  };
  Activation lastActivation() const;

 private:
  struct Peer {
    std::string url, node, api, media, state = "unknown";  // url = 노드 간 주소, api = 하트비트가 알린 REST 주소
    int64_t epoch = 0, oplog_seq = 0, last_ok_us = 0;
    int priority = 0;
    std::map<std::string, int> camera_sessions;  // 마지막 하트비트의 camera_sessions
    std::set<std::string> recording_digest;      // 마지막 하트비트의 recording_digest
    std::set<std::string> record_blocked;        // 마지막 하트비트의 record_blocked
    std::map<std::string, int64_t> recording_seen_us;  // 카메라 → digest 에서 마지막으로 본 시각(지우지 않음)
    nlohmann::json load = nlohmann::json::object();  // 마지막 하트비트의 cameras · live_relay · 부하
    double rtt_ms = -1;                               // 마지막으로 받은 하트비트의 왕복(못 받았으면 앞 값)
    std::optional<bool> can_promote;                  // 마지막 하트비트의 can_promote(S14c)
    int failures = 0;                                 // 연속으로 못 받은 하트비트 수
    int64_t acked_seq = -1;                           // 롱 폴링 oplog 요청의 after(그 피어의 확인, R7.4) — 없으면 -1
  };
  struct Seen {
    size_t idx;
    nlohmann::json hb;
  };
  // 이 노드가 투표자로서 한 약속
  struct Vote {
    std::string holder;
    int64_t epoch = 0;
    int64_t deadline_us = 0;  // nvr::monotonicUs 기준(L + Δ 포함)
  };

  void registerRoutes(api::ApiServer* peer_api);
  nlohmann::json receiveCheckpoint(const std::string& from, const nlohmann::json& body);
  // 유지보수 모드(S14c · PRD R7.9) — 켜기는 Active 만, 끄기는 Active 또는 유지보수 중인 그 노드. 실패면 false · code(400 · 409).
  bool setMaintenance(bool enable, const std::string& node, const std::string& reason, const std::string& by, int* code,
                      std::string* error);
  // 따르는 Active 의 하트비트가 이 노드를 유지보수로 부르면 저장하고, 부르지 않으면 지운다.
  void followMaintenance(const nlohmann::json& active_hb);
  bool maintenanceOfMe() const;
  // 새 판 oplog 항목을 만났다 — syncing(schema_behind) 로(한 번만 감사).
  void enterSchemaBehind(const db::OplogEntry& e);
  // 반동기 게이트(db 커밋 훅) — 보안 쓰기면 ack · 보관함을 기다리고, 안 되면 감사 뒤 db::ReplicationPending.
  void replicationGate(int64_t seq, bool security);
  bool holdAtWitness(int64_t seq, int timeout_ms);
  // 승격한 노드가 첫 쓰기 전에 증인 보관함에서 자기에게 없는 보안 항목을 새 epoch · 새 seq 로 다시 적는다(R7.4).
  void rewriteHolds();
  // oplog 요청의 &acked=&acked_epoch=(적용한 끝 · 그 항목 epoch). 없으면 빈 값.
  std::string ackedParam();
  // 따르는 Active 에서 CK 를 받는다(처음 · Active 가 바뀌면).
  void fetchConfigKey(const ClusterConfig::Endpoint& from);
  static void zeroKeys(nlohmann::json& keys);

 public:
  // 합류(J2): 받을 노드를 실행 중에 늘린다 — 노드 간 공급자(cfg.tls.provider, 7444 받는 쪽과 같은 것)의 allowNodeId 와
  // 노드 간 라우트의 확인(requirePeer)에 함께 더한다. 이미 있으면 그대로. 하트비트 · 임대 대상(peers)은 늘리지 않는다 —
  // 다시 시작 뒤 설정 파일 cluster.peers 가 정한다. 설정 파일에 남기는 것은 부르는 쪽 몫.
  void allowPeer(const std::string& node_id);
  // 받을 노드(설정 cluster.peers + allowPeer 로 늘린 것) — 노드 간 라우트의 requirePeer 가 요청마다 본다.
  std::vector<std::string> peerIds() const;
  // 반동기 증인 보관함 요청의 시간 초과 = 마감까지 남은 시간(ms, 올림). 남은 시간이 없으면 0(요청하지 않는다).
  static int holdTimeoutMs(std::chrono::steady_clock::duration remaining);
  // 보관함 재기록 예외의 처리: 제약 위반(지금 행과 부딪침) → conflict 대장, 깨진 항목 → 못 엶으로 셈, 그 밖(BUSY · 디스크) →
  // 이번 승격을 실패시켜 다음 바퀴에 다시(건너뛰면 그 보안 변경을 잃는다)
  enum class HoldRewriteError { Conflict, Unreadable, Retry };
  static HoldRewriteError classifyHoldRewriteError(const std::exception& e);
  // 증인 클라이언트(없으면 null) — 진단 · 시험
  const WitnessClient* witnessClient() const { return witness_.get(); }

 private:
  // 돌아온 노드: 새 Active 의 epoch_history 갈래점 뒤 · 내 옛 epoch 의 로컬 항목(꼬리)을 conflict 대장에 올린다. 못 올리면 던진다
  // (스냅숏을 미룬다 — R7.4).
  void uploadTail(const ClusterConfig::Endpoint& from, const nlohmann::json& snap);
  // 새 Active: 받은 꼬리를 repl_conflicts 에 pending 으로(이미 가진 것 · 같은 원본은 건너뜀). 넣은 수.
  int receiveConflicts(const std::string& from, const nlohmann::json& entries);
  // 이 노드가 Active 가 되면 자기 이름 유지보수 기록을 지운다(promote · applyForce 뒤).
  void clearOwnMaintenance();
  bool canPromote() const;
  nlohmann::json heartbeatJson();
  nlohmann::json leaseVote(const nlohmann::json& body);
  void run();
  void round();
  std::vector<Seen> pollPeers();
  void roundActive();
  void roundPassive();
  void runPrune();  // 보존 정리 스레드(Active 만)
  bool shouldAcquire(const std::vector<Seen>& seen);
  void tryAcquire();
  void promote(int64_t epoch, const std::string& reason, const std::string& prev_node, int64_t lease_from_us);
  void applyForce();
  bool cryptoHealthy();
  void replicateFrom(const ClusterConfig::Endpoint& from, int64_t active_seq);
  // to 로 바꾼다. expect 가 있으면 지금 상태가 그것일 때만, Active 로는 epoch 가 지금보다 작지 않을 때만 바꾼다
  // (다른 스레드가 먼저 더 큰 epoch 로 내려 보낸 뒤의 늦은 결정을 버린다). 바꿨으면 true.
  bool setState(State to, int64_t epoch, const std::string& reason, std::optional<State> expect = std::nullopt);
  void saveVote(const Vote& v);
  void audit(const std::string& action, const std::string& result, const std::string& reason, nlohmann::json detail, const std::string& username = {});
  bool switchover(std::string* error, const std::string& why = {});
  // auto_failback(R7.2): Active 가 priority 높은 Standby 를 연속으로 보면 전환을 따로 돌린다(작업 스레드는 임대를 계속 갱신)
  void maybeAutoFailback();

  db::Database& db_;
  api::ApiServer& api_;
  ClusterConfig cfg_;
  const bool single_;
  std::unique_ptr<WitnessClient> witness_;

  std::atomic<State> state_{State::Standby};
  std::atomic<int64_t> epoch_{0};
  std::atomic<int64_t> lease_deadline_us_{0};  // monotonicUs — Active 일 때만 뜻이 있다
  std::atomic<bool> forced_{false};            // 단일 구성 · force-active — 임대 마감을 보지 않는다
  std::atomic<bool> writes_paused_{false};     // 수동 전환 ① 쓰기 정지
  // 분할 뇌를 보고 격리한 epoch(아니면 0). 하트비트에 실어 상대도 같은 epoch 면 함께 격리하게 한다 — 먼저 본 쪽만
  // 내려오면 다른 쪽이 그 epoch 의 쓰기를 계속 받는다.
  std::atomic<int64_t> split_epoch_{0};

  // 하트비트 한 바퀴 · 수동 전환의 이전 단계를 한 줄로 세운다. 피어에게 답하는 라우트(heartbeat · lease · oplog ·
  // snapshot)는 이것을 잡지 않는다 — 두 노드가 서로의 요청을 기다리며 막히지 않게.
  std::mutex work_mu_;
  std::mutex state_mu_;    // 상태 전이(setState)
  mutable std::mutex vote_mu_;  // vote_
  Vote vote_;
  mutable std::mutex allowed_mu_;          // allowed_extra_
  std::vector<std::string> allowed_extra_;  // allowPeer 로 늘린 노드(cfg_.peers 밖)
  mutable std::mutex mu_;  // 아래 상태
  std::vector<Peer> peers_;
  std::string active_url_;      // 마지막으로 본 active 피어
  int fails_ = 0;               // active 를 못 본 연속 바퀴 수
  bool peer_seen_ = false;      // 시작한 뒤 피어 하트비트를 한 번이라도 받았는가(찬 시동)
  int64_t started_us_ = 0;      // monotonicUs
  int64_t crypto_bad_since_us_ = 0;
  int64_t repl_lag_ = 0, repl_ok_us_ = 0, snapshots_ = 0;
  std::string repl_error_;
  std::string sync_reason_;
  nlohmann::json holds_warning_;
  std::string ck_from_;
  std::string branch_missing_;  // 갈래점 없음 감사를 한 번만(from:epoch — 작업 스레드만)
  nlohmann::json resync_blocked_;          // 스냅숏을 미룬 상태 {reason, since_us, from} 또는 null(mu_)
  nlohmann::json promote_blocked_;         // 승격이 연속 실패 {reason, since_us} 또는 null(mu_)
  Activation activation_;                  // lastActivation(mu_)
  std::string last_active_;                // 마지막으로 안 Active 노드(하트비트 · 자기 상태 — SSE failover 판정, mu_)
  int promote_fails_ = 0;                  // 연속 승격 실패(작업 스레드만)
  int64_t promote_fail_since_us_ = 0;      // 그 첫 실패 시각(작업 스레드만)
  std::atomic<bool> discard_tail_{false};  // 운영자가 꼬리 버리기를 골랐다(다음 스냅숏 때 로컬 보관 뒤 버린다)
  nlohmann::json ck_warning_;  // 받은 뒤 안 열리는 봉인이 있다 {unreadable_secrets, from, at_us} 또는 null(mu_)  // CK 를 받아 온 Active(같은 Active 에서는 다시 받지 않는다 — 작업 스레드만)  // 마지막 재기록이 다 하지 못했다 {rewritten, skipped, unreadable, unavailable, at_us} 또는 null     // syncing 의 이유(schema_behind — R7.4 · R7.8), 아니면 빈 값
  // 롱 폴링(GET /cluster/oplog?wait_ms=) — oplog 가 늘면 깨운다(db 구독).
  std::mutex oplog_mu_;
  std::condition_variable oplog_cv_;
  std::condition_variable ack_cv_;  // 피어 acked_seq 가 오르면(mu_)
  int64_t held_seq_ = 0;            // 증인 보관함에 맡긴 마지막 seq(mu_)
  int oplog_sub_ = 0;
  bool oplog_closing_ = false;  // stop() 뒤 — 기다리는 롱 폴링을 바로 깨운다(oplog_mu_)
  nlohmann::json maintenance_;  // {node, reason, by, since_us} 또는 null — 로컬 저장(cluster.maintenance)
  // whois 속도 제한(인증 없는 경로) — IP → (1초 창 시작 monotonicUs, 그 창의 요청 수)
  std::mutex whois_mu_;
  std::map<std::string, std::pair<int64_t, int>> whois_hits_;

  std::mutex run_mu_;
  std::condition_variable run_cv_;
  bool stopping_ = false;
  bool wake_ = false;  // 다음 바퀴를 곧바로 돈다(이전을 받아 승격한 직후 갱신)
  std::thread thread_;
  std::future<void> failback_;   // auto_failback 전환(작업 스레드 밖)
  int failback_rounds_ = 0;      // priority 높은 Standby 를 연속으로 본 바퀴(작업 스레드만)
  std::atomic<int64_t> failback_retry_us_{0};  // 실패한 뒤 다시 세기 시작할 때(mono)
  std::thread prune_thread_;
};

}  // namespace nvr::server::cluster
