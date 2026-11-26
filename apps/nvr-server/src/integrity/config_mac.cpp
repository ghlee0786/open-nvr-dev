#include "integrity/config_mac.h"

#include <kcrypto/kcrypto.h>
#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include <nlohmann/json.hpp>

#include "auth/audit_log.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "nvrstore/keys.h"

namespace nvr::server::integrity {

namespace fs = std::filesystem;
using nlohmann::json;
using namespace std::chrono_literals;

namespace {

constexpr const char* kRecordKey = "config_mac/v1";
constexpr std::string_view kDomain = "nvr-config-mac/1";
// 설정 파일 이름(--config 로 다른 이름을 줘도)과 상관없이 같은 대상 이름 — 파일을 옮겨도 MAC 이 그대로다.
constexpr const char* kFileTarget = "file:nvr-server.json";
constexpr auto kInterval = 1s;

std::string quoteId(const std::string& id) { return "\"" + id + "\""; }

// 행 JSON(키 정렬). TEXT 열에 UTF-8 이 아닌 바이트가 있으면 dump 가 던지므로 그 값만 {"$hex": …} 로 바꾼다
// (바꾸지 않고 대체 문자로 뭉개면 서로 다른 바이트가 같은 MAC 이 된다).
std::string canonicalRow(const json& row) {
  try {
    return row.dump();
  } catch (const json::type_error&) {
    json safe = json::object();
    for (const auto& [k, v] : row.items()) {
      if (v.is_string()) {
        try {
          (void)v.dump();
          safe[k] = v;
        } catch (const json::type_error&) {
          const auto& s = v.get_ref<const std::string&>();
          safe[k] = {{"$hex", nvr::hexEncode(std::span(reinterpret_cast<const uint8_t*>(s.data()), s.size()))}};
        }
      } else {
        safe[k] = v;
      }
    }
    return safe.dump();
  }
}

// HMAC-SHA256(key, "nvr-config-mac/1\0" || 대상 이름 || "\0" || 정규 바이트) 의 hex
std::string macHex(const std::vector<uint8_t>& key, const std::string& target, std::string_view bytes) {
  std::string m(kDomain);
  m.push_back('\0');
  m += target;
  m.push_back('\0');
  m += bytes;
  uint8_t out[32];
  if (auth::cryptoCheck("mac", kc_hmac_sha256(key.data(), key.size(), reinterpret_cast<const uint8_t*>(m.data()),
                                               m.size(), out)) != KC_OK)
    throw std::runtime_error(std::string("설정 MAC 을 계산할 수 없다(kc_hmac_sha256): ") + kc_last_error());
  return nvr::hexEncode(out);
}

}  // namespace

const std::vector<std::string>& protectedTables() {
  static const std::vector<std::string> kTables = {"users",   "roles",          "user_roles",    "settings",
                                                   "cameras", "camera_subnets", "mgmt_terminals"};
  return kTables;
}

std::vector<uint8_t> loadConfigMacKey(nvr::store::KeyStore& ks) {
  const auto k = ks.nodeKey(nvr::store::NodeKeyKind::ConfigMac);
  return std::vector<uint8_t>(k.key.data(), k.key.data() + k.key.size());
}

ConfigMacGuard::ConfigMacGuard(db::Database& db, std::vector<uint8_t> key, fs::path config_file)
    : db_(db), key_(std::move(key)), config_file_(std::move(config_file)) {
  if (key_.size() != 32) throw std::invalid_argument("config_mac 키는 32바이트여야 한다");
}

ConfigMacGuard::~ConfigMacGuard() {
  stop();
  kc_secure_zero(key_.data(), key_.size());
}

int64_t ConfigMacGuard::dataVersion() {
  // data_version 은 읽기 트랜잭션이 잡은 스냅숏 기준이어야 하므로 먼저 한 번 읽어 스냅숏을 연다.
  db_.query("SELECT COUNT(*) AS n FROM sqlite_master");
  return db_.query("PRAGMA data_version")[0]["data_version"].get<int64_t>();
}

std::optional<ConfigMacGuard::Record> ConfigMacGuard::readRecord() {
  const std::string v = db_.localGet(kRecordKey);
  if (v.empty()) return std::nullopt;
  Record r;
  const json j = json::parse(v, nullptr, false);
  // 깨진 기록은 "있지만 아무것도 맞지 않는" 기록으로 본다 — 대조가 모든 대상을 불일치로 알린다.
  if (!j.is_object()) {
    r.file = std::string();
    return r;
  }
  if (auto f = j.find("file"); f != j.end() && f->is_string()) r.file = f->get<std::string>();
  if (auto t = j.find("tables"); t != j.end() && t->is_object())
    for (const auto& [name, hex] : t->items())
      if (hex.is_string()) r.tables[name] = hex.get<std::string>();
  return r;
}

void ConfigMacGuard::writeRecord(const Record& r) {
  json j = {{"file", r.file ? json(*r.file) : json(nullptr)}, {"tables", r.tables}, {"sealed_us", nvr::nowUs()}};
  db_.localSet(kRecordKey, j.dump());
}

std::string ConfigMacGuard::tableMac(const std::string& table) {
  // 없는 테이블은 빈 테이블과 같다 — 나중 마이그레이션이 빈 보호 테이블을 더해도 불일치가 되지 않는다.
  std::string bytes;
  if (!db_.query("SELECT name FROM sqlite_master WHERE type='table' AND name=?", {table}).empty()) {
    std::vector<std::pair<int64_t, std::string>> pk;
    for (const auto& c : db_.query("PRAGMA table_info(" + quoteId(table) + ")"))
      if (auto n = c["pk"].get<int64_t>(); n > 0) pk.emplace_back(n, c["name"].get<std::string>());
    std::sort(pk.begin(), pk.end());
    std::string order;
    for (const auto& [n, name] : pk) order += (order.empty() ? "" : ",") + quoteId(name);
    if (order.empty()) order = "rowid";
    bool first = true;
    for (const auto& row : db_.query("SELECT * FROM " + quoteId(table) + " ORDER BY " + order)) {
      if (!first) bytes.push_back('\n');
      first = false;
      bytes += canonicalRow(row);
    }
  }
  return macHex(key_, "table:" + table, bytes);
}

std::optional<std::string> ConfigMacGuard::fileMac() {
  if (config_file_.empty()) return std::nullopt;
  std::ifstream in(config_file_, std::ios::binary);
  // 읽지 못하면(지워짐 · 권한) 어떤 MAC 과도 같지 않은 빈 문자열
  if (!in) return std::string();
  const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  return macHex(key_, kFileTarget, bytes);
}

ConfigMacGuard::Record ConfigMacGuard::computeAll() {
  Record r;
  r.file = fileMac();
  for (const auto& t : protectedTables()) r.tables[t] = tableMac(t);
  return r;
}

ConfigMacResult ConfigMacGuard::compare(const Record& expected, const Record& actual) {
  ConfigMacResult r;
  if (expected.file != actual.file) r.mismatched.push_back(kFileTarget);
  for (const auto& t : protectedTables()) {
    auto e = expected.tables.find(t);
    auto a = actual.tables.find(t);
    if (e == expected.tables.end() || a == actual.tables.end() || e->second != a->second)
      r.mismatched.push_back("table:" + t);
  }
  r.ok = r.mismatched.empty();
  return r;
}

bool ConfigMacGuard::inSnapshot(const std::function<void()>& fn) {
  sqlite3* h = db_.handle();
  // 남의 트랜잭션 안에서는 스냅숏을 따로 열 수 없다 — 감시 스레드가 다음 주기에 본다.
  if (!sqlite3_get_autocommit(h)) return false;
  if (sqlite3_exec(h, "BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK)
    throw std::runtime_error(std::string("설정 MAC 트랜잭션을 열 수 없다: ") + sqlite3_errmsg(h));
  try {
    fn();
    if (sqlite3_exec(h, "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK)
      throw std::runtime_error(std::string("설정 MAC 트랜잭션을 마칠 수 없다: ") + sqlite3_errmsg(h));
  } catch (...) {
    sqlite3_exec(h, "ROLLBACK", nullptr, nullptr, nullptr);
    throw;
  }
  return true;
}

ConfigMacResult ConfigMacGuard::startupCheck() {
  std::lock_guard dlk(db_.mutex());
  ConfigMacResult r;
  const bool ran = inSnapshot([&] {
    const int64_t dv = dataVersion();
    if (auto rec = readRecord()) {
      r = compare(*rec, computeAll());
    } else if (db_.query("SELECT COUNT(*) AS n FROM users")[0]["n"].get<int64_t>() == 0) {
      writeRecord(computeAll());
      r.fresh_sealed = true;
    } else {
      r.ok = false;
      r.mismatched = {"record:missing"};
    }
    std::lock_guard lk(state_mu_);
    last_dv_ = dv;
    last_changes_ = sqlite3_total_changes64(db_.handle());
    tampered_ = !r.ok;
    last_ = r;
  });
  if (!ran) throw std::logic_error("ConfigMacGuard::startupCheck 를 열린 트랜잭션 안에서 불렀다");
  return r;
}

ConfigMacResult ConfigMacGuard::verifyAll() {
  std::lock_guard dlk(db_.mutex());
  ConfigMacResult r;
  const bool ran = inSnapshot([&] {
    if (auto rec = readRecord()) {
      r = compare(*rec, computeAll());
    } else {
      r.ok = false;
      r.mismatched = {"record:missing"};
    }
  });
  if (!ran) throw std::logic_error("ConfigMacGuard::verifyAll 을 열린 트랜잭션 안에서 불렀다");
  setResult(r);
  return r;
}

void ConfigMacGuard::resealAll() {
  std::lock_guard dlk(db_.mutex());
  const bool ran = inSnapshot([&] {
    const int64_t dv = dataVersion();
    writeRecord(computeAll());
    std::lock_guard lk(state_mu_);
    last_dv_ = dv;
    last_changes_ = sqlite3_total_changes64(db_.handle());
    tampered_ = false;
    last_ = ConfigMacResult{};
  });
  if (!ran) throw std::logic_error("ConfigMacGuard::resealAll 을 열린 트랜잭션 안에서 불렀다");
}

void ConfigMacGuard::start(std::function<void(const ConfigMacResult&)> on_tamper) {
  if (worker_.joinable()) return;
  on_tamper_ = std::move(on_tamper);
  {
    std::lock_guard lk(run_mu_);
    stop_ = false;
    wake_ = false;
  }
  sub_ = db_.subscribe([this](const db::Change& ch) { onChange(ch); });
  worker_ = std::thread([this] {
    for (;;) {
      {
        std::unique_lock lk(run_mu_);
        run_cv_.wait_for(lk, kInterval, [&] { return stop_ || wake_; });
        if (stop_) return;
        wake_ = false;
      }
      try {
        tick();
      } catch (const std::exception& e) {
        // 외부 커밋과 겹친 쓰기(SQLITE_BUSY_SNAPSHOT) 등 — 상태를 바꾸지 않았으니 다음 주기에 다시 본다.
        nvr::log::json({{"level", "warn"}, {"event", "integrity.config_mac_tick_failed"}, {"error", e.what()}});
      }
    }
  });
}

void ConfigMacGuard::stop() {
  if (!worker_.joinable()) return;
  db_.unsubscribe(sub_);
  {
    std::lock_guard lk(run_mu_);
    stop_ = true;
  }
  run_cv_.notify_all();
  worker_.join();
  // 마지막 주기 뒤의 자기 쓰기를 기록에 남긴다 — 다음 시동의 startupCheck 가 거짓으로 실패하지 않게.
  try {
    tick();
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "warn"}, {"event", "integrity.config_mac_tick_failed"}, {"error", e.what()}});
  }
}

ConfigMacResult ConfigMacGuard::lastResult() const {
  std::lock_guard lk(state_mu_);
  return last_;
}

void ConfigMacGuard::setResult(const ConfigMacResult& r) {
  std::lock_guard lk(state_mu_);
  last_ = r;
}

void ConfigMacGuard::tick() {
  std::optional<ConfigMacResult> tamper;
  {
    std::lock_guard dlk(db_.mutex());
    inSnapshot([&] {
      const int64_t dv = dataVersion();
      std::lock_guard lk(state_mu_);
      if (tampered_) return;
      const bool external = dv != last_dv_;
      const auto rec = readRecord();
      if (!external && sqlite3_total_changes64(db_.handle()) == last_changes_) {
        // DB 는 그대로 — 파일만 본다.
        if (rec && fileMac() != rec->file) tamper = ConfigMacResult{false, false, {kFileTarget}};
      } else if (!rec) {
        tamper = ConfigMacResult{false, false, {"record:missing"}};
      } else {
        Record actual = computeAll();
        auto r = compare(*rec, actual);
        if (external || actual.file != rec->file) {
          // 다른 연결의 커밋이 있었다(또는 파일이 바뀌었다) — 자기 쓰기로 흡수하지 않고 기록과 대조만 한다.
          if (!r.ok) tamper = r;
        } else if (!r.ok) {
          writeRecord(actual);
        }
      }
      if (tamper) {
        tampered_ = true;
        last_ = *tamper;
      } else {
        last_dv_ = dv;
        last_changes_ = sqlite3_total_changes64(db_.handle());
        last_ = ConfigMacResult{};
      }
    });
  }
  if (tamper && on_tamper_) on_tamper_(*tamper);
}

void ConfigMacGuard::onChange(const db::Change& ch) {
  const auto& tables = protectedTables();
  if (std::find(tables.begin(), tables.end(), ch.table) == tables.end()) return;
  // 쓰기를 마친 스레드에서 곧바로 기록을 맞춘다 — REST 응답(또는 시동 때의 admin 생성)보다 기록이 늦지 않게 해서
  // 그 직후에 프로세스가 강제로 끝나도 다음 시동이 거짓으로 실패하지 않는다.
  bool deferred = false;
  try {
    std::lock_guard dlk(db_.mutex());
    const bool ran = inSnapshot([&] {
      const int64_t dv = dataVersion();
      std::lock_guard lk(state_mu_);
      if (tampered_) return;
      auto rec = readRecord();
      // 다른 연결의 커밋이 끼었으면 대조는 감시 스레드에 맡긴다.
      if (dv != last_dv_ || !rec) {
        deferred = true;
        return;
      }
      const std::string m = tableMac(ch.table);
      if (rec->tables[ch.table] != m) {
        rec->tables[ch.table] = m;
        writeRecord(*rec);
      }
    });
    deferred = deferred || !ran;
  } catch (const std::exception&) {
    deferred = true;
  }
  if (deferred) {
    std::lock_guard lk(run_mu_);
    wake_ = true;
    run_cv_.notify_all();
  }
}

}  // namespace nvr::server::integrity
