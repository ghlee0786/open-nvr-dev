#include "cluster/cluster_service.h"

#include "cluster/peer_fault_log.h"

#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <chrono>
#include <future>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <tuple>

#include "cluster/force_active.h"
#include "cluster/versions.h"
#include "db/column_class.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "nvrtls/tls_provider.h"

namespace nvr::server::cluster {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

// 강제 요청(kForceKey)을 어느 epoch 까지 적용했는가 — 다시 띄워도 같은 요청으로 또 오르지 않게.
constexpr const char* kForceAppliedKey = "cluster.force_applied";
constexpr const char* kMaintenanceKey = "cluster.maintenance";
constexpr int kOplogPage = 1000;
constexpr int kOplogMaxLimit = 10000;
// oplog · snapshot 은 크기가 하트비트와 달라 읽기 시간을 넉넉히 둔다.
constexpr int kBulkTimeoutMs = 30000;

int64_t mono() { return nvr::monotonicUs(); }

std::optional<json> parsed(const PeerReply& r) {
  if (r.status != 200) return std::nullopt;
  auto j = json::parse(r.body, nullptr, false);
  if (j.is_discarded()) return std::nullopt;
  return j;
}

// 200 이 아니거나 연결 · TLS · JSON 이 실패하면 nullopt. 상대는 노드 간 주소 + 그 노드 인증서의 node_id 다.
std::optional<json> getJson(const PeerTls& tls, const ClusterConfig::Endpoint& to, const std::string& path,
                            int connect_ms, int read_ms) {
  return parsed(peerRequest(tls, to.url, to.node_id, "GET", path, {}, connect_ms, read_ms));
}

std::optional<json> postJson(const PeerTls& tls, const ClusterConfig::Endpoint& to, const std::string& path,
                             const json& body, int connect_ms, int read_ms) {
  return parsed(peerRequest(tls, to.url, to.node_id, "POST", path, body.dump(), connect_ms, read_ms));
}

}  // namespace

namespace {

// 설치판의 --upgrade-precheck 가 읽는 마지막 상태(PRD R22.12) — 노드 로컬 표 cluster_state(복제 · oplog 없음). 쓰지 못해도
// 상태 전이는 그대로 간다.
void recordLastState(db::Database& db, State s, int64_t epoch) {
  try {
    db.localSet("cluster.last_state", nlohmann::json{{"state", stateName(s)}, {"epoch", epoch}, {"ts_us", nvr::nowUs()}}.dump());
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "warn"}, {"event", "cluster.last_state_failed"}, {"error", e.what()}});
  }
}

}  // namespace

const char* stateName(State s) {
  switch (s) {
    case State::Standby: return "standby";
    case State::Candidate: return "candidate";
    case State::Active: return "active";
    case State::Fenced: return "fenced";
    case State::Syncing: return "syncing";
  }
  return "unknown";
}

void recordEpoch(db::Database& db, int64_t epoch, const std::string& node, int64_t start_seq, const std::string& reason,
                 const std::string& prev_node) {
  // 아직 Active 가 아니라(쓰기 가드 · oplog 기록 규칙 밖) 로컬 재기록 경로로 oplog 에 남긴다 — 복제 대상(R7.4).
  db::OplogEntry e;
  e.table = "epoch_history";
  e.op = "upsert";
  e.pk = {{"epoch", epoch}};
  e.row = {{"epoch", epoch},       {"node_id", node},   {"start_seq", start_seq}, {"started_us", nvr::nowUs()},
           {"reason", reason},     {"prev_node", prev_node.empty() ? json(nullptr) : json(prev_node)}};
  db.applyAsLocal(e, {});
}

ClusterService::ClusterService(db::Database& db, api::ApiServer& api, api::ApiServer* peer_api, ClusterConfig cfg)
    : db_(db),
      api_(api),
      cfg_(std::move(cfg)),
      single_(cfg_.role != "archive" && cfg_.peers.empty() && cfg_.witness.url.empty()) {
  if (!single_ && !peer_api) throw std::invalid_argument("ClusterService: 이중화 구성에는 노드 간 리스너(peer_api)가 있어야 한다");
  for (const auto& p : cfg_.peers) {
    Peer peer;
    peer.url = p.url;
    peer.node = p.node_id;
    peers_.push_back(std::move(peer));
  }
  // 늦은 응답도 받아 주면 임대가 된다(마감은 보낸 시각 기준) — 시간 초과는 짧은 임대가 흔들리지 않을 만큼 둔다.
  if (!cfg_.witness.url.empty())
    witness_ = std::make_unique<WitnessClient>(cfg_.witness.url, cfg_.witness.node_id, cfg_.tls,
                                               std::max(cfg_.lease_ms / 2, 1000));
  api_.setWriteGuard([this] { return holdsLease() && !writes_paused_; });
  // 복제 표의 로컬 쓰기는 Active 만 oplog 에 남긴다(H2 C4) — Standby 수집의 노드별 값이 seq 를 갈라 놓지 않게.
  // 따르는 상태(Standby · Syncing · Candidate)만 뺀다 — Active · Fenced 는 남긴다(리뷰2 M1: 쓰기 가드를 지난 요청이 Fenced
  // 로 바뀐 뒤 커밋돼도 흔적이 남아 반동기 확인이 그 seq 를 본다).
  if (!single_)
    db_.setOplogWriter([this] {
      const State s = state_;
      return s != State::Standby && s != State::Syncing && s != State::Candidate;
    });
  if (!single_) db_.setCommitHook([this](int64_t seq, bool security) { replicationGate(seq, security); });
  oplog_sub_ = db_.subscribe([this](const db::Change&) {
    std::lock_guard lk(oplog_mu_);
    oplog_cv_.notify_all();
  });
  if (!single_) registerRoutes(peer_api);
}

ClusterService::~ClusterService() {
  stop();
  // 가드가 사라질 this 를 붙잡지 않게 하고, 이중화가 없어진 노드는 쓰기를 받지 않는다.
  api_.setWriteGuard([] { return false; });
  db_.unsubscribe(oplog_sub_);
  if (!single_) db_.setCommitHook({});
  if (!single_) db_.setOplogWriter([] { return false; });
}

bool ClusterService::holdsLease() const {
  return state_ == State::Active && (forced_ || mono() < lease_deadline_us_);
}

std::vector<std::string> ClusterService::peerIds() const {
  std::vector<std::string> ids;
  for (const auto& p : cfg_.peers) ids.push_back(p.node_id);
  std::lock_guard lk(allowed_mu_);
  for (const auto& id : allowed_extra_)
    if (std::find(ids.begin(), ids.end(), id) == ids.end()) ids.push_back(id);
  return ids;
}

void ClusterService::allowPeer(const std::string& node_id) {
  if (cfg_.tls.provider) cfg_.tls.provider->allowNodeId(node_id);
  std::lock_guard lk(allowed_mu_);
  if (std::find(allowed_extra_.begin(), allowed_extra_.end(), node_id) == allowed_extra_.end())
    allowed_extra_.push_back(node_id);
}

int ClusterService::peerCameraSessions(const std::string& camera_id, int64_t max_age_us) const {
  const int64_t now = nvr::nowUs();
  int n = 0;
  std::lock_guard lk(mu_);
  for (const auto& p : peers_)
    if (p.last_ok_us > 0 && now - p.last_ok_us <= max_age_us)
      if (const auto it = p.camera_sessions.find(camera_id); it != p.camera_sessions.end()) n += it->second;
  return n;
}

std::optional<std::set<std::string>> ClusterService::activeRecordingDigest(int64_t max_age_us) const {
  const int64_t now = nvr::nowUs();
  std::lock_guard lk(mu_);
  for (const auto& p : peers_)
    if (p.state == "active" && p.last_ok_us > 0 && now - p.last_ok_us <= max_age_us) return p.recording_digest;
  return std::nullopt;
}

std::optional<ClusterService::ActiveBlocked> ClusterService::activeRecordBlocked(int64_t max_age_us) const {
  const int64_t now = nvr::nowUs();
  std::lock_guard lk(mu_);
  for (const auto& p : peers_)
    if (p.state == "active" && p.last_ok_us > 0 && now - p.last_ok_us <= max_age_us)
      return ActiveBlocked{p.record_blocked, p.last_ok_us};
  return std::nullopt;
}

std::map<std::string, int64_t> ClusterService::peerRecordingSeen(const std::string& node) const {
  std::lock_guard lk(mu_);
  for (const auto& p : peers_)
    if (p.node == node) return p.recording_seen_us;
  return {};
}

ClusterService::Activation ClusterService::lastActivation() const {
  std::lock_guard lk(mu_);
  return activation_;
}

namespace {

// 갈라진 꼬리를 올리지 못해 스냅숏을 미룬다 — status resync_blocked 로 드러낸다(R7.4).
struct ResyncBlocked : std::runtime_error {
  std::string reason;  // branch_missing | tail_upload_failed
  ResyncBlocked(std::string r, const std::string& what) : std::runtime_error(what), reason(std::move(r)) {}
};

// 비밀 열을 가린다 — cluster.manage 만으로 비밀번호 해시 · 토큰 · 카메라 비밀번호 봉투 · 보안 설정 값을 보이지 않게(R8.4).
// 분류는 db/column_class 한 곳(분류 안 된 열도 가린다 — spare 23). 가린 것이 있으면 true.
bool maskSecrets(const std::string& table, json& row) { return db::maskSecrets(table, row); }

// 재적용할 수 있는 표와 그 표를 고치는 권한(R7.4 — 재적용 · 폐기 모두)
const std::map<std::string, std::string>& conflictPerms() {
  static const std::map<std::string, std::string> kPerm = {
      {"cameras", "camera.manage"},        {"regions", "region.manage"},    {"groups", "group.manage"},
      {"group_members", "group.manage"},   {"users", "user.manage"},        {"user_roles", "user.manage"},
      {"password_history", "user.manage"}, {"sessions", "user.manage"},     {"user_lockout", "user.manage"},
      {"roles", "role.manage"},            {"settings", "system.config"},   {"event_targets", "event.rule.manage"},
      {"layouts", "cluster.manage"}};
  return kPerm;
}

// 대장 항목이 가리키는 지금 행(가리기 전)과 그 해시(SHA-256 hex). 재적용할 수 없는 표면 {null, ""}.
std::pair<json, std::string> currentRow(db::Database& db, const json& entry) {
  const std::string table = entry.value("table", "");
  if (!conflictPerms().count(table)) return {nullptr, ""};
  const json pk = entry["pk"].is_string() ? json::parse(entry["pk"].get<std::string>(), nullptr, false) : entry["pk"];
  json cur = db.row(table, pk);
  const std::string s = cur.dump();
  uint8_t h[32];
  if (kc_sha256(reinterpret_cast<const uint8_t*>(s.data()), s.size(), h) != KC_OK)
    throw std::runtime_error(std::string("kc_sha256 실패: ") + kc_last_error());
  return {std::move(cur), nvr::hexEncode(h)};
}

}  // namespace

namespace {

// node_load 가 준 값 가운데 계약 필드만 옮긴다 — cameras · live_relay 는 0 이상 정수, cpu_pct · rx_mbps · write_mbs 는
// 0 이상 수(S14b).
void putLoad(json& out, const json& load) {
  if (!load.is_object()) return;
  for (const char* k : {"cameras", "live_relay"})
    if (const auto it = load.find(k); it != load.end() && it->is_number_integer() && it->get<int64_t>() >= 0) out[k] = *it;
  for (const char* k : {"cpu_pct", "rx_mbps", "write_mbs"})
    if (const auto it = load.find(k); it != load.end() && it->is_number() && it->get<double>() >= 0) out[k] = *it;
}

}  // namespace

json ClusterService::heartbeatJson() {
  const State s = state_;
  const int64_t seq = db_.lastSeq();
  int64_t remaining = 0, acked = seq;
  if (s == State::Active) {
    remaining = forced_ ? cfg_.lease_ms : std::max<int64_t>(0, (lease_deadline_us_ - mono()) / 1000);
    // Active 의 acked_seq 는 피어가 마지막으로 알린 적용 seq 다(피어가 여럿이면 가장 늦은 것).
    std::lock_guard lk(mu_);
    for (const auto& p : peers_) acked = std::min(acked, p.acked_seq >= 0 ? p.acked_seq : p.oplog_seq);
  }
  // recording_digest 는 녹화 중인 카메라(R7.3), camera_sessions 는 카메라별 세션 수(R20.2) — 수집이 알린다.
  json sessions = camera_sessions ? camera_sessions() : json::object();
  json digest = recording_digest ? recording_digest() : json::array();
  json blocked = record_blocked ? record_blocked() : json::array();
  json hb = {{"node", cfg_.node_id},
          {"state", stateName(s)},
          {"epoch", epoch_.load()},
          {"oplog_seq", seq},
          {"acked_seq", acked},
          {"lease_remaining_ms", remaining},
          {"split_brain_epoch", split_epoch_.load()},
          {"versions", versions(db_)},
          {"recording_digest", digest.is_array() ? digest : json::array()},
          {"record_blocked", blocked.is_array() ? blocked : json::array()},
          {"camera_sessions", sessions.is_object() ? sessions : json::object()},
          {"priority", cfg_.priority},
          {"url", cfg_.self_url},
          {"media", cfg_.media_url}};
  if (node_load) putLoad(hb, node_load());
  hb["can_promote"] = canPromote();
  if (s == State::Active) {
    std::lock_guard lk(mu_);
    if (maintenance_.is_object()) hb["maintenance"] = maintenance_;
  }
  return hb;
}

void ClusterService::registerRoutes(api::ApiServer* peer_api) {
  // 노드 간 경로 — 7444 에만 둔다. 핸드셰이크가 클러스터 CA · 피어 목록을 이미 봤지만 처리 앞에서 한 번 더 본다.
  // 받을 노드는 요청마다 본다 — 합류(allowPeer)로 늘린 노드도 다시 시작 없이 받는다.
  auto peer = [this](std::function<void(const Request&, Response&, const std::string&)> h) {
    return [this, h = std::move(h)](const Request& req, Response& res) {
      if (auto from = requirePeer(req, res, peerIds())) h(req, res, *from);
    };
  };
  peer_api->publicRoute("GET", "/api/v1/cluster/heartbeat", peer([this](const Request&, Response& res, const std::string&) {
    api::sendJson(res, 200, heartbeatJson());
  }));
  // Standby 의 표(R7.2) — renew · transfer. 본문 · op 가 틀리면 예외 처리기가 400 bad_request 로 답한다.
  // 다른 노드의 이름으로 표를 받을 수 없다 — 본문 node 는 인증서의 node_id 여야 한다.
  peer_api->publicRoute("POST", "/api/v1/cluster/lease",
                        peer([this](const Request& req, Response& res, const std::string& from) {
                          const json body = json::parse(req.body);
                          if (body.is_object() && body.value("node", std::string{}) != from) {
                            PeerFaultLog::instance().fault("in", from, "body_node_mismatch");
                            return api::sendError(res, 403, "forbidden", "본문 node 가 노드 인증서의 node_id 와 다르다");
                          }
                          api::sendJson(res, 200, leaseVote(body));
                        }));
  // 롱 폴링(R7.4 · R7.9): 보존 밖이면 410 oplog_truncated(→ 스냅숏). 새 항목이 없으면 wait_ms(≤ 5초) 동안 기다린다.
  // after 는 부른 피어(인증서의 node_id)의 확인이다 — 하트비트 acked_seq.
  peer_api->publicRoute("GET", "/api/v1/cluster/oplog", peer([this](const Request& req, Response& res, const std::string& from) {
    int64_t after = req.has_param("after") ? std::stoll(req.get_param_value("after")) : 0;
    int limit = req.has_param("limit") ? std::stoi(req.get_param_value("limit")) : kOplogPage;
    limit = std::clamp(limit, 1, kOplogMaxLimit);
    const int wait_ms = std::clamp(req.has_param("wait_ms") ? std::stoi(req.get_param_value("wait_ms")) : 0, 0, 5000);
    if (const int64_t base = db_.oplogBaseSeq(); after < base)
      return api::sendError(res, 410, "oplog_truncated", "요청한 위치가 oplog 보존 구간 밖이다 — 스냅숏을 받는다",
                            {{"base_seq", base}});
    // 받는 쪽이 적용한 끝(acked) — after 는 갈라짐 확인으로 하나 앞일 수 있다(리뷰2 M1). 확인 · 기다림은 큰 쪽으로.
    // acked 는 그 seq 의 내 항목 epoch 가 acked_epoch 와 같을 때만 믿는다 — 갈라진 꼬리를 가진 노드(옛 Active)의 같은 seq
    // 를 확인으로 치면 보안 쓰기가 거짓 확인으로 끝난다(리뷰2 MINOR 3).
    int64_t applied = after;
    if (req.has_param("acked") && req.has_param("acked_epoch")) {
      const int64_t acked = std::stoll(req.get_param_value("acked"));
      const int64_t acked_epoch = std::stoll(req.get_param_value("acked_epoch"));
      if (acked > after) {
        const auto mine = db_.oplogAfter(acked - 1, 1);
        if (!mine.empty() && mine[0].seq == acked && mine[0].epoch == acked_epoch) applied = acked;
      }
    }
    {
      std::lock_guard lk(mu_);
      for (size_t i = 0; i < cfg_.peers.size() && i < peers_.size(); ++i)
        if (cfg_.peers[i].node_id == from) peers_[i].acked_seq = std::max(peers_[i].acked_seq, applied);
    }
    ack_cv_.notify_all();
    if (wait_ms > 0 && db_.lastSeq() <= applied) {
      std::unique_lock lk(oplog_mu_);
      oplog_cv_.wait_for(lk, std::chrono::milliseconds(wait_ms), [&] { return oplog_closing_ || db_.lastSeq() > applied; });
    }
    // last_seq 를 먼저 읽는다 — 항목이 비었는데 last_seq 가 after 보다 크면 받는 쪽이 "구멍"으로 볼 수 있게.
    int64_t last = db_.lastSeq();
    api::sendJson(res, 200, {{"entries", db_.oplogAfter(after, limit)}, {"last_seq", last}});
  }));
  // CK 합류 배포(R1.5) — Active 만 내준다(mTLS 피어 목록의 노드에게만). 키 값은 로그 · 감사에 싣지 않는다.
  peer_api->publicRoute("GET", "/api/v1/cluster/config-key", peer([this](const Request&, Response& res, const std::string& from) {
    if (!cfg_.ck_export) return api::sendError(res, 404, "not_found", "CK 를 내주지 않는 구성이다");
    if (!holdsLease()) return api::sendError(res, 409, "not_active", "CK 는 Active 가 내준다");
    nvr::log::json({{"event", "cluster.ck_sent"}, {"to", from}});
    json keys = cfg_.ck_export();
    api::sendJson(res, 200, keys);
    zeroKeys(keys);  // 응답 본문으로 나간 뒤 사본을 지운다(리뷰2 MINOR ③)
  }));
  // conflict 대장(R7.4) — 돌아온 노드가 올리는 갈라진 꼬리. Active 만 받는다.
  peer_api->publicRoute("POST", "/api/v1/cluster/conflicts", peer([this](const Request& req, Response& res, const std::string& from) {
    if (!holdsLease()) return api::sendError(res, 409, "not_active", "conflict 대장은 Active 가 받는다");
    const json body = json::parse(req.body);
    api::sendJson(res, 200, {{"added", receiveConflicts(from, body.at("entries"))}});
  }));
  peer_api->publicRoute("GET", "/api/v1/cluster/snapshot", peer([this](const Request&, Response& res, const std::string&) {
    api::sendJson(res, 200, db_.snapshot());
  }));
  // 감사 체크포인트(R8.11 노드 밖 앵커) — 보낸 노드 자기 것만 받고, GET 은 부른 노드가 맡긴 마지막 것을 돌려준다.
  peer_api->publicRoute("POST", "/api/v1/cluster/audit-checkpoint",
                        peer([this](const Request& req, Response& res, const std::string& from) {
                          const json out = receiveCheckpoint(from, json::parse(req.body));
                          if (out.contains("error"))
                            return api::sendError(res, 409, "conflict", out["error"].get<std::string>());
                          api::sendJson(res, 200, out);
                        }));
  peer_api->publicRoute("GET", "/api/v1/cluster/audit-checkpoint",
                        peer([this](const Request&, Response& res, const std::string& from) {
                          const std::string raw = db_.localGet(kPeerCheckpointKey + from);
                          if (raw.empty()) return api::sendError(res, 404, "not_found", "맡긴 체크포인트가 없다");
                          api::sendJson(res, 200, json::parse(raw));
                        }));
  // 노드 발견(R7.7 · H3-2) — 인증 없음, 사용자 API(7443)에만. 클라이언트가 끊긴 뒤 노드 목록에 1초마다 묻는다:
  // {node, state, epoch, versions} 만(피어 · 부하 · 임대는 내지 않는다). IP 하나가 1초에 kWhoisPerSec 번을 넘으면 429.
  api_.publicRoute("GET", "/api/v1/cluster/whois", [this](const Request& req, Response& res) {
    constexpr int kWhoisPerSec = 10;
    {
      std::lock_guard lk(whois_mu_);
      const int64_t now = mono();
      if (whois_hits_.size() > 1024) std::erase_if(whois_hits_, [&](const auto& e) { return now - e.second.first >= 1'000'000; });
      auto& [since, n] = whois_hits_[req.remote_addr];
      if (now - since >= 1'000'000) since = now, n = 0;
      if (++n > kWhoisPerSec)
        return api::sendError(res, 429, "rate_limited", "잠시 뒤 다시 묻는다", {{"retry_after_s", 1}});
    }
    api::sendJson(res, 200, {{"node", cfg_.node_id}, {"state", stateName(state_)}, {"epoch", epoch_.load()}, {"versions", versions(db_)}});
  });
  api_.route("GET", "/api/v1/cluster/conflicts", "cluster.manage", [this](const Request&, Response& res, const auth::Principal&) {
    json out = json::array();
    for (auto r : db_.query("SELECT * FROM repl_conflicts ORDER BY detected_us DESC LIMIT 500")) {
      for (const char* c : {"pk", "json"})
        if (r[c].is_string()) r[c] = json::parse(r[c].get<std::string>(), nullptr, false);
      const std::string table = r.value("table", "");
      bool masked = maskSecrets(table, r["json"]);
      // 지금 행 · 해시 — 재적용이 무엇을 덮는지 보이고, 본 값이 그대로일 때만 재적용하게(리뷰 F1)
      if (r.value("state", "") == "pending" && conflictPerms().count(table)) {
        auto [cur, hash] = currentRow(db_, r);
        masked = maskSecrets(table, cur) || masked;
        r["current"] = std::move(cur);
        r["current_hash"] = hash;
      }
      if (masked) r["masked"] = true;
      out.push_back(std::move(r));
    }
    api::sendJson(res, 200, out);
  });
  // conflict 대장 처리(R7.4) — 재적용은 현재 epoch 의 새 쓰기(복제 · 반동기를 거친다), 폐기는 표시만. cluster.manage + 그 표 권한.
  api_.route("POST", "/api/v1/cluster/conflicts/:id", "cluster.manage",
             [this](const Request& req, Response& res, const auth::Principal& p) {
               if (!holdsLease()) return api::sendError(res, 409, "not_active", "conflict 대장은 Active 에서 처리한다");
               const json b = json::parse(req.body, nullptr, false);
               const std::string action = b.is_object() ? b.value("action", "") : "";
               if (action != "reapply" && action != "discard")
                 return api::sendError(res, 400, "bad_request", "action 은 reapply · discard 다", {{"field", "action"}});
               const std::string id = req.path_params.at("id");
               const std::string seen = b.value("current_hash", "");
               // 확인 · 쓰기를 한 트랜잭션에서 — 같은 항목을 동시에 두 번 골라도 한 번만(리뷰 MINOR)
               int fail_status = 0;
               std::string fail_code, fail_msg;
               json fail_details, row, done;
               std::string table;
               auto fail = [&](int s, const char* code, std::string msg, json details = nullptr) {
                 fail_status = s;
                 fail_code = code;
                 fail_msg = std::move(msg);
                 fail_details = std::move(details);
               };
               auto auditResolved = [&](const std::string& result) {
                 audit("cluster.conflict_resolved", result, done["note"].get<std::string>(),
                       {{"id", id}, {"action", action}, {"table", table}, {"origin_node", row.value("origin_node", "")},
                        {"epoch", row.value("epoch", int64_t{0})}, {"seq", row.value("seq", int64_t{0})}},
                       p.username);
               };
               try {
                 db_.transaction([&](db::Database& d) {
                   const auto rows = d.query("SELECT * FROM repl_conflicts WHERE id = ?", {id});
                   if (rows.empty()) return fail(404, "not_found", "그런 conflict 항목이 없다");
                   row = rows[0];
                   if (row.value("state", "") != "pending")
                     return fail(409, "conflict", "이미 처리한 항목이다", {{"current", row.value("state", "")}});
                   table = row.value("table", "");
                   // 재적용 · 폐기 모두 그 표 권한(R7.4 · R8.4). 표 권한이 없는 표(epoch_history 등)는 폐기만.
                   const auto& perms = conflictPerms();
                   const auto perm = perms.find(table);
                   if (perm == perms.end() && action == "reapply")
                     return fail(400, "bad_request", "이 표의 항목은 다시 적용할 수 없다", {{"table", table}});
                   if (perm != perms.end() && std::find(p.global.begin(), p.global.end(), perm->second) == p.global.end())
                     return fail(403, "forbidden", "권한이 없다: " + perm->second, {{"need", perm->second}});
                   if (action == "reapply") {
                     // 관리자가 본 지금 행이 그대로일 때만 — 갈라진 뒤 바뀐 값을 조용히 되돌리지 않는다(리뷰 F1)
                     if (seen.empty())
                       return fail(400, "bad_request", "current_hash(GET 이 준 지금 행 해시)가 필요하다", {{"field", "current_hash"}});
                     if (currentRow(d, row).second != seen)
                       return fail(409, "conflict", "본 뒤 지금 행이 바뀌었다 — 다시 보고 고른다", {{"reason", "current_changed"}});
                     const json pk = json::parse(row.value("pk", "null"), nullptr, false);
                     if (row.value("op", "") == "delete")
                       d.remove(table, pk);
                     else
                       d.upsert(table, json::parse(row.value("json", "null"), nullptr, false));
                   }
                   done = row;
                   done["state"] = action == "reapply" ? "reapplied" : "discarded";
                   done["resolved_by"] = p.username;
                   done["resolved_us"] = nvr::nowUs();
                   done["note"] = b.value("note", "");
                   d.upsert("repl_conflicts", done);
                 });
               } catch (const db::ReplicationPending&) {
                 // 커밋은 됐고 반동기만 시간을 넘겼다 — 감사는 남기고 504 는 그대로(리뷰 MINOR)
                 auditResolved("replication_pending");
                 emitLedger();  // 커밋은 됐다
                 throw;
               }
               if (fail_status) return api::sendError(res, fail_status, fail_code, fail_msg, fail_details);
               auditResolved("ok");
               emitLedger();
               api::sendJson(res, 200, {{"id", id}, {"state", done["state"]}});
             });
  // 스냅숏을 미룬 노드의 수동 해소(R7.4) — 재인증한 cluster.manage 가 꼬리를 로컬 보관에 남기고 버리기를 고른다.
  api_.route("POST", "/api/v1/cluster/resync", "cluster.manage", [this](const Request& req, Response& res, const auth::Principal& p) {
    const json b = json::parse(req.body, nullptr, false);
    const std::string action = b.is_object() ? b.value("action", "") : "";
    if (action != "discard_tail")
      return api::sendError(res, 400, "bad_request", "action 은 discard_tail 이다", {{"field", "action"}});
    json blocked;
    {
      std::lock_guard lk(mu_);
      blocked = resync_blocked_;
    }
    if (!blocked.is_object())
      return api::sendError(res, 409, "conflict", "스냅숏을 미룬 상태가 아니다", {{"reason", "not_blocked"}});
    const auto check = api_.auth().unlock(api::ApiServer::bearerToken(req), b.value("password", ""));
    if (!check) {
      audit("cluster.resync_discard", "denied", check.error, {{"blocked", blocked}}, p.username);
      if (check.error == "account_locked") return api::sendError(res, 423, "account_locked", "계정이 잠겼다", check.details);
      if (check.error == "rate_limited") return api::sendError(res, 429, "rate_limited", "잠시 뒤 다시 시도한다", check.details);
      return api::sendError(res, 401, "reauth_required", "비밀번호가 틀렸다", {{"reason", "password"}});
    }
    discard_tail_ = true;
    audit("cluster.resync_discard", "ok", b.value("note", ""), {{"blocked", blocked}}, p.username);
    {
      std::lock_guard lk(run_mu_);
      wake_ = true;
    }
    run_cv_.notify_all();
    api::sendJson(res, 202, {{"accepted", true}});
  });
  api_.route("GET", "/api/v1/cluster/status", "cluster.manage",
             [this](const Request&, Response& res, const auth::Principal&) { api::sendJson(res, 200, status()); });
  api_.route("POST", "/api/v1/cluster/switchover", "cluster.manage",
             [this](const Request&, Response& res, const auth::Principal&) {
               std::string error;
               if (!switchover(&error)) return api::sendError(res, 409, "conflict", error);
               api::sendJson(res, 200, status());
             });
  // 유지보수 모드(S14c · PRD R7.9) — 응답은 새 status.
  api_.route("POST", "/api/v1/cluster/maintenance", "cluster.manage",
             [this](const Request& req, Response& res, const auth::Principal& p) {
               const json b = json::parse(req.body, nullptr, false);
               if (!b.is_object() || !b.contains("enable") || !b["enable"].is_boolean() || !b.contains("node") ||
                   !b["node"].is_string())
                 return api::sendError(res, 400, "bad_request", "본문은 {enable, node, reason} 이다");
               std::string reason = b.contains("reason") && b["reason"].is_string() ? b["reason"].get<std::string>() : "";
               reason.erase(0, reason.find_first_not_of(" \t\r\n"));
               reason.erase(reason.find_last_not_of(" \t\r\n") + 1);
               if (reason.empty())
                 return api::sendError(res, 400, "bad_request", "사유가 필요하다", {{"field", "reason"}});
               int code = 0;
               std::string error;
               if (!setMaintenance(b["enable"].get<bool>(), b["node"].get<std::string>(), reason, p.username, &code, &error))
                 return api::sendError(res, code, code == 400 ? "bad_request" : "conflict", error);
               api::sendJson(res, 200, status());
             });
}

bool ClusterService::maintenanceOfMe() const {
  std::lock_guard lk(mu_);
  return maintenance_.is_object() && maintenance_.value("node", "") == cfg_.node_id;
}

void ClusterService::clearOwnMaintenance() {
  {
    std::lock_guard lk(mu_);
    if (!maintenance_.is_object() || maintenance_.value("node", "") != cfg_.node_id) return;
    maintenance_ = json();
  }
  db_.localSet(kMaintenanceKey, "");
  nvr::log::json({{"level", "warn"}, {"event", "cluster.maintenance_cleared"}, {"node", cfg_.node_id},
                  {"reason", "became_active"}});
}

void ClusterService::enterSchemaBehind(const db::OplogEntry& e) {
  {
    std::lock_guard lk(mu_);
    if (sync_reason_ == "schema_behind") return;  // 이미 — 감사 · 로그는 들어갈 때 한 번
    sync_reason_ = "schema_behind";
  }
  setState(State::Syncing, epoch_, "schema_behind");
  const json d = {{"seq", e.seq}, {"entry_version", e.schema_version}, {"local_version", db::Database::schemaVersion()}};
  nvr::log::json({{"level", "critical"}, {"event", "cluster.schema_behind"}, {"detail", d},
                  {"hint", "Active 가 더 새 판이다 — 이 노드를 같은 판으로 올린다(R7.8)"}});
  audit("cluster.schema_behind", "failed", "새 판 oplog 항목을 적용할 수 없다", d);
}

void ClusterService::replicationGate(int64_t seq, bool security) {
  if (!security) return;
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(cfg_.replication_timeout_ms);
  auto pending = [&](const char* why) {
    audit("cluster.replication_pending", "failed", why, {{"seq", seq}});
    throw db::ReplicationPending(seq);
  };
  // 쓰기 가드를 지난 뒤 Fenced 로 바뀌었다 — 새 Active 에 없을 수 있다(C4 리뷰2 M1).
  if (!holdsLease()) pending("not_active");
  // 강제 단독 운영(R7.2 이중 장애 비상) — 운영자가 피어 · 증인 없이 운영을 골랐다. 확인할 Standby 가 있으면 그 확인만
  // 기다리고(아래 ①), 보관함 · 504 는 없다(기다릴 대상이 없어 모든 보안 쓰기가 504 가 되던 것 — ⑭).
  const bool forced = forced_;
  {
    // ① 확인할 수 있는 Standby(하트비트가 L 안에 왔고 standby — syncing(schema_behind) 은 새 판을 확인하지 못해 뺀다)
    std::unique_lock lk(mu_);
    const int64_t now = nvr::nowUs();
    bool ackable = false;
    for (const auto& p : peers_)
      ackable = ackable || (p.state == "standby" && p.last_ok_us > 0 && now - p.last_ok_us <= int64_t{cfg_.lease_ms} * 1000);
    auto acked = [&] {
      for (const auto& p : peers_)
        if (p.acked_seq >= seq) return true;
      return false;
    };
    if (ackable &&
        ack_cv_.wait_until(lk, std::min(deadline, std::chrono::steady_clock::now() +
                                                      std::chrono::milliseconds(cfg_.ack_wait_ms)),
                           acked))
      return;
  }
  if (forced) return;
  // ② 증인 보관함(CK 암호문) — 맡긴 뒤에 성공. 요청은 마감까지 남은 시간만 기다린다(전체 상한 — 카드 A)
  if (const int t = holdTimeoutMs(deadline - std::chrono::steady_clock::now()); t > 0 && holdAtWitness(seq, t)) return;
  pending("no_ack_no_hold");
}

int ClusterService::holdTimeoutMs(std::chrono::steady_clock::duration remaining) {
  if (remaining <= std::chrono::steady_clock::duration::zero()) return 0;
  const auto ms = std::chrono::ceil<std::chrono::milliseconds>(remaining).count();
  return static_cast<int>(std::min<int64_t>(ms, std::numeric_limits<int>::max()));
}

bool ClusterService::holdAtWitness(int64_t seq, int timeout_ms) {
  if (!witness_ || !cfg_.hold_seal) return false;
  int64_t from = 0;
  {
    std::lock_guard lk(mu_);
    from = held_seq_;
    for (const auto& p : peers_) from = std::max(from, p.acked_seq);
  }
  // 아직 아무도 확인 · 보관하지 않은 보안 항목(이번 것까지) — 많으면 마지막 1000건
  from = std::max(from, seq - 1000);
  json entries = json::array();
  for (const auto& e : db_.oplogAfter(from, static_cast<int>(seq - from)))
    if (e.seq <= seq && e.cls == "security") entries.push_back(e);
  const std::string text = entries.dump();
  const std::string aad = "nvr-hold/" + std::to_string(epoch_.load()) + "/" + std::to_string(seq);
  const auto blob = cfg_.hold_seal(aad, std::vector<uint8_t>(text.begin(), text.end()));
  const auto r = witness_->hold(cfg_.node_id, epoch_, seq, blob, timeout_ms);
  if (!r.stored) return false;
  std::lock_guard lk(mu_);
  held_seq_ = std::max(held_seq_, seq);
  return true;
}

ClusterService::HoldRewriteError ClusterService::classifyHoldRewriteError(const std::exception& e) {
  if (dynamic_cast<const db::ConstraintViolation*>(&e)) return HoldRewriteError::Conflict;
  if (dynamic_cast<const std::invalid_argument*>(&e) || dynamic_cast<const json::exception*>(&e))
    return HoldRewriteError::Unreadable;
  return HoldRewriteError::Retry;
}

void ClusterService::rewriteHolds() {
  if (!witness_ || !cfg_.hold_open) return;
  int rewritten = 0, skipped = 0, unreadable = 0, conflicted = 0;
  bool unavailable = false;
  const int64_t base = db_.oplogBaseSeq();
  // 보관함은 쌓이므로 끝까지 페이지로 읽는다(리뷰 F1 — 가장 최근 보안 변경을 놓치지 않게).
  int64_t after = 0;
  const int64_t too_old_us = nvr::nowUs() - cfg_.hold_max_age_ms * 1000;  // 증인 시계 — 7일 기준에 초 단위 어긋남은 무관
  std::set<std::pair<int64_t, int64_t>> seen;                              // (seq, epoch) — 쪽 경계를 한 칸 겹쳐 읽는다
  for (;;) {
    const auto got = witness_->holds(after, cfg_.hold_page);
    if (got.status != 200) {
      unavailable = true;
      break;
    }
    int64_t last = after;
    bool fresh = false;
  for (const auto& h : got.holds) {
    last = std::max(last, h.seq);
    if (!seen.insert({h.seq, h.epoch}).second) continue;  // 앞 쪽에서 이미 봄
    fresh = true;
    if (h.created_us > 0 && h.created_us < too_old_us) continue;  // 보존 나이를 넘은 항목 — 세지 않는다(F2)
    const auto plain = cfg_.hold_open("nvr-hold/" + std::to_string(h.epoch) + "/" + std::to_string(h.seq), h.blob);
    const json entries = plain ? json::parse(plain->begin(), plain->end(), nullptr, false) : json();
    if (!entries.is_array()) {
      ++unreadable;  // CK 가 다르거나 깨졌다
      nvr::log::json({{"level", "error"}, {"event", "cluster.hold_unreadable"}, {"node", h.node}, {"seq", h.seq}});
      continue;
    }
    for (const auto& j : entries) {
      const auto e = j.get<db::OplogEntry>();
      const std::string origin = h.node + ":" + std::to_string(e.epoch) + ":" + std::to_string(e.seq);
      if (db_.hasOrigin(origin)) continue;  // 이미 다시 적었다
      // 같은 seq · epoch 를 이미 복제로 가졌다(Standby 가 확인했던 것)
      const auto mine = db_.oplogAfter(e.seq - 1, 1);
      if (!mine.empty() && mine[0].seq == e.seq && mine[0].epoch == e.epoch) continue;
      // 보존 정리로 지운 구간이면 가졌는지 알 수 없다 — 두 번 적지 않게 건너뛰고 남긴다(C2 리뷰 조건 ③)
      if (e.seq <= base) {
        ++skipped;
        nvr::log::json({{"level", "warn"}, {"event", "cluster.hold_beyond_retention"}, {"origin", origin}, {"base_seq", base}});
        continue;
      }
      try {
        db_.applyAsLocal(e, origin);
        ++rewritten;
      } catch (const db::SchemaBehind&) {
        ++skipped;  // 새 판 항목 — conflict 대장(C8)
      } catch (const std::exception& ex) {
        const auto kind = classifyHoldRewriteError(ex);
        // 지나가는 오류(BUSY · 디스크) — 이번 승격을 실패시켜 다음 바퀴에 다시 적는다(건너뛰면 그 보안 변경을 잃는다)
        if (kind == HoldRewriteError::Retry) throw;
        nvr::log::json({{"level", "error"}, {"event", "cluster.hold_rewrite_failed"}, {"origin", origin}, {"error", ex.what()}});
        if (kind == HoldRewriteError::Unreadable) {
          ++unreadable;
          continue;
        }
        // 지금 행과 부딪침(UNIQUE 등) — 그 보안 변경을 말없이 버리지 않고 conflict 대장 pending 으로(관리자가 재적용 · 폐기,
        // 리뷰2 MINOR ②). 아직 Active 가 아니라 로컬 재기록 경로로 적는다(복제 대상). 다시 승격해도 한 번만.
        ++conflicted;
        if (!db_.query("SELECT 1 AS x FROM repl_conflicts WHERE origin_node = ? AND epoch = ? AND seq = ?", {h.node, e.epoch, e.seq})
                 .empty())
          continue;
        db::OplogEntry c;
        c.table = "repl_conflicts";
        c.op = "upsert";
        const std::string id = nvr::Uuid::generate().str();
        c.pk = {{"id", id}};
        c.row = {{"id", id},          {"origin_node", h.node},   {"epoch", e.epoch},           {"seq", e.seq},
                 {"table", e.table},  {"op", e.op},              {"pk", e.pk.dump()},          {"json", e.row.dump()},
                 {"detected_us", nvr::nowUs()}, {"state", "pending"}};
        db_.applyAsLocal(c, {});
      }
    }
  }
    if (static_cast<int>(got.holds.size()) < cfg_.hold_page || !fresh) break;
    // 같은 seq 를 다른 epoch 로 가진 항목이 쪽 경계에 걸쳐도 놓치지 않게 한 칸 앞에서 다시 읽는다(MINOR 1)
    after = last - 1;
  }
  const json d = {{"rewritten", rewritten},   {"skipped", skipped},         {"unreadable", unreadable},
                  {"conflicted", conflicted}, {"unavailable", unavailable}};
  if (rewritten || skipped || unreadable || conflicted || unavailable)
    nvr::log::json({{"level", unreadable || unavailable || skipped || conflicted ? "error" : "warn"}, {"event", "cluster.holds_rewritten"}, {"detail", d}});
  if (conflicted) {
    audit("cluster.conflict", "ok", "보관함 항목이 지금 행과 부딪쳐 conflict 대장에 남김", {{"source", "holds"}, {"added", conflicted}});
    emitLedger();
  }
  json warning;
  if (skipped || unreadable || conflicted || unavailable) {
    // 승격은 계속한다 — 다만 잃었을 수 있는 보안 변경을 감사와 상태로 드러낸다(R7.4)
    warning = d;
    warning["at_us"] = nvr::nowUs();
    audit("cluster.holds_incomplete", "failed", "증인 보관함을 다 다시 적지 못했다", d);
  }
  std::lock_guard lk(mu_);
  holds_warning_ = warning;
}

// CK 묶음 {keys:[{key(base64)}]} 의 키 문자열을 0 으로 지운다.
void ClusterService::zeroKeys(json& keys) {
  if (!keys.is_object() || !keys.contains("keys")) return;
  for (auto& k : keys["keys"])
    if (k.contains("key") && k["key"].is_string()) {
      auto& s = k["key"].get_ref<std::string&>();
      kc_secure_zero(s.data(), s.size());
    }
}

void ClusterService::fetchConfigKey(const ClusterConfig::Endpoint& from) {
  if (!cfg_.ck_import || ck_from_ == from.node_id) return;
  const auto r = getJson(cfg_.tls, from, "/api/v1/cluster/config-key", cfg_.heartbeat_ms, kBulkTimeoutMs);
  if (!r || !r->contains("keys") || !(*r)["keys"].is_array()) return;  // 다음 바퀴에 다시
  json got = *r;
  json versions = json::array();
  for (const auto& k : got["keys"]) versions.push_back({{"version", k.value("version", 0)}, {"state", k.value("state", "")}});
  // 같은 번호의 자기 판과 값이 다르면 덮기 전에 남긴다(리뷰2 MINOR ①) — 그 판으로 봉인한 것은 이 뒤 열리지 않는다.
  if (cfg_.ck_export) {
    json mine = cfg_.ck_export();
    json replaced = json::array();
    for (const auto& k : got["keys"])
      for (const auto& m : mine.value("keys", json::array()))
        if (m.value("version", -1) == k.value("version", -2) && m.value("key", "") != k.value("key", ""))
          replaced.push_back(k.value("version", 0));
    zeroKeys(mine);
    if (!replaced.empty()) {
      nvr::log::json({{"level", "warn"}, {"event", "cluster.ck_replaced"}, {"from", from.node_id}, {"versions", replaced}});
      audit("cluster.ck_replaced", "ok", "같은 번호의 자기 CK 를 Active 의 CK 로 바꾼다", {{"from", from.node_id}, {"versions", replaced}});
    }
  }
  try {
    cfg_.ck_import(got);
  } catch (const std::exception& e) {
    zeroKeys(got);
    nvr::log::json({{"level", "error"}, {"event", "cluster.ck_import_failed"}, {"from", from.node_id}, {"error", e.what()}});
    return;
  }
  zeroKeys(got);
  ck_from_ = from.node_id;
  nvr::log::json({{"event", "cluster.ck_received"}, {"from", from.node_id}, {"versions", versions}});
  audit("cluster.ck_received", "ok", "", {{"from", from.node_id}, {"versions", versions}});
  // 받은 CK 로 열리지 않는 봉인(이 노드가 자기 CK 로 감쌌던 값) — 옮기지 않으므로 세어 드러낸다
  const int unreadable = cfg_.ck_check ? cfg_.ck_check() : 0;
  json warning;
  if (unreadable > 0) {
    warning = {{"unreadable_secrets", unreadable}, {"from", from.node_id}, {"at_us", nvr::nowUs()}};
    audit("cluster.ck_secrets_unreadable", "failed", "받은 CK 로 열리지 않는 봉인이 있다 — 다시 입력해야 한다",
          {{"from", from.node_id}, {"unreadable_secrets", unreadable}});
  }
  std::lock_guard lk(mu_);
  ck_warning_ = warning;
}

void ClusterService::uploadTail(const ClusterConfig::Endpoint& from, const json& snap) {
  const int64_t last = db_.lastSeq();
  const auto mine = last > 0 ? db_.oplogAfter(last - 1, 1) : std::vector<db::OplogEntry>{};
  if (mine.empty()) return;
  const int64_t my_epoch = mine[0].epoch;  // 내 마지막 항목의 epoch(따르며 epoch_ 는 이미 올랐을 수 있다)
  // 갈래점 = 새 Active 의 epoch_history 에서 내 epoch 다음 행의 start_seq
  int64_t branch = -1, next = std::numeric_limits<int64_t>::max();
  for (const auto& h : snap.at("tables").value("epoch_history", json::array())) {
    const int64_t e = h.value("epoch", int64_t{0});
    if (e > my_epoch && e < next) {
      next = e;
      branch = h.value("start_seq", int64_t{-1});
    }
  }
  const bool discard = discard_tail_.exchange(false);
  if (branch < 0 && !discard) {
    // 갈라졌는데 갈래점이 없다 — 꼬리를 말없이 덮지 않는다(R7.4): 스냅숏을 미루고 감사(같은 Active · epoch 에 한 번)
    const std::string key = from.node_id + ":" + std::to_string(my_epoch);
    if (branch_missing_ != key) {
      branch_missing_ = key;
      nvr::log::json({{"level", "critical"}, {"event", "cluster.conflict_branch_missing"}, {"from", from.node_id}, {"my_epoch", my_epoch}});
      audit("cluster.conflict_branch_missing", "failed", "갈래점을 찾지 못해 스냅숏을 미룬다", {{"from", from.node_id}, {"my_epoch", my_epoch}});
    }
    throw ResyncBlocked("branch_missing", "갈래점을 찾지 못했다 — 꼬리를 덮지 않게 스냅숏을 미룬다");
  }
  // 꼬리 = 갈래점 뒤 · 내 epoch 이하 · 로컬 항목. 갈래점이 없으면(운영자가 버리기를 골랐다) 내 마지막 epoch 의 로컬 항목.
  // 쪽 단위로 끝까지 모은다(앞 리뷰 MINOR — 10,000건 한 번만 보던 것).
  json tail = json::array();
  for (int64_t after = std::max<int64_t>(branch, 0);;) {
    const auto page = db_.oplogAfter(after, kOplogMaxLimit);
    for (const auto& e : page)
      if (e.origin.empty() && (branch < 0 ? e.epoch == my_epoch : e.epoch <= my_epoch)) tail.push_back(e);
    if (page.size() < static_cast<size_t>(kOplogMaxLimit)) break;
    after = page.back().seq;
  }
  if (discard) {
    // 운영자가 재인증하고 골랐다(POST /cluster/resync) — 이 노드의 로컬 보관(cluster_state, 복제 안 됨)에 남기고 버린다
    const std::string key = "discarded_tail." + std::to_string(nvr::nowUs());
    if (!tail.empty()) db_.localSet(key, tail.dump());
    // 보관 개수 상한 — 넘으면 오래된 것부터 지우고 감사(리뷰 MINOR)
    const auto all = db_.query(
        "SELECT key FROM cluster_state WHERE key LIKE 'discarded_tail.%' ORDER BY CAST(substr(key, 16) AS INTEGER) DESC");
    json dropped = json::array();
    for (size_t i = static_cast<size_t>(std::max(cfg_.discarded_tail_max, 0)); i < all.size(); ++i) {
      db_.exec("DELETE FROM cluster_state WHERE key = ?", {all[i]["key"]});
      dropped.push_back(all[i]["key"]);
    }
    if (!dropped.empty())
      audit("cluster.resync_tail_pruned", "ok", "버린 꼬리 보관 상한을 넘어 오래된 것을 지웠다",
            {{"removed", dropped}, {"max", cfg_.discarded_tail_max}});
    nvr::log::json({{"level", "warn"}, {"event", "cluster.resync_tail_discarded"}, {"from", from.node_id}, {"entries", tail.size()}, {"key", key}});
    audit("cluster.resync_tail_discarded", "ok", "꼬리를 로컬 보관에 남기고 스냅숏을 받는다",
          {{"from", from.node_id}, {"entries", tail.size()}, {"key", tail.empty() ? json(nullptr) : json(key)}});
    return;
  }
  if (tail.empty()) return;
  int added = 0;
  for (size_t i = 0; i < tail.size(); i += kOplogPage) {
    json chunk = json::array();
    for (size_t k = i; k < std::min(tail.size(), i + kOplogPage); ++k) chunk.push_back(tail[k]);
    const auto r = postJson(cfg_.tls, from, "/api/v1/cluster/conflicts", {{"entries", chunk}}, cfg_.heartbeat_ms, kBulkTimeoutMs);
    if (!r) throw ResyncBlocked("tail_upload_failed", "갈라진 꼬리를 conflict 대장에 올리지 못했다 — 스냅숏을 미룬다");
    added += r->value("added", 0);
  }
  nvr::log::json({{"level", "warn"}, {"event", "cluster.conflict_uploaded"}, {"to", from.node_id}, {"entries", tail.size()},
                  {"added", added}, {"branch_seq", branch}});
}

int ClusterService::receiveConflicts(const std::string& from, const json& entries) {
  int added = 0;
  for (const auto& j : entries) {
    const auto e = j.get<db::OplogEntry>();
    const std::string origin = from + ":" + std::to_string(e.epoch) + ":" + std::to_string(e.seq);
    if (db_.hasOrigin(origin)) continue;  // 보관함 재기록 등으로 이미 가졌다
    const auto mine = db_.oplogAfter(e.seq - 1, 1);
    if (!mine.empty() && mine[0].seq == e.seq && mine[0].epoch == e.epoch) continue;  // 같은 항목
    if (!db_.query("SELECT 1 AS x FROM repl_conflicts WHERE origin_node = ? AND epoch = ? AND seq = ?", {from, e.epoch, e.seq})
             .empty())
      continue;  // 이미 올라왔다
    db_.upsert("repl_conflicts", {{"id", nvr::Uuid::generate().str()},
                                  {"origin_node", from},
                                  {"epoch", e.epoch},
                                  {"seq", e.seq},
                                  {"table", e.table},
                                  {"op", e.op},
                                  {"pk", e.pk.dump()},
                                  {"json", e.row.dump()},
                                  {"detected_us", nvr::nowUs()},
                                  {"state", "pending"}});
    ++added;
  }
  if (added > 0) {
    nvr::log::json({{"level", "warn"}, {"event", "cluster.conflict"}, {"from", from}, {"added", added}});
    audit("cluster.conflict", "ok", "갈라진 꼬리 — conflict 대장에 남김", {{"from", from}, {"added", added}});
    emitLedger();
  }
  return added;
}

bool ClusterService::canPromote() const {
  // schema_behind(syncing)도 장애 때는 승격한다(R7.8 — 화면 경고, 적용 못 한 항목은 conflict 대장으로).
  const State s = state_;
  return (s == State::Standby || s == State::Syncing) && cfg_.role != "archive" && witness_ && !maintenanceOfMe();
}

bool ClusterService::setMaintenance(bool enable, const std::string& node, const std::string& reason,
                                    const std::string& by, int* code, std::string* error) {
  const bool leader = holdsLease();
  json saved;
  {
    std::lock_guard lk(mu_);
    if (enable) {
      const auto ids = peerIds();
      if (!leader) {
        *code = 409;
        *error = "유지보수는 임대를 가진 active 가 켠다";
        return false;
      }
      if (node == cfg_.node_id || std::find(ids.begin(), ids.end(), node) == ids.end()) {
        *code = 400;
        *error = "node 는 이 클러스터의 다른 노드 id 다";
        return false;
      }
      if (maintenance_.is_object()) {
        *code = 409;
        *error = "이미 유지보수 중인 노드가 있다: " + maintenance_.value("node", "");
        return false;
      }
      maintenance_ = {{"node", node}, {"reason", reason}, {"by", by}, {"since_us", nvr::nowUs()}};
      saved = maintenance_;
    } else {
      const bool mine = maintenance_.is_object() && maintenance_.value("node", "") == cfg_.node_id;
      if (!leader && !mine) {
        *code = 409;
        *error = "유지보수 끝내기는 active 또는 유지보수 중인 그 노드가 받는다";
        return false;
      }
      // 유지보수 노드 자신의 끄기는 Active 가 보이지 않을 때만 — 보이면 다음 하트비트가 다시 켠다(Active 에서 끈다).
      if (!leader && std::any_of(peers_.begin(), peers_.end(), [](const Peer& p) { return p.state == "active"; })) {
        *code = 409;
        *error = "active 가 살아 있다 — 유지보수는 active 에서 끈다";
        return false;
      }
      if (!maintenance_.is_object()) return true;  // 켜져 있지 않다 — 바뀐 것 없음
      if (maintenance_.value("node", "") != node) {
        *code = 400;
        *error = "유지보수 중인 노드는 " + maintenance_.value("node", "") + " 다";
        return false;
      }
      maintenance_ = json();
    }
  }
  db_.localSet(kMaintenanceKey, saved.is_null() ? "" : saved.dump());
  nvr::log::json({{"level", "warn"}, {"event", "cluster.maintenance"}, {"enable", enable}, {"node", node}, {"by", by}});
  audit("cluster.maintenance", "ok", reason, {{"node", node}, {"enable", enable}}, by);
  return true;
}

void ClusterService::followMaintenance(const json& active_hb) {
  const auto it = active_hb.find("maintenance");
  const bool named = it != active_hb.end() && it->is_object() && it->value("node", "") == cfg_.node_id;
  json saved;
  {
    std::lock_guard lk(mu_);
    // 따르는 쪽의 기록은 Active 하트비트가 정한다 — 예전에 Active 였을 때 남긴 다른 노드의 기록도 지운다(다시 Active 가
    // 되었을 때 낡은 기록이 그 노드의 자동 승격을 막지 않게).
    if (named && maintenance_ != *it) {
      maintenance_ = *it;
      saved = maintenance_;
    } else if (!named && maintenance_.is_object()) {
      maintenance_ = json();
    } else {
      return;
    }
  }
  db_.localSet(kMaintenanceKey, saved.is_null() ? "" : saved.dump());
}

json ClusterService::receiveCheckpoint(const std::string& from, const json& body) {
  auto cp = body.get<auth::AuditCheckpoint>();
  if (cp.node_id != from) throw std::invalid_argument("체크포인트의 node_id 가 노드 인증서의 node_id 와 다르다");
  if (cp.seq <= 0 || cp.chain_head.size() != 32) throw std::invalid_argument("체크포인트의 seq · chain_head 가 틀렸다");
  const std::string key = kPeerCheckpointKey + from;
  std::lock_guard lk(mu_);
  // 앞으로만 간다 — 감사를 지운 노드가 더 작은(또는 같은 seq 의 다른) 체크포인트로 앵커를 덮어 흔적을 지우지 못하게.
  if (const std::string raw = db_.localGet(key); !raw.empty()) {
    const auto held = json::parse(raw).get<auth::AuditCheckpoint>();
    if (cp.seq < held.seq || (cp.seq == held.seq && cp.chain_head != held.chain_head))
      return {{"error", "이미 받은 체크포인트(seq " + std::to_string(held.seq) + ")보다 앞서거나 다르다"}};
  }
  const json stored = cp;
  db_.localSet(key, stored.dump());
  return {{"stored", true}, {"seq", cp.seq}};
}

json ClusterService::leaseVote(const json& body) {
  if (!body.is_object()) throw std::invalid_argument("본문은 JSON 객체다");
  const std::string op = body.value("op", std::string{}), node = body.value("node", std::string{});
  const int64_t seen = body.value("epoch_seen", int64_t{-1});
  if (node.empty() || node == cfg_.node_id) throw std::invalid_argument("node 가 없거나 이 노드 자신이다");
  if (op != "renew" && op != "transfer") throw std::invalid_argument("op 는 renew|transfer 다: " + op);
  const std::string to = body.value("to", std::string{});
  if (op == "transfer" && (to.empty() || to == node)) throw std::invalid_argument("transfer 대상(to)이 없거나 요청한 노드다");

  bool granted = false, to_me = false;
  int64_t adopted = 0;
  json out;
  {
    std::lock_guard lk(vote_mu_);
    const int64_t now = mono();
    const int64_t until = now + int64_t{cfg_.lease_ms + cfg_.grace_ms} * 1000;
    const bool valid = !vote_.holder.empty() && now < vote_.deadline_us;
    const bool mine = vote_.holder == node && vote_.epoch == seen;
    if (cfg_.role == "archive") {
      // 임대에 참여하지 않는다 — 언제나 거절하고 기록을 그대로 돌려준다.
    } else if (op == "renew") {
      if (mine) {
        vote_.deadline_us = until;  // holder · epoch 가 같으니 디스크에 다시 쓸 것이 없다
        granted = true;
      } else if (seen > vote_.epoch && (!valid || vote_.holder == node || vote_.holder == cfg_.node_id)) {
        // 더 큰 epoch 는 증인 CAS · 이전 · 강제 승격으로만 생긴다. 다른 노드에게 한 약속이 남아 있지 않을 때만 따른다
        // (내 옛 임대 · 같은 노드의 옛 epoch 는 막을 이유가 없다).
        Vote v{node, seen, until};
        saveVote(v);
        vote_ = v;
        granted = true;
        adopted = seen;
      }
    } else if (mine) {  // transfer — 지금 holder 만 넘길 수 있다
      Vote v{to, vote_.epoch + 1, until};
      saveVote(v);
      vote_ = v;
      granted = true;
      adopted = v.epoch;
      to_me = to == cfg_.node_id;
    }
    const int64_t remaining = vote_.holder.empty() ? 0 : std::max<int64_t>(0, (vote_.deadline_us - now) / 1000);
    out = {{"granted", granted},
           {"holder", vote_.holder},
           {"epoch", vote_.epoch},
           {"lease_ms", cfg_.lease_ms},
           {"remaining_ms", remaining}};
  }
  if (to_me) {
    // 수동 전환 ③ — 내려가는 Active 가 증인 기록을 먼저 나에게 넘겼다. 내 표 + 증인 표로 임대가 선다. 증인의 약속은
    // 이 요청보다 앞서 시작했으므로 마감을 Δ 만큼 당겨 잡고, 곧바로 한 바퀴 돌아 갱신한다.
    promote(adopted, "switchover", node, mono() - int64_t{cfg_.grace_ms} * 1000);
    {
      std::lock_guard lk(run_mu_);
      wake_ = true;
    }
    run_cv_.notify_all();
  } else if (adopted > epoch_) {
    // 다른 노드가 더 큰 epoch 의 Active 다 — 곧바로 standby 로 내려와 따른다(R7.2 epoch). 그 노드(갱신이면 요청한 노드,
    // 이전이면 to)를 먼저 Active 피어로 적는다 — 하트비트로 아직 못 봤어도 failover 이벤트 · status 가 새 Active 를 안다.
    const std::string& active = op == "renew" ? node : to;
    {
      std::lock_guard lk(mu_);
      for (auto& p : peers_)
        if (p.node == active) {
          p.state = "active";
          p.epoch = adopted;
        }
    }
    setState(State::Standby, adopted, "higher_epoch");
  }
  return out;
}

void ClusterService::saveVote(const Vote& v) {
  db_.transaction([&](db::Database& d) {
    d.localSet(kVoteHolderKey, v.holder);
    d.localSet(kVoteEpochKey, std::to_string(v.epoch));
  });
}

void ClusterService::start() {
  if (thread_.joinable()) return;
  {
    std::lock_guard lk(oplog_mu_);
    oplog_closing_ = false;  // 다시 시작하면 롱 폴링은 다시 기다린다
  }
  const int64_t stored = db_.epoch();
  {
    std::lock_guard lk(mu_);
    const std::string raw = db_.localGet(kMaintenanceKey);
    maintenance_ = raw.empty() ? json() : json::parse(raw, nullptr, false);
    if (!maintenance_.is_object()) maintenance_ = json();
  }
  {
    std::lock_guard lk(vote_mu_);
    vote_.holder = db_.localGet(kVoteHolderKey);
    const std::string e = db_.localGet(kVoteEpochKey);
    vote_.epoch = e.empty() ? 0 : std::stoll(e);
    // 꺼져 있던 시간을 잴 수 없다 — 기록된 holder 가 그동안 갱신하던 중일 수 있으므로 약속 하나만큼 다시 지킨다.
    vote_.deadline_us = vote_.holder.empty() ? 0 : mono() + int64_t{cfg_.lease_ms + cfg_.grace_ms} * 1000;
  }
  {
    std::lock_guard lk(state_mu_);
    lease_deadline_us_ = 0;
    writes_paused_ = false;
    if (single_) {
      epoch_ = std::max<int64_t>(stored, 1);
      if (epoch_ != stored) db_.setEpoch(epoch_);
      forced_ = true;
      state_ = State::Active;
    } else {
      epoch_ = stored;
      forced_ = false;
      state_ = State::Standby;
    }
  }
  {
    std::lock_guard lk(run_mu_);
    stopping_ = false;
  }
  recordLastState(db_, state_, epoch_);  // 시작은 언제나 standby(단일은 active) — 옛 실행의 기록을 덮는다
  if (!prune_thread_.joinable()) prune_thread_ = std::thread([this] { runPrune(); });
  if (single_) return;  // 임대 · 하트비트가 없다
  {
    std::lock_guard lk(mu_);
    fails_ = 0;
    peer_seen_ = false;
    started_us_ = mono();
    crypto_bad_since_us_ = 0;
  }
  {
    std::lock_guard lk(run_mu_);
    stopping_ = false;
    wake_ = false;
  }
  round();
  thread_ = std::thread([this] { run(); });
}

void ClusterService::stop() {
  {
    // 기다리는 롱 폴링을 먼저 깨운다 — 노드 간 API 를 멈출 때 wait_ms 만큼 묶이지 않게.
    std::lock_guard lk(oplog_mu_);
    oplog_closing_ = true;
  }
  oplog_cv_.notify_all();
  if (!thread_.joinable() && !prune_thread_.joinable()) return;
  {
    std::lock_guard lk(run_mu_);
    stopping_ = true;
  }
  run_cv_.notify_all();
  if (thread_.joinable()) thread_.join();
  if (prune_thread_.joinable()) prune_thread_.join();
  if (failback_.valid()) failback_.wait();  // 전환은 stopping_ 을 보고 멈춘다
}

void ClusterService::runPrune() {
  for (;;) {
    {
      std::unique_lock lk(run_mu_);
      run_cv_.wait_for(lk, std::chrono::milliseconds(cfg_.oplog_prune_interval_ms), [this] { return stopping_; });
      if (stopping_) return;
    }
    // Active 만 자른다 — Standby 는 받은 그대로 둔다(승격하면 그때부터 자른다)
    if (state_ != State::Active || !holdsLease()) continue;
    try {
      // 쪽 단위로 — 한 쪽이 끝나면 잠금을 놓고 양보해 쓰기 · 복제가 지나가게(업그레이드 뒤 첫 정리가 크다)
      int64_t removed = 0;
      for (;;) {
        const int n = db_.pruneOplog(cfg_.oplog_retention_ms * 1000, cfg_.oplog_min_keep, cfg_.oplog_prune_batch);
        removed += n;
        if (n <= 0 || n < cfg_.oplog_prune_batch || state_ != State::Active || !holdsLease()) break;
        {
          std::lock_guard lk(run_mu_);
          if (stopping_) break;
        }
        std::this_thread::yield();
      }
      if (removed > 0)
        nvr::log::json({{"event", "cluster.oplog_pruned"}, {"removed", removed}, {"base_seq", db_.oplogBaseSeq()}});
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "cluster.oplog_prune_failed"}, {"error", e.what()}});
    }
  }
}

void ClusterService::run() {
  for (;;) {
    {
      std::unique_lock lk(run_mu_);
      // 획득을 노리는 동안(candidate · fenced)은 재시도 간격으로 돈다(R7.2 — 0.5초마다 acquire).
      const State s = state_;
      const int ms = s == State::Candidate || s == State::Fenced ? cfg_.acquire_retry_ms : cfg_.heartbeat_ms;
      run_cv_.wait_for(lk, std::chrono::milliseconds(ms), [this] { return stopping_ || wake_; });
      if (stopping_) return;
      wake_ = false;
    }
    round();
  }
}

void ClusterService::round() {
  std::lock_guard work(work_mu_);
  // 이 스레드가 예외로 끝나면 프로세스가 죽는다 — DB · 네트워크 오류는 남기고 다음 바퀴에 다시 본다.
  try {
    applyForce();
    if (state_ == State::Active)
      roundActive();
    else
      roundPassive();
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "cluster.round_failed"}, {"error", e.what()}});
  }
}

std::vector<ClusterService::Seen> ClusterService::pollPeers() {
  std::vector<Seen> seen;
  std::vector<std::pair<std::string, std::string>> changes;  // (event, peer) — 잠금 밖에서 알린다
  for (size_t i = 0; i < cfg_.peers.size(); ++i) {
    const int64_t sent = mono();
    auto hb = getJson(cfg_.tls, cfg_.peers[i], "/api/v1/cluster/heartbeat", cfg_.heartbeat_ms,
                      std::max(cfg_.heartbeat_ms * 2, 500));
    const int64_t took_us = mono() - sent;
    std::lock_guard lk(mu_);
    Peer& p = peers_[i];
    const bool was_up = p.state != "unknown";
    const std::string name = !p.node.empty() ? p.node : !cfg_.peers[i].node_id.empty() ? cfg_.peers[i].node_id : cfg_.peers[i].url;
    if (!hb) {
      p.state = "unknown";
      if (was_up) changes.push_back({"peer_down", name});  // 하트비트 실패만(oplog 당기기 실패는 아님)
      ++p.failures;
      continue;
    }
    if (!was_up) changes.push_back({"peer_up", hb->value("node", name)});
    p.failures = 0;
    p.rtt_ms = static_cast<double>(took_us) / 1000.0;
    p.load = json::object();
    putLoad(p.load, *hb);
    if (const auto cp = hb->find("can_promote"); cp != hb->end() && cp->is_boolean())
      p.can_promote = cp->get<bool>();
    else
      p.can_promote.reset();
    p.api = hb->value("url", p.api);
    p.media = hb->value("media", p.media);
    p.state = hb->value("state", std::string{"unknown"});
    if (p.state == "active") last_active_ = hb->value("node", name);
    p.epoch = hb->value("epoch", int64_t{0});
    p.oplog_seq = hb->value("oplog_seq", int64_t{0});
    p.priority = hb->value("priority", 0);
    p.camera_sessions.clear();
    if (const auto cs = hb->find("camera_sessions"); cs != hb->end() && cs->is_object())
      for (const auto& [cam, n] : cs->items())
        if (n.is_number_integer() && n.get<int64_t>() > 0 && n.get<int64_t>() <= 64) p.camera_sessions[cam] = n.get<int>();
    p.recording_digest.clear();
    if (const auto rd = hb->find("recording_digest"); rd != hb->end() && rd->is_array())
      for (const auto& c : *rd)
        if (c.is_string()) p.recording_digest.insert(c.get<std::string>());
    for (const auto& c : p.recording_digest) p.recording_seen_us[c] = nvr::nowUs();
    p.record_blocked.clear();
    if (const auto rb = hb->find("record_blocked"); rb != hb->end() && rb->is_array())
      for (const auto& c : *rb)
        if (c.is_string()) p.record_blocked.insert(c.get<std::string>());
    p.last_ok_us = nvr::nowUs();
    peer_seen_ = true;
    seen.push_back({i, std::move(*hb)});
  }
  if (on_event)
    for (const auto& [ev, peer] : changes) {
      auto j = clusterEvent(ev);
      j["peer"] = peer;
      on_event(j);
    }
  return seen;
}

void ClusterService::roundActive() {
  const int64_t e = epoch_;
  const int64_t sent = mono();
  // 암호 모듈이 60초 넘게 비정상이면 갱신을 멈춰 임대를 내려놓는다 — 평문으로 녹화할 수 없다(R7.2).
  const bool crypto = cryptoHealthy();
  // 투표자 모두에 병렬로 갱신한다 — 한 곳이 느리거나 죽어도 다른 곳의 표로 마감을 늘린다. 마감은 표가 오는 대로 늘린다
  // (느린 투표자를 기다리는 동안 이미 받은 표의 마감이 지나 버리지 않게).
  auto extend = [this, sent] {
    const int64_t until = sent + int64_t{cfg_.lease_ms} * 1000;
    int64_t cur = lease_deadline_us_;
    while (cur < until && !lease_deadline_us_.compare_exchange_weak(cur, until)) {
    }
  };
  std::vector<std::future<int64_t>> votes;  // 거절이면 투표자가 아는 epoch, 받아 주면 0
  if (crypto) {
    const json body = {{"op", "renew"}, {"node", cfg_.node_id}, {"epoch_seen", e}};
    for (const auto& to : cfg_.peers)
      votes.push_back(std::async(std::launch::async, [this, to, body, extend]() -> int64_t {
        auto j = postJson(cfg_.tls, to, "/api/v1/cluster/lease", body, cfg_.heartbeat_ms,
                          std::max(cfg_.lease_ms / 2, 1000));
        if (!j) return 0;
        if (!j->value("granted", false)) return j->value("epoch", int64_t{0});
        extend();
        return 0;
      }));
    if (witness_)
      votes.push_back(std::async(std::launch::async, [this, e, extend]() -> int64_t {
        auto w = witness_->renew(cfg_.node_id, e);
        if (!w.granted) return w.epoch;
        extend();
        return 0;
      }));
  }
  const auto seen = pollPeers();
  int64_t higher = 0;
  for (auto& f : votes)
    if (const int64_t refused = f.get(); refused > e) higher = std::max(higher, refused);
  std::string split_peer;
  for (const auto& s : seen) {
    if (s.hb.value("state", "") != "active") continue;
    const int64_t pe = s.hb.value("epoch", int64_t{0});
    if (pe > e) higher = std::max(higher, pe);
    if (pe == e) split_peer = cfg_.peers[s.idx].node_id;
  }
  for (const auto& s : seen)
    if (e > 0 && s.hb.value("split_brain_epoch", int64_t{0}) == e) split_peer = cfg_.peers[s.idx].node_id;
  // 더 큰 epoch 를 보면 곧바로 내려온다.
  if (higher > e) {
    setState(State::Standby, higher, "higher_epoch", State::Active);
    return;
  }
  // 같은 epoch 의 Active 가 또 있다(분할 뇌) — 어느 쪽 쓰기가 옳은지 여기서 알 수 없으므로 둘 다 격리한다.
  // 격리된 두 노드는 증인 CAS 로 다시 하나만 오른다.
  if (!split_peer.empty()) {
    nvr::log::json({{"level", "error"},
                    {"event", "cluster.split_brain_detected"},
                    {"node", cfg_.node_id},
                    {"peer", split_peer},
                    {"epoch", e}});
    audit("cluster.split_brain_detected", "failed", "same_epoch_active", {{"epoch", e}, {"peer", split_peer}});
    lease_deadline_us_ = 0;
    split_epoch_ = e;
    setState(State::Fenced, e, "split_brain", State::Active);
    return;
  }
  // 자기 펜싱: 마감은 받아 준 갱신을 "보낸" 시각 + L 이다. 투표자는 받은 시각 + L + Δ 까지 다른 노드에 표를 주지
  // 않으므로, 투표자가 다른 노드를 받아 줄 때 이 노드는 이미 멈춰 있다(R7.2). holdsLease() 는 부를 때마다 마감을 본다.
  if (!forced_ && mono() >= lease_deadline_us_) {
    lease_deadline_us_ = 0;
    setState(State::Fenced, e, crypto ? "lease_expired" : "crypto_unhealthy", State::Active);
    return;
  }
  maybeAutoFailback();
}

void ClusterService::maybeAutoFailback() {
  // 되돌림은 수동이 기본(R7.2). 켜져 있으면 priority 가 높은 Standby 가 연속 3바퀴(하트비트) 정상일 때 한 번 넘긴다 —
  // 막 돌아온 노드가 흔들릴 때 넘겼다 다시 받지 않게. 따라잡기 · 증인 · 상대 수락은 수동 전환과 같은 절차가 본다.
  // 따라잡은(하트비트 oplog_seq >= 내 마지막 seq) · 유지보수가 아닌 Standby 만 센다(리뷰 f44e MAJOR) — 아니면 전환이 쓰기를
  // 멈춘 채 catch_up_timeout 까지 기다리다 실패를 되풀이한다. 실패한 뒤에는 1분 물러선다.
  constexpr int kStableRounds = 3;
  constexpr int64_t kRetryUs = 60'000'000;
  bool better = false;
  if (cfg_.auto_failback && !forced_ && witness_ && holdsLease() && mono() >= failback_retry_us_) {
    const int64_t last = db_.lastSeq();
    std::lock_guard lk(mu_);
    const std::string maint = maintenance_.is_object() ? maintenance_.value("node", "") : "";
    for (const auto& p : peers_)
      better = better || (p.state == "standby" && p.failures == 0 && p.priority > cfg_.priority &&
                          p.oplog_seq >= last && p.node != maint);
  }
  if (!better) {
    failback_rounds_ = 0;
    return;
  }
  if (++failback_rounds_ < kStableRounds) return;
  if (failback_.valid() && failback_.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
  failback_rounds_ = 0;
  failback_ = std::async(std::launch::async, [this] {
    std::string err;
    if (!switchover(&err, "auto_failback")) {
      failback_retry_us_ = mono() + kRetryUs;
      nvr::log::json({{"level", "warn"}, {"event", "cluster.auto_failback_failed"}, {"error", err}});
    }
  });
}

void ClusterService::roundPassive() {
  const State s = state_;
  const auto seen = pollPeers();
  const Seen* best = nullptr;
  for (const auto& p : seen)
    if (p.hb.value("state", "") == "active" &&
        (!best || p.hb.value("epoch", int64_t{0}) > best->hb.value("epoch", int64_t{0})))
      best = &p;

  if (best && best->hb.value("epoch", int64_t{0}) >= epoch_) {
    const ClusterConfig::Endpoint& from = cfg_.peers[best->idx];
    const int64_t be = best->hb.value("epoch", int64_t{0});
    {
      std::lock_guard lk(mu_);
      fails_ = 0;
      active_url_ = from.url;
    }
    bool behind = false;
    {
      std::lock_guard lk(mu_);
      behind = sync_reason_ == "schema_behind";
    }
    // schema_behind 는 이 실행 파일을 올리기 전까지 syncing 그대로 — 더 큰 epoch 만 이어 받는다.
    if (behind)
      setState(State::Syncing, be, "schema_behind", s);
    else if (s != State::Standby || be > epoch_)
      setState(State::Standby, be, "follow", s);
    followMaintenance(best->hb);
    fetchConfigKey(from);
    try {
      replicateFrom(from, best->hb.value("oplog_seq", int64_t{0}));
    } catch (const ResyncBlocked& e) {
      // 스냅숏을 미룬 채다 — 처음 막힌 때를 지키고(같은 까닭이면) status 로 드러낸다(3e11 리뷰2 MINOR ④)
      std::lock_guard lk(mu_);
      repl_error_ = e.what();
      if (!resync_blocked_.is_object() || resync_blocked_.value("reason", "") != e.reason ||
          resync_blocked_.value("from", "") != from.node_id)
        resync_blocked_ = {{"reason", e.reason}, {"since_us", nvr::nowUs()}, {"from", from.node_id}};
    } catch (const std::exception& e) {
      std::lock_guard lk(mu_);
      repl_error_ = e.what();
    }
    return;
  }

  // 따르지 않는 피어의 더 큰 epoch 도 이어 받는다 — 획득 요청의 epoch_seen 이 증인보다 작으면 거절된다. 격리된 노드는
  // 그 사이 다른 노드가 새 epoch 를 얻었으므로 standby 가 된다.
  for (const auto& p : seen)
    if (const int64_t pe = p.hb.value("epoch", int64_t{0}); pe > epoch_)
      setState(s == State::Fenced ? State::Standby : s, pe, "peer_epoch", s);
  {
    std::lock_guard lk(mu_);
    ++fails_;
  }
  if (!shouldAcquire(seen)) {
    if (state_ == State::Candidate) setState(State::Standby, epoch_, "defer", State::Candidate);
    return;
  }
  if (state_ == State::Standby) setState(State::Candidate, epoch_, "no_active", State::Standby);
  tryAcquire();
}

bool ClusterService::shouldAcquire(const std::vector<Seen>& seen) {
  if (cfg_.role == "archive" || !witness_) return false;  // 획득은 증인의 CAS 로만 한다
  if (maintenanceOfMe()) return false;  // 유지보수 중인 노드는 자동 승격하지 않는다(S14c — 끝내기 전까지)
  if (!cryptoHealthy()) return false;
  // 격리된 노드는 투표자에 닿는 대로 다시 시도한다(R7.3).
  if (state_ == State::Fenced) return true;
  int fails = 0;
  bool peer_seen = false;
  int64_t started = 0;
  {
    std::lock_guard lk(mu_);
    fails = fails_;
    peer_seen = peer_seen_;
    started = started_us_;
  }
  if (fails < cfg_.fail_threshold) return false;
  // 찬 시동(R7.2): 시작한 뒤 cold_start_wait_ms 동안은 피어를 기다린다 — 함께 켜진 두 노드 가운데 한쪽만 시도하게.
  // 끝내 안 보이면 혼자 시도한다(증인 표가 있어야 성립한다). 그 뒤에는 둘 다 시도해도 증인 CAS 가 하나만 받는다 —
  // 증인에 닿지 않는 쪽이 더 크다고 다른 쪽까지 막지 않게.
  if (mono() - started >= int64_t{cfg_.cold_start_wait_ms} * 1000) return true;
  if (!peer_seen) return false;
  // 피어가 보이면 (epoch, oplog_seq, priority) 가 큰 쪽만 시도한다. 모두 같으면 node id 로 가른다.
  const auto mine = std::make_tuple(epoch_.load(), db_.lastSeq(), cfg_.priority, cfg_.node_id);
  for (const auto& p : seen) {
    if (p.hb.value("state", "") == "active") continue;  // 내 epoch 보다 작은 옛 Active — 곧 내려온다
    const auto theirs = std::make_tuple(p.hb.value("epoch", int64_t{0}), p.hb.value("oplog_seq", int64_t{0}),
                                        p.hb.value("priority", 0), p.hb.value("node", std::string{}));
    if (theirs > mine) return false;
  }
  return true;
}

void ClusterService::tryAcquire() {
  std::string prev;
  {
    std::lock_guard lk(vote_mu_);
    // 자기 표: 다른 노드에게 한 약속이 남아 있으면 그 노드가 아직 Active 일 수 있다(R7.2 — 같은 규칙).
    if (!vote_.holder.empty() && vote_.holder != cfg_.node_id && mono() < vote_.deadline_us) return;
    prev = vote_.holder;
  }
  const State s = state_;
  const int64_t e = epoch_;
  const std::string reason = e == 0 ? "bootstrap" : prev == cfg_.node_id ? "reacquire" : "failover";
  const int64_t sent = mono();
  const auto w = witness_->acquire(cfg_.node_id, e, cfg_.priority, db_.lastSeq(), reason);
  if (w.status != 200) return;  // 증인에 닿지 않았거나 비밀이 틀렸다 — 지금 상태로 다시 시도한다
  if (w.granted) {
    try {
      promote(w.epoch, reason, prev, sent);
    } catch (const std::exception& ex) {
      // 지나가는 오류(재기록 BUSY · 디스크 등)는 다음 바퀴에 다시 — 계속되면 조용히 되풀이되지 않게 드러낸다(재리뷰2 MINOR)
      if (promote_fails_++ == 0) promote_fail_since_us_ = nvr::nowUs();
      if (promote_fails_ == std::max(cfg_.promote_blocked_rounds, 1)) {
        {
          std::lock_guard lk(mu_);
          promote_blocked_ = {{"reason", ex.what()}, {"since_us", promote_fail_since_us_}};
        }
        nvr::log::json({{"level", "critical"}, {"event", "cluster.promote_blocked"}, {"rounds", promote_fails_}, {"error", ex.what()}});
        audit("cluster.promote_blocked", "failed", "승격이 연속 실패한다", {{"rounds", promote_fails_}, {"error", ex.what()}});
      }
      throw;
    }
    promote_fails_ = 0;
    std::lock_guard lk(mu_);
    promote_blocked_ = json();
    return;
  }
  // 거절 — 증인이 아는 epoch 를 이어 받는다. 격리된 노드는 그 사이 다른 노드가 얻었으면 standby 가 된다(R7.3).
  const bool lost = s == State::Fenced && !w.holder.empty() && w.holder != cfg_.node_id;
  if (w.epoch > e || lost) setState(lost ? State::Standby : s, w.epoch, "witness_epoch", s);
}

void ClusterService::promote(int64_t epoch, const std::string& reason, const std::string& prev_node,
                             int64_t lease_from_us) {
  // epoch 를 먼저 올리고(이 뒤 항목이 새 epoch 를 단다), epoch_history 를 새 epoch 의 첫 oplog 항목으로 남긴다(복제 —
  // 돌아온 노드가 갈래점을 이것으로 찾는다, R7.4). start_seq 는 그 앞의 마지막 seq. 그다음 보관함 재기록(첫 쓰기 전).
  db_.setEpoch(std::max(db_.epoch(), epoch));
  recordEpoch(db_, epoch, cfg_.node_id, db_.lastSeq(), reason, prev_node);
  rewriteHolds();
  {
    std::lock_guard lk(vote_mu_);
    Vote v{cfg_.node_id, epoch, lease_from_us + int64_t{cfg_.lease_ms + cfg_.grace_ms} * 1000};
    saveVote(v);
    vote_ = v;
  }
  lease_deadline_us_ = lease_from_us + int64_t{cfg_.lease_ms} * 1000;
  if (!setState(State::Active, epoch, reason)) return;
  {
    std::lock_guard lk(mu_);
    fails_ = 0;
    active_url_.clear();
  }
  clearOwnMaintenance();
  {
    std::lock_guard lk(mu_);
    sync_reason_.clear();  // Active — syncing 이유는 끝났다(schema_behind 노드도 장애 때는 승격, R7.8)
  }
  audit("cluster.acquire", "ok", reason, {{"epoch", epoch}, {"prev_node", prev_node}});
}

void ClusterService::applyForce() {
  const std::string raw = db_.localGet(kForceKey);
  if (raw.empty()) return;
  const json f = json::parse(raw, nullptr, false);
  const int64_t e = f.is_object() ? f.value("epoch", int64_t{0}) : 0;
  const std::string applied = db_.localGet(kForceAppliedKey);
  if (e <= 0 || (!applied.empty() && std::stoll(applied) >= e)) return;
  db_.localSet(kForceAppliedKey, std::to_string(e));
  const std::string reason = f.value("reason", std::string{});
  if (e < epoch_) {
    nvr::log::json({{"level", "warn"}, {"event", "cluster.force_active_ignored"}, {"epoch", e}, {"current", epoch_.load()}});
    return;
  }
  // 강제 단독 운영(R7.2 이중 장애 비상 수단) — 투표 없이 이 epoch 의 Active 가 된다. 더 큰 epoch 를 보면 내려온다.
  {
    std::lock_guard lk(vote_mu_);
    Vote v{cfg_.node_id, e, mono() + int64_t{cfg_.lease_ms + cfg_.grace_ms} * 1000};
    saveVote(v);
    vote_ = v;
  }
  forced_ = true;
  // 강제 승격도 새 epoch 의 첫 항목으로 epoch_history 를 남긴다 — 돌아온 노드가 갈래점을 찾게(리뷰2 M1).
  // nvr-server --force-active(forceActive)가 이미 그 epoch 행을 남겼으면 다시 적지 않는다 — 다시 적으면 start_seq 가
  // 그 기록 항목 뒤로 밀려 갈라진 꼬리의 첫 항목을 놓친다.
  db_.setEpoch(std::max(db_.epoch(), e));
  if (db_.query("SELECT 1 FROM epoch_history WHERE epoch=?", {e}).empty())
    recordEpoch(db_, e, cfg_.node_id, db_.lastSeq(), "force", "");
  if (!setState(State::Active, e, "force")) {
    forced_ = false;
    return;
  }
  clearOwnMaintenance();
  {
    std::lock_guard lk(mu_);
    sync_reason_.clear();
  }
  nvr::log::json({{"level", "warn"}, {"event", "cluster.force_active"}, {"epoch", e}, {"reason", reason},
                  {"msg", "강제 단독 운영"}});
  // 행위자는 명령을 친 OS 사용자다(R8.11). 옛 명령이 남긴 요청에는 없다.
  audit("cluster.force_active", "ok", reason,
        {{"epoch", e}, {"local", true}, {"local_admin", f.value("local_admin", std::string{})}},
        f.value("os_user", std::string{}));
}

bool ClusterService::cryptoHealthy() {
  const bool ok = cfg_.crypto_ok ? cfg_.crypto_ok() : kc_get_state() == KC_STATE_APPROVED;
  std::lock_guard lk(mu_);
  if (ok) {
    crypto_bad_since_us_ = 0;
    return true;
  }
  const int64_t now = mono();
  if (crypto_bad_since_us_ == 0) crypto_bad_since_us_ = now;
  return now - crypto_bad_since_us_ < int64_t{cfg_.crypto_fail_ms} * 1000;
}

std::string ClusterService::ackedParam() {
  // 적용한 끝과 그 항목의 epoch — 스냅숏 직후처럼 내 oplog 에 그 항목이 없으면 싣지 않는다(Active 는 after 로 센다).
  const int64_t last = db_.lastSeq();
  const auto mine = last > 0 ? db_.oplogAfter(last - 1, 1) : std::vector<db::OplogEntry>{};
  if (mine.empty() || mine[0].seq != last) return {};
  return "&acked=" + std::to_string(last) + "&acked_epoch=" + std::to_string(mine[0].epoch);
}

void ClusterService::replicateFrom(const ClusterConfig::Endpoint& from, int64_t active_seq) {
  const std::string& url = from.url;
  int64_t seq = db_.lastSeq();
  const char* resync = nullptr;
  if (active_seq < seq) resync = "ahead";  // 내가 active 에 없는 쓰기를 가졌다

  if (!resync) {
    // 내 마지막 항목이 남아 있으면 active 의 같은 seq 와 epoch 를 맞춰 본다(갈라짐 확인). 스냅숏 직후처럼
    // 내 oplog 가 비었으면 확인할 것이 없다.
    auto mine = seq > 0 ? db_.oplogAfter(seq - 1, 1) : std::vector<db::OplogEntry>{};
    bool check = !mine.empty() && mine[0].seq == seq;
    int64_t after = check ? seq - 1 : seq;
    for (;;) {
      // 짧은 롱 폴링 — 작업 스레드의 한 바퀴(하트비트 주기) 안에서 기다린다. 보존 밖(410)이면 스냅숏.
      const auto reply = peerRequest(cfg_.tls, from.url, from.node_id, "GET",
                                     "/api/v1/cluster/oplog?after=" + std::to_string(after) +
                                         "&limit=" + std::to_string(kOplogPage) +
                                         ackedParam() +
                                         "&wait_ms=" + std::to_string(std::min(cfg_.heartbeat_ms / 2, 1000)),
                                     {}, cfg_.heartbeat_ms, kBulkTimeoutMs);
      if (reply.status == 410) {
        resync = "truncated";
        break;
      }
      const auto r = parsed(reply);
      if (!r) throw std::runtime_error("oplog 를 받지 못했다: " + url);
      auto entries = r->at("entries").get<std::vector<db::OplogEntry>>();
      size_t i = 0;
      if (check) {
        if (entries.empty() || entries[0].seq != seq || entries[0].epoch != mine[0].epoch) {
          resync = "diverged";
          break;
        }
        i = 1;
        check = false;
      }
      // active 의 oplog 가 내 다음 seq 부터 이어지지 않는다(그쪽도 스냅숏으로 비웠다).
      if ((i < entries.size() && entries[i].seq != seq + 1) ||
          (i == entries.size() && r->value("last_seq", int64_t{0}) > seq)) {
        resync = "gap";
        break;
      }
      // 새 판 항목 앞까지만 적용한다 — 그 항목부터는 적용하지 않고 syncing(schema_behind)(R7.4).
      std::optional<db::OplogEntry> newer;
      db_.transaction([&](db::Database& d) {
        for (; i < entries.size(); ++i) {
          if (entries[i].schema_version > db::Database::schemaVersion()) {
            newer = entries[i];
            break;
          }
          d.applyReplicated(entries[i]);
        }
      });
      if (newer) {
        enterSchemaBehind(*newer);
        break;
      }
      seq = db_.lastSeq();
      after = seq;
      if (static_cast<int>(entries.size()) < kOplogPage) break;
    }
  }

  if (resync) {
    auto snap = getJson(cfg_.tls, from, "/api/v1/cluster/snapshot", cfg_.heartbeat_ms, kBulkTimeoutMs);
    if (!snap) throw std::runtime_error("snapshot 을 받지 못했다: " + url);
    // 갈라졌으면 버려질 꼬리를 먼저 대장에 올린다 — 못 올리면 던져 스냅숏을 미룬다(R7.4)
    if (std::string(resync) == "diverged" || std::string(resync) == "ahead") uploadTail(from, *snap);
    db_.loadSnapshot(*snap);
    // loadSnapshot 은 epoch 를 스냅숏 값으로 되돌리므로 이미 본 큰 epoch 를 다시 적는다.
    db_.setEpoch(std::max(epoch_.load(), db_.epoch()));
    epoch_ = db_.epoch();
    nvr::log::json({{"event", "cluster.resync"}, {"reason", resync}, {"from", url}, {"seq", db_.lastSeq()}});
    std::lock_guard lk(mu_);
    ++snapshots_;
  }

  int64_t lag = std::max<int64_t>(0, active_seq - db_.lastSeq());
  std::lock_guard lk(mu_);
  repl_lag_ = lag;
  repl_ok_us_ = nvr::nowUs();
  repl_error_.clear();
  resync_blocked_ = json();
}

bool ClusterService::setState(State to, int64_t epoch, const std::string& reason, std::optional<State> expect) {
  std::lock_guard lk(state_mu_);
  const State from = state_;
  if (expect && from != *expect) return false;
  // 작은 epoch 를 근거로 한 결정은 늦은 것이다 — Active 로 올리지도, Active 를 내리지도 않는다.
  if (epoch < epoch_ && (to == State::Active || from == State::Active)) return false;
  // epoch 를 먼저 저장하고 상태를 바꾼다 — 새 Active 의 첫 쓰기가 옛 epoch 를 달지 않게.
  const int64_t e = std::max(epoch_.load(), epoch);
  if (e != db_.epoch()) db_.setEpoch(e);
  epoch_ = e;
  if (to != State::Active) forced_ = false;
  if (to == State::Active) split_epoch_ = 0;
  if (from == to) return true;
  state_ = to;
  if (to == State::Active) {  // on_state_change 앞에 — 받는 쪽이 곧바로 읽는다
    std::lock_guard lk(mu_);
    activation_ = {reason, last_active_ == cfg_.node_id ? "" : last_active_, e};
  }
  nvr::log::json({{"event", "cluster.state"},
                  {"node", cfg_.node_id},
                  {"state", stateName(to)},
                  {"from", stateName(from)},
                  {"epoch", e},
                  {"reason", reason}});
  if (to == State::Fenced) audit("cluster.fenced", "ok", reason, {{"epoch", e}});
  if (on_state_change) on_state_change(to);
  recordLastState(db_, to, e);
  // SSE cluster — 분할 뇌로 격리되면 conflict, 그 밖의 격리는 fenced, 수동 전환은 switchover, 새 판 대기는 syncing(reason),
  // 나머지는 Active 노드가 바뀌었을 때만 failover(H2-B1 — Standby ↔ Candidate 오감 · 같은 노드 재획득 · 첫 시동은 아님)
  std::string event = reason == "split_brain"    ? "conflict"
                      : to == State::Fenced      ? "fenced"
                      : reason == "switchover"   ? "switchover"
                      : reason == "schema_behind" ? "syncing"
                                                  : "";
  json ev = clusterEvent(event);
  // 이 노드가 Active 였다가 내려간다 — 앞선 Active 는 나다(같은 바퀴의 하트비트가 last_active_ 를 먼저 새 Active 로
  // 덮었을 수 있다, 리뷰 F1). 그 밖에는 마지막으로 안 Active 와 다를 때만.
  if (event.empty() && from == State::Active) event = "failover";
  if (const std::string active = ev.value("active_node", ""); !active.empty()) {
    std::lock_guard lk(mu_);
    if (event.empty() && !last_active_.empty() && active != last_active_) event = "failover";
    last_active_ = active;
  }
  if (event.empty() || !on_event) return true;
  ev["event"] = event;
  if (event == "syncing") ev["reason"] = reason;
  // 녹화 공백(H5-2)은 새 Active 가 잰 뒤 같은 event · epoch 로 다시 낸다 — 지금은 아직 모른다(ui 배너)
  if (event == "failover" || event == "switchover") ev["max_gap_ms"] = nullptr;
  on_event(ev);
  return true;
}

void ClusterService::audit(const std::string& action, const std::string& result, const std::string& reason,
                           json detail, const std::string& username) {
  if (!on_audit) return;
  auth::AuditEvent ev;
  ev.username = username;
  ev.action = action;
  ev.target = cfg_.node_id;
  ev.result = result;
  ev.reason = reason;
  ev.detail = std::move(detail);
  try {
    on_audit(ev);
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "error"}, {"event", "cluster.audit_failed"}, {"action", action}, {"error", e.what()}});
  }
}

bool ClusterService::switchover(std::string* error, const std::string& why) {
  if (!holdsLease()) {
    *error = "이 노드는 임대를 가진 active 가 아니다";
    return false;
  }
  if (!witness_) {
    *error = "증인이 없어 임대를 넘길 수 없다";
    return false;
  }
  ClusterConfig::Endpoint target;
  {
    std::lock_guard lk(mu_);
    for (const auto& p : peers_)
      if (p.state == "standby" && !p.node.empty()) {
        target = {p.node, p.url};
        break;
      }
    if (!target.node_id.empty() && maintenance_.is_object() && maintenance_.value("node", "") == target.node_id) {
      *error = "유지보수 중인 노드(" + target.node_id + ")로는 넘기지 않는다 — 먼저 유지보수를 끝낸다";
      return false;
    }
  }
  const std::string &url = target.url, &to = target.node_id;
  if (to.empty()) {
    *error = "넘겨받을 standby 피어가 보이지 않는다";
    return false;
  }
  const int64_t e = epoch_;
  // ① 쓰기를 멈춘다 ② Standby 가 마지막 seq 까지 따라잡았는지 본다(최대 switchover_catchup_ms). 넘으면 취소하고
  // 쓰기를 재개한다. 그동안 작업 스레드는 임대를 계속 갱신한다.
  writes_paused_ = true;
  const int64_t last = db_.lastSeq();
  bool caught = false;
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(cfg_.switchover_catchup_ms);
  while (holdsLease() && std::chrono::steady_clock::now() < until) {
    auto hb = getJson(cfg_.tls, target, "/api/v1/cluster/heartbeat", cfg_.heartbeat_ms,
                      std::max(cfg_.heartbeat_ms * 2, 500));
    if ((caught = hb && hb->value("oplog_seq", int64_t{0}) >= last)) break;
    std::unique_lock lk(run_mu_);
    if (run_cv_.wait_for(lk, std::chrono::milliseconds(50), [this] { return stopping_; })) break;
  }
  if (!caught) {
    writes_paused_ = false;
    *error = "standby 가 " + std::to_string(cfg_.switchover_catchup_ms / 1000) + "초 안에 따라잡지 못했다 — 전환을 취소했다";
    audit("cluster.switchover", "failed", "catch_up_timeout", {{"to", to}, {"epoch", e}});
    return false;
  }

  std::lock_guard work(work_mu_);
  // 이제부터는 실패해도 같은 epoch 로 되돌아가지 않는다(R7.2) — 먼저 내려오고, 정상 획득 절차로만 다시 오른다.
  const bool down = setState(State::Standby, e, "switchover", State::Active);
  writes_paused_ = false;
  if (!down) {
    *error = "전환 중에 상태가 바뀌었다";
    return false;
  }
  lease_deadline_us_ = 0;
  // ③ 투표자 둘의 기록을 {holder: to, epoch: e+1} 로 바꾼다 — 증인 먼저(CAS · fsync), 그다음 대상의 표.
  const auto w = witness_->transfer(cfg_.node_id, e, to, last);
  if (!w.granted) {
    *error = "증인이 임대 이전을 받지 않았다 — 이 노드는 standby 로 남는다";
    audit("cluster.switchover", "failed", "witness_refused", {{"to", to}, {"epoch", e}});
    return false;
  }
  {
    std::lock_guard lk(vote_mu_);
    Vote v{to, w.epoch, mono() + int64_t{cfg_.lease_ms + cfg_.grace_ms} * 1000};
    saveVote(v);
    vote_ = v;
  }
  setState(State::Standby, w.epoch, "switchover");
  auto r = postJson(cfg_.tls, target, "/api/v1/cluster/lease",
                    {{"op", "transfer"}, {"node", cfg_.node_id}, {"epoch_seen", e}, {"to", to}, {"start_seq", last}},
                    cfg_.heartbeat_ms, kBulkTimeoutMs);
  if (!r || !r->value("granted", false)) {
    // 증인 기록은 이미 대상에게 넘어갔다 — 대상은 약속이 끝난 뒤 정상 획득으로 오른다.
    *error = "대상 노드가 이전을 받지 않았다 — 이 노드는 standby 로 남는다";
    audit("cluster.switchover", "failed", "peer_refused", {{"to", to}, {"epoch", w.epoch}});
    return false;
  }
  {
    std::lock_guard lk(mu_);
    active_url_ = url;
    fails_ = 0;
  }
  audit("cluster.switchover", "ok", why, {{"from", cfg_.node_id}, {"to", to}, {"epoch", w.epoch}});
  return true;
}

std::vector<nvr::dto::ClusterNode> ClusterService::nodes() const {
  std::vector<nvr::dto::ClusterNode> out;
  out.push_back({cfg_.node_id, cfg_.self_url, cfg_.media_url, stateName(state_)});
  std::lock_guard lk(mu_);
  for (const auto& p : peers_) out.push_back({p.node, p.api, p.media, p.state});
  return out;
}

void ClusterService::emitLedger() {
  if (!on_event) return;
  const auto r = db_.query("SELECT COUNT(*) AS n FROM repl_conflicts WHERE state = 'pending'");
  json ev = clusterEvent("conflict_ledger");
  ev["pending"] = r.empty() ? 0 : r[0]["n"].get<int64_t>();
  on_event(ev);
}

json ClusterService::clusterEvent(const std::string& event) const {
  json nodes_j = json::array();
  std::string active = state_ == State::Active ? cfg_.node_id : "";
  for (const auto& n : nodes()) {
    nodes_j.push_back({{"id", n.id}, {"state", n.role}});
    if (active.empty() && n.role == "active") active = n.id;
  }
  return {{"state", stateName(state_)}, {"epoch", epoch_.load()}, {"active_node", active}, {"nodes", nodes_j}, {"event", event}};
}

json ClusterService::status() const {
  int64_t seq = db_.lastSeq();
  const State s = state_;
  json j = {{"node", cfg_.node_id},
            {"name", cfg_.node_name},
            {"config_role", cfg_.role},
            {"state", stateName(s)},
            {"role", stateName(s)},  // 화면이 읽는 이름(S14) — state 와 같은 값
            {"lease_ms", cfg_.lease_ms},
            {"epoch", epoch_.load()},
            {"priority", cfg_.priority},
            {"holds_lease", holdsLease()},
            {"forced", s == State::Active && forced_ && !single_},
            {"lease_remaining_ms", s == State::Active && !forced_
                                       ? std::max<int64_t>(0, (lease_deadline_us_ - mono()) / 1000)
                                       : int64_t{0}},
            {"oplog_seq", seq},
            {"url", cfg_.self_url},
            {"media", cfg_.media_url},
            {"witness", cfg_.witness.url}};
  {
    std::lock_guard lk(vote_mu_);
    j["vote"] = {{"holder", vote_.holder},
                 {"epoch", vote_.epoch},
                 {"remaining_ms", std::max<int64_t>(0, (vote_.deadline_us - mono()) / 1000)}};
  }
  if (node_load) putLoad(j, node_load());  // 수집 관리자의 잠금 — mu_ 밖에서
  j["can_promote"] = canPromote();
  std::lock_guard lk(mu_);
  j["sync_reason"] = sync_reason_.empty() ? json(nullptr) : json(sync_reason_);
  j["holds_warning"] = holds_warning_.is_null() ? json(nullptr) : holds_warning_;
  j["ck_warning"] = ck_warning_.is_null() ? json(nullptr) : ck_warning_;
  j["resync_blocked"] = resync_blocked_.is_null() ? json(nullptr) : resync_blocked_;
  j["promote_blocked"] = promote_blocked_.is_null() ? json(nullptr) : promote_blocked_;
  if (maintenance_.is_object()) j["maintenance"] = maintenance_;
  j["fail_count"] = fails_;
  j["replication"] = {{"source", active_url_},
                      {"lag_seq", repl_lag_},
                      {"last_ok_us", repl_ok_us_},
                      {"snapshots", snapshots_},
                      {"error", repl_error_}};
  json peers = json::array();
  for (const auto& p : peers_)
    peers.push_back({{"url", p.url},
                     {"node", p.node},
                     {"api", p.api},
                     {"media", p.media},
                     {"state", p.state},
                     {"role", p.state},
                     {"epoch", p.epoch},
                     {"oplog_seq", p.oplog_seq},
                     {"last_ok_us", p.last_ok_us},
                     {"heartbeat_failures", p.failures},
                     {"acked_seq", p.acked_seq}});
  for (size_t i = 0; i < peers_.size(); ++i) {
    if (peers_[i].rtt_ms >= 0) peers[i]["heartbeat_rtt_ms"] = peers_[i].rtt_ms;
    if (peers_[i].can_promote) peers[i]["can_promote"] = *peers_[i].can_promote;
    peers[i].update(peers_[i].load);
  }
  j["peers"] = std::move(peers);
  return j;
}

}  // namespace nvr::server::cluster
