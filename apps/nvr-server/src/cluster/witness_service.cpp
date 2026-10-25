#include "cluster/witness_service.h"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <string_view>

#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"

namespace nvr::server::cluster {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

constexpr const char* kSecretHeader = "X-NVR-Cluster-Secret";
constexpr int kHoldsMaxLimit = 10000;

// lease 는 id=1 한 줄. expires_us 는 증인 단조 시계 기준이라 다시 띄우면 뜻이 없다(정보용 — 생성자 주석).
constexpr const char* kSchema = R"SQL(
CREATE TABLE IF NOT EXISTS lease (id INTEGER PRIMARY KEY CHECK (id = 1), holder TEXT NOT NULL DEFAULT '',
  epoch INTEGER NOT NULL DEFAULT 0, expires_us INTEGER NOT NULL DEFAULT 0, updated_us INTEGER NOT NULL DEFAULT 0);
INSERT OR IGNORE INTO lease (id) VALUES (1);
CREATE TABLE IF NOT EXISTS epoch_history (epoch INTEGER PRIMARY KEY, node_id TEXT NOT NULL, start_seq INTEGER NOT NULL,
  started_us INTEGER NOT NULL, reason TEXT NOT NULL, prev_node TEXT NOT NULL DEFAULT '');
CREATE TABLE IF NOT EXISTS holds (seq INTEGER NOT NULL, epoch INTEGER NOT NULL, node_id TEXT NOT NULL, blob BLOB NOT NULL,
  created_us INTEGER NOT NULL, PRIMARY KEY (epoch, seq));
CREATE INDEX IF NOT EXISTS holds_seq ON holds(seq);
)SQL";

constexpr std::string_view kReasons[] = {"bootstrap", "failover", "switchover", "failback", "reacquire", "force"};

// 길이가 같으면 끝까지 비교한다(비밀 값을 시간 차로 알아내지 못하게).
bool sameSecret(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  unsigned char diff = 0;
  for (size_t i = 0; i < a.size(); ++i) diff |= static_cast<unsigned char>(a[i] ^ b[i]);
  return diff == 0;
}

std::string utf8(const std::filesystem::path& p) {
  auto u = p.u8string();
  return {reinterpret_cast<const char*>(u.data()), u.size()};
}

[[noreturn]] void fail(sqlite3* db, const char* what) {
  throw std::runtime_error(std::string("witness.db ") + what + ": " + (db ? sqlite3_errmsg(db) : "열 수 없음"));
}

void execSql(sqlite3* db, const char* sql) {
  if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK) fail(db, "exec");
}

// audit_log.cpp 의 Stmt 와 같은 모양(이 파일이 쓰는 것만). 공유하는 내부 헤더가 없어 따로 둔다.
class Stmt {
 public:
  Stmt(sqlite3* db, const char* sql) : db_(db) {
    if (sqlite3_prepare_v2(db, sql, -1, &s_, nullptr) != SQLITE_OK) fail(db, "prepare");
  }
  ~Stmt() { sqlite3_finalize(s_); }
  Stmt(const Stmt&) = delete;
  Stmt& operator=(const Stmt&) = delete;

  Stmt& bind(int i, int64_t v) {
    sqlite3_bind_int64(s_, i, v);
    return *this;
  }
  Stmt& bind(int i, const std::string& v) {
    sqlite3_bind_text(s_, i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
    return *this;
  }
  Stmt& bind(int i, const std::vector<uint8_t>& v) {
    sqlite3_bind_blob(s_, i, v.data(), static_cast<int>(v.size()), SQLITE_TRANSIENT);
    return *this;
  }
  bool step() {
    const int rc = sqlite3_step(s_);
    if (rc == SQLITE_ROW) return true;
    if (rc == SQLITE_DONE) return false;
    fail(db_, "step");
  }
  void run() { step(); }
  int64_t i64(int c) { return sqlite3_column_int64(s_, c); }
  std::string text(int c) {
    const auto* p = sqlite3_column_text(s_, c);
    return p ? std::string(reinterpret_cast<const char*>(p), static_cast<size_t>(sqlite3_column_bytes(s_, c))) : "";
  }
  std::vector<uint8_t> blob(int c) {
    const auto* p = static_cast<const uint8_t*>(sqlite3_column_blob(s_, c));
    return p ? std::vector<uint8_t>(p, p + sqlite3_column_bytes(s_, c)) : std::vector<uint8_t>{};
  }

 private:
  sqlite3* db_;
  sqlite3_stmt* s_ = nullptr;
};

// BEGIN IMMEDIATE … COMMIT. synchronous=FULL 이라 COMMIT 이 돌아오면 WAL 이 디스크에 있다.
template <class F>
void transaction(sqlite3* db, F&& f) {
  execSql(db, "BEGIN IMMEDIATE");
  try {
    f();
    execSql(db, "COMMIT");
  } catch (...) {
    sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
    throw;
  }
}

struct BadRequest : std::runtime_error {
  using std::runtime_error::runtime_error;
};

}  // namespace

WitnessService::WitnessService(api::ApiServer& api, WitnessConfig cfg) : cfg_(std::move(cfg)), api_(api) {
  if (cfg_.db_path.has_parent_path()) std::filesystem::create_directories(cfg_.db_path.parent_path());
  if (sqlite3_open_v2(utf8(cfg_.db_path).c_str(), &db_,
                      SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
    std::string why = db_ ? sqlite3_errmsg(db_) : "열 수 없음";
    sqlite3_close(db_);
    throw std::runtime_error("witness.db 열기: " + why);
  }
  try {
    sqlite3_busy_timeout(db_, 5000);
    execSql(db_, "PRAGMA journal_mode=WAL");
    execSql(db_, "PRAGMA synchronous=FULL");
    execSql(db_, kSchema);
    Stmt s(db_, "SELECT holder, epoch FROM lease WHERE id = 1");
    if (s.step()) {
      holder_ = s.text(0);
      epoch_ = s.i64(1);
    }
  } catch (...) {
    sqlite3_close(db_);
    throw;
  }
  // 꺼져 있던 동안의 시간을 잴 수 없다 — 옛 holder 가 계속 갱신하던 중일 수 있으므로 약속 하나만큼 다시 지킨다.
  if (!holder_.empty()) deadline_us_ = nvr::monotonicUs() + int64_t{cfg_.lease_ms + cfg_.grace_ms} * 1000;
  registerRoutes();
}

WitnessService::~WitnessService() { sqlite3_close(db_); }

json WitnessService::leaseJson(bool granted) const {
  int64_t remaining = holder_.empty() ? 0 : std::max<int64_t>(0, (deadline_us_ - nvr::monotonicUs()) / 1000);
  return {{"granted", granted},
          {"holder", holder_},
          {"epoch", epoch_},
          {"lease_ms", cfg_.lease_ms},
          {"remaining_ms", remaining}};
}

void WitnessService::commitLease(const std::string& holder, int64_t epoch, const std::string& history_reason,
                                 const std::string& prev_node, int64_t start_seq) {
  int64_t deadline = holder.empty() ? 0 : nvr::monotonicUs() + int64_t{cfg_.lease_ms + cfg_.grace_ms} * 1000;
  int64_t now = nvr::nowUs();
  transaction(db_, [&] {
    Stmt(db_, "UPDATE lease SET holder = ?, epoch = ?, expires_us = ?, updated_us = ? WHERE id = 1")
        .bind(1, holder)
        .bind(2, epoch)
        .bind(3, deadline)
        .bind(4, now)
        .run();
    if (!history_reason.empty())
      Stmt(db_,
           "INSERT INTO epoch_history (epoch, node_id, start_seq, started_us, reason, prev_node) VALUES (?,?,?,?,?,?)")
          .bind(1, epoch)
          .bind(2, holder)
          .bind(3, start_seq)
          .bind(4, now)
          .bind(5, history_reason)
          .bind(6, prev_node)
          .run();
  });
  // 디스크에 남은 뒤에만 메모리 상태를 바꾼다 — COMMIT 이 실패하면 옛 기록 그대로 거절한다.
  holder_ = holder;
  epoch_ = epoch;
  deadline_us_ = deadline;
}

json WitnessService::lease(const json& body) {
  if (!body.is_object()) throw BadRequest("본문은 JSON 객체다");
  std::string op = body.value("op", std::string{});
  std::string node = body.value("node", std::string{});
  int64_t seen = body.value("epoch_seen", int64_t{-1});
  std::string reason = body.value("reason", std::string{});
  if (node.empty()) throw BadRequest("node 가 없다");
  if (!reason.empty() && std::find(std::begin(kReasons), std::end(kReasons), reason) == std::end(kReasons))
    throw BadRequest("reason 이 틀렸다: " + reason);

  std::lock_guard lk(mu_);
  const bool valid = !holder_.empty() && nvr::monotonicUs() < deadline_us_;
  const bool mine = holder_ == node && seen == epoch_;
  if (op == "status") return leaseJson(holder_ == node && valid);
  if (op == "renew") {
    if (!mine) return leaseJson(false);
    // 갱신은 epoch 이 그대로라 이력을 남기지 않는다. 그래도 약속(만료 시각)을 디스크에 적은 뒤 답한다.
    commitLease(holder_, epoch_, {}, {}, 0);
    return leaseJson(true);
  }
  if (op == "release") {
    if (!mine) return leaseJson(false);
    commitLease({}, epoch_, {}, {}, 0);
    return leaseJson(true);
  }
  int64_t start_seq = body.value("start_seq", body.value("oplog_seq", int64_t{0}));
  if (op == "acquire") {
    // epoch_seen 이 증인보다 작으면 그 노드는 더 새 epoch 를 모른다 — 먼저 따라잡게 거절한다. 크면(증인을 새로
    // 깔았다) 그 값 위에서 올려 epoch 이 뒤로 가지 않게 한다.
    if (valid || seen < epoch_) return leaseJson(false);
    if (reason.empty()) reason = epoch_ == 0 ? "bootstrap" : holder_ == node ? "reacquire" : "failover";
    std::string prev = holder_;
    commitLease(node, std::max(epoch_, seen) + 1, reason, prev, start_seq);
    nvr::log::json({{"event", "witness.acquire"}, {"node", node}, {"epoch", epoch_}, {"reason", reason}});
    return leaseJson(true);
  }
  if (op == "transfer") {
    std::string to = body.value("to", std::string{});
    if (to.empty() || to == node) throw BadRequest("transfer 대상(to)이 없거나 자기 자신이다");
    if (!mine) return leaseJson(false);
    commitLease(to, epoch_ + 1, reason.empty() ? "switchover" : reason, node, start_seq);
    nvr::log::json({{"event", "witness.transfer"}, {"from", node}, {"to", to}, {"epoch", epoch_}});
    return leaseJson(true);
  }
  throw BadRequest("op 가 틀렸다: " + op);
}

void WitnessService::registerRoutes() {
  // 비밀을 정하지 않은 증인은 노드 사이 요청을 아무것도 받지 않는다.
  auto authorized = [this](const Request& req, Response& res) {
    if (!cfg_.secret.empty() && sameSecret(req.get_header_value(kSecretHeader), cfg_.secret)) return true;
    api::sendError(res, 401, "unauthorized", "클러스터 비밀(X-NVR-Cluster-Secret)이 맞지 않다");
    return false;
  };
  api_.publicRoute("POST", "/api/v1/witness/lease", [this, authorized](const Request& req, Response& res) {
    if (!authorized(req, res)) return;
    try {
      api::sendJson(res, 200, lease(json::parse(req.body)));
    } catch (const BadRequest& e) {
      api::sendError(res, 400, "bad_request", e.what());
    } catch (const json::exception& e) {
      api::sendError(res, 400, "bad_request", e.what());
    }
  });
  // 보관함: 현재 holder 가 자기 epoch 로 맡길 때만 받는다. 이미 밀려난 옛 Active 의 늦은 항목을 받아 "맡겼다" 고
  // 답하면 새 Active 가 그 항목을 가져가지 못한 채 성공으로 끝날 수 있다(R7.4 RPO 0).
  api_.publicRoute("POST", "/api/v1/witness/hold", [this, authorized](const Request& req, Response& res) {
    if (!authorized(req, res)) return;
    json body = json::parse(req.body, nullptr, false);
    if (!body.is_object() || !body.contains("seq") || !body.contains("epoch") || !body.contains("blob"))
      return api::sendError(res, 400, "bad_request", "본문은 {node, epoch, seq, blob(base64)} 이다");
    std::string node, b64;
    int64_t epoch = 0, seq = 0;
    try {
      node = body.value("node", std::string{});
      epoch = body.at("epoch").get<int64_t>();
      seq = body.at("seq").get<int64_t>();
      b64 = body.at("blob").get<std::string>();
    } catch (const json::exception& e) {
      return api::sendError(res, 400, "bad_request", e.what());
    }
    auto blob = nvr::base64Decode(b64);
    if (!blob || blob->empty()) return api::sendError(res, 400, "bad_request", "blob 은 비지 않은 base64 다");
    std::lock_guard lk(mu_);
    if (node != holder_ || epoch != epoch_)
      return api::sendJson(res, 200, {{"stored", false}, {"holder", holder_}, {"epoch", epoch_}});
    transaction(db_, [&] {
      Stmt(db_, "INSERT OR REPLACE INTO holds (seq, epoch, node_id, blob, created_us) VALUES (?,?,?,?,?)")
          .bind(1, seq)
          .bind(2, epoch)
          .bind(3, node)
          .bind(4, *blob)
          .bind(5, nvr::nowUs())
          .run();
    });
    api::sendJson(res, 200, {{"stored", true}, {"holder", holder_}, {"epoch", epoch_}});
  });
  api_.publicRoute("GET", "/api/v1/witness/holds", [this, authorized](const Request& req, Response& res) {
    if (!authorized(req, res)) return;
    int64_t after = 0;
    int limit = 1000;
    try {
      if (req.has_param("after")) after = std::stoll(req.get_param_value("after"));
      if (req.has_param("limit")) limit = std::stoi(req.get_param_value("limit"));
    } catch (const std::exception&) {
      return api::sendError(res, 400, "bad_request", "after · limit 은 정수다");
    }
    limit = std::clamp(limit, 1, kHoldsMaxLimit);
    json out = json::array();
    {
      std::lock_guard lk(mu_);
      Stmt s(db_, "SELECT seq, epoch, node_id, blob, created_us FROM holds WHERE seq > ? ORDER BY seq, epoch LIMIT ?");
      s.bind(1, after).bind(2, int64_t{limit});
      while (s.step())
        out.push_back({{"seq", s.i64(0)},
                       {"epoch", s.i64(1)},
                       {"node", s.text(2)},
                       {"blob", nvr::base64Encode(s.blob(3))},
                       {"created_us", s.i64(4)}});
    }
    api::sendJson(res, 200, {{"holds", std::move(out)}});
  });
}

// ---- WitnessClient ----

WitnessClient::WitnessClient(std::string base_url, std::string secret, int timeout_ms, std::string ca_pem)
    : base_(std::move(base_url)), secret_(std::move(secret)), ca_pem_(std::move(ca_pem)), timeout_ms_(timeout_ms) {}

namespace {

struct Raw {
  int status = 0;  // 0 = 닿지 않았다
  json body;
};

Raw request(const std::string& base, const std::string& secret, int timeout_ms, const std::string& ca_pem,
            const char* method, const std::string& path, const std::string& body = {}) {
  httplib::Client cli(base);
  if (!ca_pem.empty()) cli.load_ca_cert_store(ca_pem.data(), ca_pem.size());
  cli.set_connection_timeout(std::chrono::milliseconds(timeout_ms));
  cli.set_read_timeout(std::chrono::milliseconds(timeout_ms));
  cli.set_write_timeout(std::chrono::milliseconds(timeout_ms));
  httplib::Headers h{{kSecretHeader, secret}};
  auto r = std::string_view(method) == "GET" ? cli.Get(path, h) : cli.Post(path, h, body, "application/json");
  Raw out;
  if (!r) return out;
  out.status = r->status;
  out.body = json::parse(r->body, nullptr, false);
  if (!out.body.is_object()) out.body = json::object();
  return out;
}

}  // namespace

WitnessLease WitnessClient::lease(const json& body) {
  auto r = request(base_, secret_, timeout_ms_, ca_pem_, "POST", "/api/v1/witness/lease", body.dump());
  WitnessLease out;
  out.reachable = r.status != 0;
  out.status = r.status;
  if (r.status != 200) return out;
  out.granted = r.body.value("granted", false);
  out.holder = r.body.value("holder", std::string{});
  out.epoch = r.body.value("epoch", int64_t{0});
  out.lease_ms = r.body.value("lease_ms", 0);
  out.remaining_ms = r.body.value("remaining_ms", 0);
  return out;
}

WitnessLease WitnessClient::acquire(const std::string& node, int64_t epoch_seen, int priority, int64_t oplog_seq,
                                    const std::string& reason) {
  json body = {{"op", "acquire"}, {"node", node}, {"epoch_seen", epoch_seen}, {"priority", priority},
               {"oplog_seq", oplog_seq}};
  if (!reason.empty()) body["reason"] = reason;
  return lease(body);
}

WitnessLease WitnessClient::renew(const std::string& node, int64_t epoch) {
  return lease({{"op", "renew"}, {"node", node}, {"epoch_seen", epoch}});
}

WitnessLease WitnessClient::transfer(const std::string& node, int64_t epoch, const std::string& to, int64_t start_seq,
                                     const std::string& reason) {
  return lease({{"op", "transfer"}, {"node", node}, {"epoch_seen", epoch}, {"to", to}, {"start_seq", start_seq},
                {"reason", reason}});
}

WitnessLease WitnessClient::release(const std::string& node, int64_t epoch) {
  return lease({{"op", "release"}, {"node", node}, {"epoch_seen", epoch}});
}

WitnessHoldReply WitnessClient::hold(const std::string& node, int64_t epoch, int64_t seq,
                                     const std::vector<uint8_t>& blob) {
  json body = {{"node", node}, {"epoch", epoch}, {"seq", seq}, {"blob", nvr::base64Encode(blob)}};
  auto r = request(base_, secret_, timeout_ms_, ca_pem_, "POST", "/api/v1/witness/hold", body.dump());
  WitnessHoldReply out;
  out.reachable = r.status != 0;
  out.status = r.status;
  if (r.status != 200) return out;
  out.stored = r.body.value("stored", false);
  out.holder = r.body.value("holder", std::string{});
  out.epoch = r.body.value("epoch", int64_t{0});
  return out;
}

WitnessHolds WitnessClient::holds(int64_t after_seq, int limit) {
  auto r = request(base_, secret_, timeout_ms_, ca_pem_, "GET",
                   "/api/v1/witness/holds?after=" + std::to_string(after_seq) + "&limit=" + std::to_string(limit));
  WitnessHolds out;
  out.reachable = r.status != 0;
  out.status = r.status;
  if (r.status != 200 || !r.body.contains("holds") || !r.body["holds"].is_array()) return out;
  for (const auto& h : r.body["holds"]) {
    WitnessHold w;
    w.seq = h.value("seq", int64_t{0});
    w.epoch = h.value("epoch", int64_t{0});
    w.node = h.value("node", std::string{});
    w.blob = nvr::base64Decode(h.value("blob", std::string{})).value_or(std::vector<uint8_t>{});
    w.created_us = h.value("created_us", int64_t{0});
    out.holds.push_back(std::move(w));
  }
  return out;
}

}  // namespace nvr::server::cluster
