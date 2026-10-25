#include "cluster/cluster_service.h"

#include <asio.hpp>

#include <algorithm>
#include <chrono>
#include <optional>
#include <stdexcept>

#include "nvrcore/log.h"
#include "nvrcore/time.h"

namespace nvr::server::cluster {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

constexpr const char* kSecretHeader = "X-NVR-Cluster-Secret";
constexpr int kOplogPage = 1000;
constexpr int kOplogMaxLimit = 10000;
// oplog · snapshot 은 크기가 하트비트와 달라 읽기 시간을 넉넉히 둔다.
constexpr int kBulkTimeoutMs = 30000;

bool startsWith(const std::string& s, std::string_view prefix) { return s.rfind(prefix, 0) == 0; }

// 길이가 같으면 끝까지 비교한다(비밀 값을 시간 차로 알아내지 못하게).
bool sameSecret(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  unsigned char diff = 0;
  for (size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
  return diff == 0;
}

// "http://h:p/path" → ("http://h:p", "/path")
std::pair<std::string, std::string> splitUrl(const std::string& url) {
  auto scheme_end = url.find("://");
  auto slash = url.find('/', scheme_end == std::string::npos ? 0 : scheme_end + 3);
  if (slash == std::string::npos) return {url, "/"};
  return {url.substr(0, slash), url.substr(slash)};
}

// ca_pem 은 https 피어의 인증서를 검증할 CA(비면 시스템 신뢰 저장소).
httplib::Client client(const std::string& base, int connect_ms, int read_ms, const std::string& ca_pem) {
  httplib::Client cli(base);
  if (!ca_pem.empty()) cli.load_ca_cert_store(ca_pem.data(), ca_pem.size());
  cli.set_connection_timeout(std::chrono::milliseconds(connect_ms));
  cli.set_read_timeout(std::chrono::milliseconds(read_ms));
  cli.set_write_timeout(std::chrono::milliseconds(read_ms));
  return cli;
}

// 200 이 아니거나 연결 · JSON 이 실패하면 nullopt
std::optional<json> getJson(const std::string& base, const std::string& path, const std::string& secret,
                            int connect_ms, int read_ms, const std::string& ca_pem) {
  auto cli = client(base, connect_ms, read_ms, ca_pem);
  auto r = cli.Get(path, httplib::Headers{{kSecretHeader, secret}});
  if (!r || r->status != 200) return std::nullopt;
  auto j = json::parse(r->body, nullptr, false);
  if (j.is_discarded()) return std::nullopt;
  return j;
}

bool tcpReachable(const std::string& host, const std::string& port, int timeout_ms) {
  asio::io_context io;
  asio::ip::tcp::resolver resolver(io);
  std::error_code ec;
  auto eps = resolver.resolve(host, port, ec);
  if (ec) return false;
  asio::ip::tcp::socket sock(io);
  bool ok = false;
  asio::async_connect(sock, eps, [&](const std::error_code& e, const asio::ip::tcp::endpoint&) { ok = !e; });
  io.run_for(std::chrono::milliseconds(timeout_ms));
  return ok;
}

}  // namespace

ClusterService::ClusterService(db::Database& db, api::ApiServer& api, ClusterConfig cfg)
    : db_(db), api_(api), cfg_(std::move(cfg)) {
  for (const auto& url : cfg_.peers) peers_.push_back(Peer{url});
  api_.setWriteGuard([this] { return isActive(); });
  registerRoutes();
}

ClusterService::~ClusterService() {
  stop();
  // 가드가 사라질 this 를 붙잡지 않게 하고, 이중화가 없어진 노드는 쓰기를 받지 않는다.
  api_.setWriteGuard([] { return false; });
}

bool ClusterService::secretOk(const Request& req) const {
  // 비밀을 정하지 않은 노드는 노드 사이 요청을 아무것도 받지 않는다.
  return !cfg_.secret.empty() && sameSecret(req.get_header_value(kSecretHeader), cfg_.secret);
}

json ClusterService::heartbeatJson() const {
  bool active = active_;
  return {{"node", cfg_.node_id},
          {"epoch", epoch_.load()},
          {"role", active ? "active" : "standby"},
          {"oplog_seq", db_.lastSeq()},
          {"lease_until", active ? nvr::nowUs() + int64_t{cfg_.lease_ms} * 1000 : 0},
          {"url", cfg_.self_url},
          {"media", cfg_.media_url}};
}

void ClusterService::registerRoutes() {
  auto unauthorized = [](Response& res) {
    api::sendError(res, 401, "unauthorized", "클러스터 비밀(X-NVR-Cluster-Secret)이 맞지 않다");
  };
  api_.publicRoute("GET", "/api/v1/cluster/heartbeat", [this, unauthorized](const Request& req, Response& res) {
    if (!secretOk(req)) return unauthorized(res);
    api::sendJson(res, 200, heartbeatJson());
  });
  api_.publicRoute("GET", "/api/v1/cluster/oplog", [this, unauthorized](const Request& req, Response& res) {
    if (!secretOk(req)) return unauthorized(res);
    int64_t after = req.has_param("after") ? std::stoll(req.get_param_value("after")) : 0;
    int limit = req.has_param("limit") ? std::stoi(req.get_param_value("limit")) : kOplogPage;
    limit = std::clamp(limit, 1, kOplogMaxLimit);
    // last_seq 를 먼저 읽는다 — 항목이 비었는데 last_seq 가 after 보다 크면 받는 쪽이 "구멍"으로 볼 수 있게.
    int64_t last = db_.lastSeq();
    api::sendJson(res, 200, {{"entries", db_.oplogAfter(after, limit)}, {"last_seq", last}});
  });
  api_.publicRoute("GET", "/api/v1/cluster/snapshot", [this, unauthorized](const Request& req, Response& res) {
    if (!secretOk(req)) return unauthorized(res);
    api::sendJson(res, 200, db_.snapshot());
  });
  // 계약 밖 노드 사이 라우트 — 수동 전환 때 내려가는 active 가 상대에게 승격을 요청한다. 본문은 요청한 쪽의
  // 하트비트 JSON 이고, 승격 전에 그 노드의 oplog 를 끝까지 당겨 잃는 쓰기가 없게 한다.
  api_.publicRoute("POST", "/api/v1/cluster/promote", [this, unauthorized](const Request& req, Response& res) {
    if (!secretOk(req)) return unauthorized(res);
    std::lock_guard work(work_mu_);
    if (cfg_.role == "archive") return api::sendError(res, 409, "conflict", "archive 노드는 승격하지 않는다");
    if (!active_) {
      auto body = req.body.empty() ? json::object() : json::parse(req.body);
      std::string from = body.value("url", std::string{});
      if (!from.empty()) {
        auto hb =
            getJson(from, "/api/v1/cluster/heartbeat", cfg_.secret, cfg_.heartbeat_ms, kBulkTimeoutMs, cfg_.ca_pem);
        if (!hb) return api::sendError(res, 409, "conflict", "요청한 노드의 하트비트를 받지 못했다: " + from);
        replicateFrom(from, hb->value("oplog_seq", int64_t{0}));
      }
      promote("switchover");
    }
    api::sendJson(res, 200, {{"epoch", epoch_.load()}, {"role", "active"}});
  });
  api_.route("GET", "/api/v1/cluster/status", "cluster.manage",
             [this](const Request&, Response& res, const auth::Principal&) { api::sendJson(res, 200, status()); });
  api_.route("POST", "/api/v1/cluster/switchover", "cluster.manage",
             [this](const Request&, Response& res, const auth::Principal&) {
               std::string error;
               if (!switchover(&error)) return api::sendError(res, 409, "conflict", error);
               api::sendJson(res, 200, status());
             });
}

void ClusterService::start() {
  if (thread_.joinable()) return;
  int64_t stored = db_.epoch();
  if (cfg_.role == "primary") {
    epoch_ = std::max<int64_t>(stored, 1);
    db_.setEpoch(epoch_);
    active_ = true;
  } else {
    epoch_ = stored;
    active_ = false;
  }
  {
    std::lock_guard lk(mu_);
    fails_ = 0;
    last_active_us_ = nvr::nowUs();  // 막 뜬 standby 도 임대 하나만큼은 기다린 뒤 승격한다.
  }
  {
    std::lock_guard lk(run_mu_);
    stopping_ = false;
  }
  round();
  thread_ = std::thread([this] { run(); });
}

void ClusterService::stop() {
  if (!thread_.joinable()) return;
  {
    std::lock_guard lk(run_mu_);
    stopping_ = true;
  }
  run_cv_.notify_all();
  thread_.join();
}

void ClusterService::run() {
  for (;;) {
    {
      std::unique_lock lk(run_mu_);
      if (run_cv_.wait_for(lk, std::chrono::milliseconds(cfg_.heartbeat_ms), [this] { return stopping_; })) return;
    }
    round();
  }
}

void ClusterService::round() {
  std::lock_guard work(work_mu_);
  // 피어 하트비트(잠금 없이 요청하고 결과만 반영한다)
  struct Seen {
    size_t idx;
    json hb;
  };
  std::vector<Seen> seen;
  bool any_failed = false;
  for (size_t i = 0; i < cfg_.peers.size(); ++i) {
    auto hb = getJson(cfg_.peers[i], "/api/v1/cluster/heartbeat", cfg_.secret, cfg_.heartbeat_ms,
                      std::max(cfg_.heartbeat_ms * 2, 500), cfg_.ca_pem);
    std::lock_guard lk(mu_);
    Peer& p = peers_[i];
    if (!hb) {
      any_failed = true;
      p.role = "unknown";
      continue;
    }
    p.node = hb->value("node", p.node);
    p.media = hb->value("media", p.media);
    p.role = hb->value("role", std::string{"unknown"});
    p.epoch = hb->value("epoch", int64_t{0});
    p.oplog_seq = hb->value("oplog_seq", int64_t{0});
    p.last_ok_us = nvr::nowUs();
    seen.push_back({i, std::move(*hb)});
  }

  // 가장 큰 epoch 의 active 피어. 같은 epoch 면 node id 가 작은 쪽을 앞세운다(둘 다 active 로 남지 않게).
  const Seen* best = nullptr;
  for (const auto& s : seen) {
    if (s.hb.value("role", "") != "active") continue;
    if (!best || s.hb.value("epoch", int64_t{0}) > best->hb.value("epoch", int64_t{0}) ||
        (s.hb.value("epoch", int64_t{0}) == best->hb.value("epoch", int64_t{0}) &&
         s.hb.value("node", "") < best->hb.value("node", "")))
      best = &s;
  }
  int64_t best_epoch = best ? best->hb.value("epoch", int64_t{0}) : 0;

  if (active_) {
    // 펜싱: 더 큰 epoch 의 active 를 보면 곧바로 내려온다.
    if (best && (best_epoch > epoch_ || (best_epoch == epoch_ && best->hb.value("node", "") < cfg_.node_id)))
      setRole(false, best_epoch, "fenced");
    else
      return;
  }

  if (best) {
    std::string url = cfg_.peers[best->idx];
    {
      std::lock_guard lk(mu_);
      fails_ = 0;
      last_active_us_ = nvr::nowUs();
      active_url_ = url;
    }
    if (best_epoch > epoch_) setRole(false, best_epoch, "follow");
    try {
      replicateFrom(url, best->hb.value("oplog_seq", int64_t{0}));
    } catch (const std::exception& e) {
      std::lock_guard lk(mu_);
      repl_error_ = e.what();
    }
    return;
  }

  // active 가 안 보인다. 응답한 피어가 모두 standby 면 실패로 세지 않는다 — 그쪽도 승격을 노리면 같은 epoch 로
  // 둘이 함께 오를 수 있다.
  bool may_promote;
  {
    std::lock_guard lk(mu_);
    if (any_failed) ++fails_;
    may_promote = cfg_.role != "archive" && fails_ >= cfg_.fail_threshold &&
                  nvr::nowUs() - last_active_us_ >= int64_t{cfg_.lease_ms} * 1000;
  }
  // 증인을 못 보면 자기 쪽 네트워크가 끊긴 것일 수 있으므로 승격하지 않는다(분할 뇌 방지).
  if (may_promote && witnessVisible()) promote("failover");
}

void ClusterService::replicateFrom(const std::string& url, int64_t active_seq) {
  int64_t seq = db_.lastSeq();
  const char* resync = nullptr;
  if (active_seq < seq)
    resync = "ahead";  // 내가 active 에 없는 쓰기를 가졌다
  else if (active_seq - seq > cfg_.resync_threshold)
    resync = "lag";

  if (!resync) {
    // 내 마지막 항목이 남아 있으면 active 의 같은 seq 와 epoch 를 맞춰 본다(갈라짐 확인). 스냅숏 직후처럼
    // 내 oplog 가 비었으면 확인할 것이 없다.
    auto mine = seq > 0 ? db_.oplogAfter(seq - 1, 1) : std::vector<db::OplogEntry>{};
    bool check = !mine.empty() && mine[0].seq == seq;
    int64_t after = check ? seq - 1 : seq;
    for (;;) {
      auto r = getJson(url,
                       "/api/v1/cluster/oplog?after=" + std::to_string(after) + "&limit=" + std::to_string(kOplogPage),
                       cfg_.secret, cfg_.heartbeat_ms, kBulkTimeoutMs, cfg_.ca_pem);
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
      db_.transaction([&](db::Database& d) {
        for (; i < entries.size(); ++i) d.applyReplicated(entries[i]);
      });
      seq = db_.lastSeq();
      after = seq;
      if (static_cast<int>(entries.size()) < kOplogPage) break;
    }
  }

  if (resync) {
    auto snap =
        getJson(url, "/api/v1/cluster/snapshot", cfg_.secret, cfg_.heartbeat_ms, kBulkTimeoutMs, cfg_.ca_pem);
    if (!snap) throw std::runtime_error("snapshot 을 받지 못했다: " + url);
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
}

bool ClusterService::witnessVisible() const {
  const std::string& w = cfg_.witness;
  int timeout = std::max(cfg_.heartbeat_ms, 100);
  if (startsWith(w, "tcp://")) {
    std::string hp = w.substr(6);
    auto colon = hp.rfind(':');
    if (colon == std::string::npos) return false;
    return tcpReachable(hp.substr(0, colon), hp.substr(colon + 1), timeout);
  }
  if (startsWith(w, "http://")) {
    auto [base, path] = splitUrl(w);
    auto cli = client(base, timeout, timeout, cfg_.ca_pem);
    return static_cast<bool>(cli.Get(path));  // 상태 코드와 관계없이 응답이 오면 보인다.
  }
  return false;  // 증인을 정하지 않았으면 자동 승격하지 않는다.
}

void ClusterService::promote(const char* reason) {
  setRole(true, epoch_ + 1, reason);
  std::lock_guard lk(mu_);
  fails_ = 0;
  active_url_.clear();
}

void ClusterService::setRole(bool active, int64_t epoch, const char* reason) {
  // epoch 를 먼저 저장하고 역할을 바꾼다 — 새 active 의 첫 쓰기가 옛 epoch 를 달지 않게.
  int64_t e = std::max(epoch_.load(), epoch);
  if (e != db_.epoch()) db_.setEpoch(e);
  epoch_ = e;
  bool was = active_.exchange(active);
  if (was == active) return;
  nvr::log::json({{"event", "cluster.role"},
                  {"node", cfg_.node_id},
                  {"role", active ? "active" : "standby"},
                  {"epoch", e},
                  {"reason", reason}});
  if (on_role_change) on_role_change(active);
}

bool ClusterService::switchover(std::string* error) {
  std::lock_guard work(work_mu_);
  if (!active_) {
    *error = "이 노드는 active 가 아니다";
    return false;
  }
  if (cfg_.peers.empty()) {
    *error = "넘겨줄 피어가 없다";
    return false;
  }
  int64_t e = epoch_;
  setRole(false, e, "switchover");
  std::string body = heartbeatJson().dump();
  for (const auto& url : cfg_.peers) {
    auto cli = client(url, cfg_.heartbeat_ms, kBulkTimeoutMs, cfg_.ca_pem);
    auto r = cli.Post("/api/v1/cluster/promote", httplib::Headers{{kSecretHeader, cfg_.secret}}, body,
                      "application/json");
    if (r && r->status == 200) {
      std::lock_guard lk(mu_);
      active_url_ = url;
      last_active_us_ = nvr::nowUs();
      fails_ = 0;
      return true;
    }
  }
  // 아무도 승격하지 않았다 — 같은 epoch 로 되돌아간다(그 사이 다른 노드가 더 큰 epoch 를 잡았다면 펜싱으로 다시 내려온다).
  setRole(true, e, "switchover_failed");
  *error = "승격을 받아 준 피어가 없다";
  return false;
}

std::vector<nvr::dto::ClusterNode> ClusterService::nodes() const {
  std::vector<nvr::dto::ClusterNode> out;
  out.push_back({cfg_.node_id, cfg_.self_url, cfg_.media_url, active_ ? "active" : "standby"});
  std::lock_guard lk(mu_);
  for (const auto& p : peers_) out.push_back({p.node, p.url, p.media, p.role});
  return out;
}

json ClusterService::status() const {
  int64_t seq = db_.lastSeq();
  json j = {{"node", cfg_.node_id},
            {"name", cfg_.node_name},
            {"config_role", cfg_.role},
            {"role", active_ ? "active" : "standby"},
            {"epoch", epoch_.load()},
            {"oplog_seq", seq},
            {"url", cfg_.self_url},
            {"media", cfg_.media_url},
            {"witness", cfg_.witness}};
  std::lock_guard lk(mu_);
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
                     {"media", p.media},
                     {"role", p.role},
                     {"epoch", p.epoch},
                     {"oplog_seq", p.oplog_seq},
                     {"last_ok_us", p.last_ok_us}});
  j["peers"] = std::move(peers);
  return j;
}

}  // namespace nvr::server::cluster
