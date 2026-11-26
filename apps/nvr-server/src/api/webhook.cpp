#include "api/webhook.h"

#include <asio/io_context.hpp>
#include <asio/ip/address.hpp>
#include <asio/ip/tcp.hpp>
#include <httplib.h>
#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <chrono>
#include <set>
#include <stdexcept>

#include "db/repos.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"

namespace nvr::server::api {

using nlohmann::json;

namespace {

constexpr const char* kAllowKey = "webhook_allow";

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool isIp(const std::string& s) {
  asio::error_code ec;
  asio::ip::make_address(s, ec);
  return !ec;
}

struct Target {
  std::string host;  // 소문자, IPv6 는 [] 없이
  int port = 443;
  std::string path;  // 경로 + 질의(없으면 "/")
};

// https://host[:port][/path?query] 만. 사용자 정보(@)는 받지 않는다.
std::optional<Target> parseHttps(const std::string& url) {
  const std::string scheme = "https://";
  if (url.size() <= scheme.size() || lower(url.substr(0, scheme.size())) != scheme) return std::nullopt;
  const std::string rest = url.substr(scheme.size());
  const size_t slash = rest.find_first_of("/?#");
  std::string auth = rest.substr(0, slash);
  Target t;
  t.path = slash == std::string::npos ? "/" : rest.substr(slash);
  if (t.path[0] == '?') t.path = "/" + t.path;
  if (const size_t hash = t.path.find('#'); hash != std::string::npos) t.path.resize(hash);
  if (t.path.empty()) t.path = "/";
  if (auth.empty() || auth.find('@') != std::string::npos) return std::nullopt;
  std::string port;
  if (auth[0] == '[') {
    const size_t close = auth.find(']');
    if (close == std::string::npos) return std::nullopt;
    t.host = auth.substr(1, close - 1);
    if (close + 1 < auth.size()) {
      if (auth[close + 1] != ':') return std::nullopt;
      port = auth.substr(close + 2);
    }
  } else {
    const size_t colon = auth.find(':');
    t.host = auth.substr(0, colon);
    if (colon != std::string::npos) port = auth.substr(colon + 1);
  }
  if (t.host.empty()) return std::nullopt;
  if (!port.empty()) {
    if (port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos) return std::nullopt;
    t.port = std::stoi(port);
    if (t.port < 1 || t.port > 65535) return std::nullopt;
  }
  t.host = lower(t.host);
  return t;
}

bool inV4(const asio::ip::address_v4& a, const char* net, int bits) {
  const uint32_t n = asio::ip::make_address_v4(net).to_uint();
  const uint32_t mask = bits == 0 ? 0 : ~uint32_t{0} << (32 - bits);
  return (a.to_uint() & mask) == (n & mask);
}

}  // namespace

std::vector<std::string> loadWebhookAllow(db::Database& db) {
  std::vector<std::string> out;
  const auto j = db::SettingsRepo(db).get(kAllowKey);
  if (j && j->is_object())
    for (const auto& h : j->value("hosts", json::array()))
      if (h.is_string()) out.push_back(h.get<std::string>());
  return out;
}

void saveWebhookAllow(db::Database& db, const std::vector<std::string>& hosts) {
  db::SettingsRepo(db).put(kAllowKey, json{{"hosts", hosts}});
}

std::vector<std::string> parseWebhookAllow(const json& j) {
  if (!j.is_object()) throw std::invalid_argument("본문은 {hosts:[…]} 객체다");
  const json hosts = j.value("hosts", json::array());
  if (!hosts.is_array() || hosts.size() > 64) throw std::invalid_argument("hosts 는 64개까지의 배열이다");
  std::vector<std::string> out;
  std::set<std::string> seen;
  for (const auto& h : hosts) {
    if (!h.is_string()) throw std::invalid_argument("hosts[] 는 글자다");
    std::string s = lower(h.get<std::string>());
    if (s.size() > 2 && s.front() == '[' && s.back() == ']') s = s.substr(1, s.size() - 2);
    const bool name = !s.empty() && s.size() <= 253 && s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-") ==
                                                           std::string::npos && s.front() != '.' && s.front() != '-';
    if (!name && !isIp(s)) throw std::invalid_argument("호스트 이름 또는 IP 가 아니다: " + h.get<std::string>());
    if (seen.insert(s).second) out.push_back(s);
  }
  return out;
}

std::optional<std::string> webhookAddressReason(const std::string& ip) {
  asio::error_code ec;
  auto a = asio::ip::make_address(ip, ec);
  if (ec) return "주소가 아니다";
  if (a.is_v6() && a.to_v6().is_v4_mapped()) a = asio::ip::make_address_v4(asio::ip::v4_mapped, a.to_v6());
  if (a.is_unspecified()) return "미지정 주소다";
  if (a.is_loopback()) return "루프백 주소다";
  if (a.is_multicast()) return "멀티캐스트 주소다";
  if (a.is_v4()) {
    const auto v = a.to_v4();
    if (inV4(v, "169.254.0.0", 16)) return "링크 로컬 주소다(클라우드 메타데이터 169.254.169.254 포함)";
    if (inV4(v, "100.100.100.200", 32) || inV4(v, "168.63.129.16", 32)) return "클라우드 메타데이터 주소다";
    if (inV4(v, "0.0.0.0", 8)) return "현재 망 주소다";
    if (inV4(v, "10.0.0.0", 8) || inV4(v, "172.16.0.0", 12) || inV4(v, "192.168.0.0", 16)) return "사설 주소다";
    if (inV4(v, "100.64.0.0", 10)) return "CGNAT 공유 주소다";
    if (inV4(v, "198.18.0.0", 15)) return "벤치마크 망 주소다";
    if (inV4(v, "240.0.0.0", 4)) return "예약 주소다(브로드캐스트 포함)";
  } else {
    const auto b = a.to_v6().to_bytes();
    if (a.to_v6().is_link_local()) return "링크 로컬 주소다";
    if ((b[0] & 0xfe) == 0xfc) return "사설 주소다(ULA, 메타데이터 fd00:ec2::254 포함)";
    if (b[0] == 0xfe && (b[1] & 0xc0) == 0xc0) return "사이트 로컬 주소다";
    if (a.to_v6().is_v4_compatible()) return "IPv4 호환 주소다";
  }
  return std::nullopt;
}

std::string webhookTokenAad(const std::string& rule_id) { return "nvr-webhook/1/" + rule_id; }

WebhookSender::WebhookSender(db::Database& db, ISecretBox* secrets, auth::AuditLog* audit, Options opts)
    : db_(db), secrets_(secrets), audit_(audit), opts_(std::move(opts)) {
  if (!opts_.check_address) opts_.check_address = webhookAddressReason;
  worker_ = std::thread([this] { run(); });
}

WebhookSender::~WebhookSender() { stop(); }

void WebhookSender::stop() {
  {
    std::lock_guard lk(mu_);
    stop_ = true;
    q_.clear();
  }
  cv_.notify_all();
  idle_cv_.notify_all();
  if (worker_.joinable() && worker_.get_id() != std::this_thread::get_id()) worker_.join();
}

bool WebhookSender::push(WebhookJob job) {
  uint64_t log_dropped = 0;
  {
    std::lock_guard lk(mu_);
    if (stop_) return false;
    if (q_.size() >= opts_.cap) {
      q_.pop_front();
      const uint64_t n = ++dropped_;
      if (n % 100 == 1) log_dropped = n;
    }
    q_.push_back(std::move(job));
  }
  cv_.notify_one();
  if (log_dropped)
    nvr::log::json({{"level", "warn"}, {"event", "event_rule.webhook_queue_full"}, {"dropped", log_dropped}, {"cap", opts_.cap}});
  return true;
}

void WebhookSender::waitIdle() {
  std::unique_lock lk(mu_);
  idle_cv_.wait(lk, [this] { return stop_ || (q_.empty() && !busy_); });
}

WebhookOutcome WebhookSender::attempt(const WebhookJob& job, const std::string& token) {
  WebhookOutcome out;
  const auto t = parseHttps(job.url);
  if (!t) {
    out.reason = "not_https";
    return out;
  }
  const auto allow = loadWebhookAllow(db_);
  if (std::find(allow.begin(), allow.end(), t->host) == allow.end()) {
    out.reason = "not_allowed";
    return out;
  }
  if (job.body.size() > opts_.max_body) {
    out.reason = "too_large";
    return out;
  }
  // 이름이면 여기서 한 번 풀어 모든 주소를 보고, 연결은 고른 주소로만(httplib 이 다시 풀지 않게 — DNS 재바인딩)
  std::string pinned;
  if (isIp(t->host)) {
    if (opts_.check_address(t->host)) {
      out.reason = "address_rejected";
      return out;
    }
  } else {
    asio::io_context io;
    asio::ip::tcp::resolver r(io);
    asio::error_code ec;
    auto res = r.resolve(t->host, "", ec);
    if (ec || res.empty()) {
      out.reason = "resolve_failed";
      return out;
    }
    for (const auto& e : res) {
      const std::string ip = e.endpoint().address().to_string();
      if (opts_.check_address(ip)) {
        out.reason = "address_rejected";
        return out;
      }
      if (pinned.empty() || (e.endpoint().address().is_v4() && pinned.find(':') != std::string::npos)) pinned = ip;
    }
  }
  httplib::SSLClient cli(t->host, t->port);
  if (!opts_.ca_pem.empty()) cli.load_ca_cert_store(opts_.ca_pem.data(), opts_.ca_pem.size());
  cli.enable_server_certificate_verification(true);
  if (!pinned.empty()) cli.set_hostname_addr_map({{t->host, pinned}});
  cli.set_follow_location(false);
  cli.set_connection_timeout(std::chrono::milliseconds(opts_.connect_ms));
  cli.set_read_timeout(std::chrono::milliseconds(opts_.read_ms));
  cli.set_write_timeout(std::chrono::milliseconds(opts_.read_ms));
  cli.set_max_timeout(std::chrono::milliseconds(opts_.connect_ms + 2 * opts_.read_ms));
  cli.set_payload_max_length(opts_.max_reply);
  httplib::Headers headers;
  if (!token.empty()) headers.emplace("Authorization", "Bearer " + token);
  out.attempts = 1;
  auto r = cli.Post(t->path, headers, job.body, "application/json");
  if (!r) {
    switch (r.error()) {
      case httplib::Error::Timeout:
      case httplib::Error::ConnectionTimeout: out.reason = "timeout"; break;
      case httplib::Error::Connection: out.reason = "unreachable"; break;
      case httplib::Error::SSLConnection:
      case httplib::Error::SSLLoadingCerts:
      case httplib::Error::SSLServerVerification:
      case httplib::Error::SSLServerHostnameVerification: out.reason = "tls"; break;
      case httplib::Error::ExceedMaxPayloadSize: out.reason = "reply_too_large"; break;
      default: out.reason = "no_reply"; break;
    }
    return out;
  }
  out.status = r->status;
  if (r->status >= 300 && r->status < 400) out.reason = "redirect";
  else if (r->status < 200 || r->status >= 300) out.reason = "status";
  else out.ok = true;
  return out;
}

WebhookOutcome WebhookSender::deliver(const WebhookJob& job) {
  std::string token;
  if (!job.token_enc.empty()) {
    const auto enc = nvr::base64Decode(job.token_enc);
    std::optional<std::vector<uint8_t>> plain;
    if (enc && secrets_) plain = secrets_->open(webhookTokenAad(job.rule_id), *enc);
    if (!plain) {
      WebhookOutcome out;
      out.reason = "secret_unavailable";  // 다른 클러스터의 CK 로 봉인된 값(설정 복원 등) — 토큰 없이 보내지 않는다
      return out;
    }
    token.assign(plain->begin(), plain->end());
    kc_secure_zero(plain->data(), plain->size());
  }
  WebhookOutcome out;
  int sent = 0;
  for (int n = 0;; ++n) {
    out = attempt(job, token);
    sent += out.attempts;
    // 다시 해서 나아질 수 있는 것만 재시도(연결 · 시간 · TLS · 5xx · 429)
    const bool transient = out.reason == "timeout" || out.reason == "unreachable" || out.reason == "no_reply" ||
                           out.reason == "resolve_failed" || (out.reason == "status" && (out.status >= 500 || out.status == 429));
    if (out.ok || !transient || n >= job.retries) break;
    const int64_t wait = std::min<int64_t>(int64_t{opts_.retry_base_ms} << std::min(n, 16), 30'000);
    std::unique_lock lk(mu_);
    if (cv_.wait_for(lk, std::chrono::milliseconds(wait), [this] { return stop_; })) break;
  }
  out.attempts = sent;
  if (!token.empty()) kc_secure_zero(token.data(), token.size());
  return out;
}

void WebhookSender::run() {
  for (;;) {
    WebhookJob job;
    {
      std::unique_lock lk(mu_);
      cv_.wait(lk, [this] { return stop_ || !q_.empty(); });
      if (stop_) {
        idle_cv_.notify_all();
        return;
      }
      job = std::move(q_.front());
      q_.pop_front();
      busy_ = true;
    }
    try {
      const WebhookOutcome o = deliver(job);
      const auto t = parseHttps(job.url);
      json detail = {{"rule", job.rule_name}, {"event_id", job.event_id}, {"host", t ? t->host : ""}, {"ok", o.ok},
                     {"attempts", o.attempts}};
      if (o.status) detail["status"] = o.status;
      if (!o.ok) detail["reason"] = o.reason;
      if (audit_) {
        auth::AuditEvent e;
        e.action = "event_rule.webhook";
        e.target = job.rule_id;
        e.detail = std::move(detail);
        audit_->write(e);
      }
    } catch (const std::exception& ex) {
      nvr::log::json({{"level", "warn"}, {"event", "event_rule.webhook_failed"}, {"rule", job.rule_id}, {"error", ex.what()}});
    }
    {
      std::lock_guard lk(mu_);
      busy_ = false;
    }
    idle_cv_.notify_all();
  }
}

}  // namespace nvr::server::api
