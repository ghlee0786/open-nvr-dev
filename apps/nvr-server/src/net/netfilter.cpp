#include "net/netfilter.h"

#include <asio/ip/address.hpp>

#include <algorithm>
#include <charconv>
#include <set>
#include <stdexcept>

#include "auth/audit_log.h"
#include "db/repos.h"
#include "nvrcore/log.h"

namespace nvr::server::net {

using nlohmann::json;

namespace {

constexpr const char* kKey = "netfilter";

// 비교용 주소 — IPv4 는 4바이트, IPv6 는 16바이트(IPv4 대응 IPv6 는 IPv4 로 내린다).
struct Addr {
  bool v6 = false;
  std::array<uint8_t, 16> b{};
  size_t len() const { return v6 ? 16 : 4; }
};

std::optional<Addr> parseAddr(std::string_view s) {
  asio::error_code ec;
  auto a = asio::ip::make_address(std::string(s), ec);
  if (ec) return std::nullopt;
  Addr out;
  if (a.is_v6() && a.to_v6().is_v4_mapped()) a = asio::ip::make_address_v4(asio::ip::v4_mapped, a.to_v6());
  if (a.is_v4()) {
    const auto b = a.to_v4().to_bytes();
    std::copy(b.begin(), b.end(), out.b.begin());
  } else {
    out.v6 = true;
    out.b = a.to_v6().to_bytes();
  }
  return out;
}

struct Net {
  Addr addr;
  int prefix = 0;
  bool contains(const Addr& a) const {
    if (a.v6 != addr.v6) return false;
    int bits = prefix;
    for (size_t i = 0; i < a.len() && bits > 0; ++i, bits -= 8) {
      const uint8_t mask = bits >= 8 ? 0xff : static_cast<uint8_t>(0xff << (8 - bits));
      if ((a.b[i] & mask) != (addr.b[i] & mask)) return false;
    }
    return true;
  }
};

std::optional<Net> parseNet(std::string_view s) {
  const auto slash = s.find('/');
  auto a = parseAddr(s.substr(0, slash));
  if (!a) return std::nullopt;
  Net n{*a, static_cast<int>(a->len() * 8)};
  if (slash != std::string_view::npos) {
    const auto p = s.substr(slash + 1);
    int v = -1;
    if (p.empty() || std::from_chars(p.data(), p.data() + p.size(), v).ptr != p.data() + p.size()) return std::nullopt;
    // IPv4 대응 IPv6 의 접두는 IPv4 길이로 바꾼다(::ffff:10.0.0.0/104 → 10.0.0.0/8).
    if (!a->v6 && s.substr(0, slash).find(':') != std::string_view::npos) v -= 96;
    if (v < 0 || v > n.prefix) return std::nullopt;
    n.prefix = v;
  }
  // 호스트 비트를 지운다.
  int bits = n.prefix;
  for (size_t i = 0; i < n.addr.len(); ++i, bits -= 8) {
    if (bits >= 8) continue;
    n.addr.b[i] &= bits <= 0 ? 0 : static_cast<uint8_t>(0xff << (8 - bits));
  }
  return n;
}

std::string format(const Net& n) {
  std::string ip;
  if (n.addr.v6) {
    ip = asio::ip::address_v6(n.addr.b).to_string();
  } else {
    asio::ip::address_v4::bytes_type b;
    std::copy(n.addr.b.begin(), n.addr.b.begin() + 4, b.begin());
    ip = asio::ip::address_v4(b).to_string();
  }
  return ip + "/" + std::to_string(n.prefix);
}

bool judge(const std::string& mode, const std::vector<Net>& nets, std::string_view ip) {
  if (mode == "off") return true;
  const auto a = parseAddr(ip);
  if (!a) return false;
  const bool listed = std::any_of(nets.begin(), nets.end(), [&](const Net& n) { return n.contains(*a); });
  return mode == "allow" ? listed : !listed;
}

// 저장된 목록. 행이 없으면 기본(off). 행이 있는데 해석할 수 없으면 던진다 — SettingsRepo::get 은 깨진 JSON · null 을 "없음" 으로
// 돌려주므로 쓰지 않는다(없음 = off 라 열린다).
NetFilterConfig loadStored(db::Database& db) {
  const auto rows = db.query("SELECT value FROM settings WHERE key=?", {kKey});
  if (rows.empty()) return {};
  const auto& v = rows[0]["value"];
  if (!v.is_string()) throw std::invalid_argument("settings.netfilter 가 문자열이 아니다");
  const json j = json::parse(v.get<std::string>());
  // 서버는 늘 두 키를 함께 쓴다 — 빠진 값을 기본(off · 빈 목록)으로 보면 열린다.
  if (!j.is_object() || !j.contains("mode") || !j.contains("entries"))
    throw std::invalid_argument("settings.netfilter 에 mode · entries 가 없다");
  return parseNetFilter(j);
}

std::vector<Net> compile(const NetFilterConfig& c) {
  std::vector<Net> out;
  for (const auto& e : c.entries)
    if (auto n = parseNet(e.cidr)) out.push_back(*n);
  return out;
}

}  // namespace

struct NetFilter::State {
  NetFilterConfig cfg;
  std::vector<Net> nets;
  std::string load_error;  // 비지 않으면 저장 값을 읽지 못해 앞의 목록(또는 루프백만)을 쓰는 중이다
};

void to_json(json& j, const NetFilterEntry& e) { j = {{"cidr", e.cidr}, {"label", e.label}}; }

void to_json(json& j, const NetFilterConfig& c) { j = {{"mode", c.mode}, {"entries", c.entries}}; }

std::optional<std::string> normalizeCidr(std::string_view cidr) {
  auto n = parseNet(cidr);
  if (!n) return std::nullopt;
  return format(*n);
}

NetFilterConfig parseNetFilter(const json& j) {
  if (!j.is_object()) throw std::invalid_argument("netfilter 는 객체다");
  for (const auto& [k, v] : j.items())
    if (k != "mode" && k != "entries") throw std::invalid_argument("모르는 키: " + k);
  NetFilterConfig c;
  if (j.contains("mode")) {
    if (!j["mode"].is_string()) throw std::invalid_argument("mode 는 문자열이다");
    c.mode = j["mode"].get<std::string>();
  }
  if (c.mode != "off" && c.mode != "allow" && c.mode != "deny")
    throw std::invalid_argument("mode 는 off · allow · deny 다");
  if (j.contains("entries")) {
    const auto& items = j["entries"];
    if (!items.is_array()) throw std::invalid_argument("entries 는 배열이다");
    if (items.size() > kMaxEntries) throw std::invalid_argument("entries 는 " + std::to_string(kMaxEntries) + "개까지다");
    std::set<std::string> seen;
    for (const auto& item : items) {
      if (!item.is_object() || !item.contains("cidr") || !item["cidr"].is_string())
        throw std::invalid_argument("항목은 {cidr, label} 이다");
      NetFilterEntry e;
      const auto raw = item["cidr"].get<std::string>();
      auto norm = normalizeCidr(raw);
      if (!norm) throw std::invalid_argument("CIDR 가 아니다: " + raw);
      e.cidr = *norm;
      if (item.contains("label")) {
        if (!item["label"].is_string()) throw std::invalid_argument("label 은 문자열이다");
        e.label = item["label"].get<std::string>();
      }
      if (seen.insert(e.cidr).second) c.entries.push_back(std::move(e));
    }
  }
  return c;
}

bool netfilterAllows(const NetFilterConfig& c, std::string_view ip) { return judge(c.mode, compile(c), ip); }

NetFilter::NetFilter(db::Database& db) : db_(db) {
  reload();
  sub_ = db_.subscribe([this](const db::Change& ch) {
    if (ch.table != "settings") return;
    if (ch.op == "snapshot" || (ch.pk.is_object() && ch.pk.value("key", "") == kKey)) reload();
  });
}

NetFilter::~NetFilter() { db_.unsubscribe(sub_); }

void NetFilter::setAudit(auth::AuditLog* audit) { audit_ = audit; }

std::shared_ptr<const NetFilter::State> NetFilter::state() const {
  std::lock_guard lk(mu_);
  return state_;
}

void NetFilter::reload() {
  auto s = std::make_shared<State>();
  try {
    s->cfg = loadStored(db_);
  } catch (const std::exception& e) {
    // 읽지 못했다고 열지 않는다 — 마지막 목록을 쓰고, 없으면 루프백만 받는다(로컬에서 다시 넣거나 admin netfilter off).
    // 자체시험이 실패로 알린다(시동 · 매일).
    const auto last = state();
    s->cfg = last ? last->cfg : NetFilterConfig{"allow", {{"127.0.0.0/8", ""}, {"::1/128", ""}}};
    s->load_error = e.what();
    nvr::log::json({{"level", "critical"},
                    {"event", "netfilter.load_failed"},
                    {"error", e.what()},
                    {"using", last ? "last" : "loopback_only"}});
  }
  s->nets = compile(s->cfg);
  std::lock_guard lk(mu_);
  state_ = std::move(s);
}

NetFilterConfig NetFilter::config() const { return state()->cfg; }

void NetFilter::set(const NetFilterConfig& c) {
  db::SettingsRepo(db_).put(kKey, json(c));
  // 트랜잭션 안에서 불렸으면 구독 알림은 커밋 뒤에 온다 — 판정은 바로 새 설정을 쓴다.
  auto s = std::make_shared<State>();
  s->cfg = c;
  s->nets = compile(c);
  std::lock_guard lk(mu_);
  state_ = std::move(s);
}

bool NetFilter::admit(const std::string& ip, std::string_view service) {
  const auto s = state();
  if (judge(s->cfg.mode, s->nets, ip)) return true;
  if (auto* audit = audit_.load()) {
    try {
      // 묶음 열쇠는 (사용자, 대상) — 출발지마다 따로 묶이게 대상에 IP 를 넣는다.
      audit->denied("", "", ip, std::string(service) + " " + ip, "netfilter");
    } catch (const std::exception& e) {
      nvr::log::json({{"level", "error"}, {"event", "netfilter.audit_failed"}, {"error", e.what()}});
    }
  }
  return false;
}

NetFilter::SelfTestResult NetFilter::selfTest() {
  if (const auto s = state(); !s->load_error.empty()) {
    reload();
    return {false, "목록을 읽지 못했다: " + s->load_error};
  }
  try {
    NetFilterConfig stored = loadStored(db_);
    // 저장값과 실제로 쓰는 목록이 같은가. 바꾸는 중일 수 있어 한 번 더 읽어 보고, 그래도 다르면 다시 읽고 실패로 알린다.
    if (json(stored) != json(state()->cfg) && json(stored = loadStored(db_)) != json(state()->cfg)) {
      reload();
      return {false, "쓰고 있는 목록이 저장값과 다르다 — 다시 읽었다"};
    }
    // 판정 1회 — 문서용 주소(RFC 5737)를 넣은 allow 목록이 그 주소는 받고 다른 주소는 막는가.
    NetFilterConfig probe{"allow", {{"192.0.2.0/24", "selftest"}}};
    if (!netfilterAllows(probe, "192.0.2.10") || netfilterAllows(probe, "198.51.100.1"))
      return {false, "판정이 틀렸다"};
    return {true, "mode=" + stored.mode + " entries=" + std::to_string(stored.entries.size())};
  } catch (const std::exception& e) {
    return {false, e.what()};
  }
}

}  // namespace nvr::server::net
