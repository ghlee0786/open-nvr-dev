#include "api/webhook.h"

#include <asio/io_context.hpp>
#include <asio/ip/address.hpp>
#include <asio/ip/tcp.hpp>
#include <httplib.h>
#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <chrono>
#include <future>
#include <memory>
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

std::vector<std::string> systemResolve(const std::string& host) {
  std::vector<std::string> out;
  asio::io_context io;
  asio::ip::tcp::resolver r(io);
  asio::error_code ec;
  auto res = r.resolve(host, "", ec);
  if (!ec)
    for (const auto& e : res) out.push_back(e.endpoint().address().to_string());
  return out;
}

// 이름을 시간 상한 안에 푼다(리뷰2 10f3 MINOR 2). getaddrinfo 는 끊을 수 없어 따로 띄운 스레드에서 풀고, 상한을 넘기면
// 기다리지 않는다(그 스레드는 끝나면 스스로 사라진다). 살아 있는 풀기 스레드가 max 면 띄우지 않는다(재리뷰 MINOR — 이름
// 서버가 멈춰도 스레드가 쌓이지 않게). 못 풀면 빈 목록.
std::vector<std::string> resolveWithin(const std::string& host, int ms,
                                       const std::function<std::vector<std::string>(const std::string&)>& resolver,
                                       const std::shared_ptr<std::atomic<int>>& live, int max) {
  if (live->fetch_add(1) >= max) {
    live->fetch_sub(1);
    return {};
  }
  auto done = std::make_shared<std::promise<std::vector<std::string>>>();
  auto f = done->get_future();
  try {
    std::thread([host, done, resolver, live] {
      std::vector<std::string> out;
      try {
        out = resolver(host);
      } catch (...) {
      }
      done->set_value(std::move(out));
      live->fetch_sub(1);
    }).detach();
  } catch (...) {  // 스레드를 못 띄움
    live->fetch_sub(1);
    return {};
  }
  if (f.wait_for(std::chrono::milliseconds(ms)) != std::future_status::ready) return {};
  return f.get();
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
    if (inV4(v, "192.0.0.0", 24)) return "IETF 프로토콜 할당 주소다";
    if (inV4(v, "198.18.0.0", 15)) return "벤치마크 망 주소다";
    if (inV4(v, "240.0.0.0", 4)) return "예약 주소다(브로드캐스트 포함)";
  } else {
    const auto b = a.to_v6().to_bytes();
    if (a.to_v6().is_link_local()) return "링크 로컬 주소다";
    if ((b[0] & 0xfe) == 0xfc) return "사설 주소다(ULA, 메타데이터 fd00:ec2::254 포함)";
    if (b[0] == 0xfe && (b[1] & 0xc0) == 0xc0) return "사이트 로컬 주소다";
    if (a.to_v6().is_v4_compatible()) return "IPv4 호환 주소다";
    // IPv4 를 품은 변환 주소는 품은 IPv4 로 본다(리뷰2 10f3 MINOR 1 — NAT64 망에서 메타데이터 · 사설로 닿지 않게)
    auto v4 = [&](int at, bool invert = false) {
      asio::ip::address_v4::bytes_type x;
      for (int i = 0; i < 4; ++i) x[i] = static_cast<unsigned char>(invert ? ~b[at + i] : b[at + i]);
      return asio::ip::address_v4(x).to_string();
    };
    auto inner = [&](const char* what, const std::string& ip) -> std::optional<std::string> {
      if (auto why = webhookAddressReason(ip)) return std::string(what) + " 안 주소가 " + *why;
      return std::nullopt;
    };
    if (b[0] == 0 && b[1] == 0x64 && b[2] == 0xff && b[3] == 0x9b) {
      if (b[4] == 0 && b[5] == 1) return "NAT64 지역 접두사(64:ff9b:1::/48)다";
      if (std::all_of(b.begin() + 4, b.begin() + 12, [](unsigned char x) { return x == 0; })) return inner("NAT64", v4(12));
    }
    if (b[0] == 0x20 && b[1] == 0x02) return inner("6to4", v4(2));
    if (b[0] == 0x20 && b[1] == 0x01 && b[2] == 0 && b[3] == 0) {  // Teredo: 서버 IPv4 · 반전한 클라이언트 IPv4
      if (auto why = inner("Teredo 서버", v4(4))) return why;
      return inner("Teredo 클라이언트", v4(12, true));
    }
  }
  return std::nullopt;
}

std::string webhookTokenAad(const std::string& rule_id) { return "nvr-webhook/1/" + rule_id; }

WebhookSender::WebhookSender(db::Database& db, ISecretBox* secrets, auth::AuditLog* audit, Options opts)
    : db_(db), secrets_(secrets), audit_(audit), opts_(std::move(opts)) {
  if (!opts_.check_address) opts_.check_address = webhookAddressReason;
  if (!opts_.resolver) opts_.resolver = systemResolve;
  for (int i = 0; i < std::max(1, opts_.workers); ++i) workers_.emplace_back([this] { run(); });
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
  for (auto& w : workers_)
    if (w.joinable() && w.get_id() != std::this_thread::get_id()) w.join();
}

bool WebhookSender::push(WebhookJob job) {
  std::optional<Pending> dropped;
  uint64_t log_dropped = 0;
  {
    std::lock_guard lk(mu_);
    if (stop_) return false;
    if (q_.size() >= opts_.cap) {
      dropped = std::move(q_.front());
      q_.pop_front();
      const uint64_t n = ++dropped_;
      if (n % 100 == 1) log_dropped = n;
    }
    Pending p;
    const auto t = parseHttps(job.url);
    p.host = t ? t->host : "";
    p.job = std::move(job);
    p.due = Clock::now();
    q_.push_back(std::move(p));
  }
  cv_.notify_all();
  if (log_dropped)
    nvr::log::json({{"level", "warn"}, {"event", "event_rule.webhook_queue_full"}, {"dropped", log_dropped}, {"cap", opts_.cap}});
  if (dropped) {  // 버린 알림도 감사에 남긴다(리뷰2 10f3 M1)
    WebhookOutcome o;
    o.reason = "queue_full";
    o.attempts = dropped->sent;
    finish(dropped->job, dropped->host, o);
  }
  return true;
}

void WebhookSender::waitIdle() {
  std::unique_lock lk(mu_);
  idle_cv_.wait(lk, [this] { return stop_ || (q_.empty() && busy_ == 0); });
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
    const auto res = resolveWithin(t->host, opts_.resolve_ms, opts_.resolver, resolving_, opts_.max_resolving);
    if (res.empty()) {
      out.reason = "resolve_failed";
      return out;
    }
    for (const auto& ip : res) {
      if (!isIp(ip) || opts_.check_address(ip)) {
        out.reason = "address_rejected";
        return out;
      }
      if (pinned.empty() || (ip.find(':') == std::string::npos && pinned.find(':') != std::string::npos)) pinned = ip;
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
  const auto sent_at = std::chrono::steady_clock::now();
  auto r = cli.Post(t->path, headers, job.body, "application/json");
  if (!r) {
    // TLS 에서 httplib 은 응답 읽기 시간 초과를 Error::Read 로 알린다 — 읽기 상한만큼 기다린 뒤의 Read 는 timeout 이다
    const bool waited = std::chrono::steady_clock::now() - sent_at >= std::chrono::milliseconds(opts_.read_ms);
    if (r.error() == httplib::Error::Read && waited) {
      out.reason = "timeout";
      return out;
    }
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

namespace {
// 다시 해서 나아질 수 있는 실패(연결 · 시간 · 응답 없음 · 이름 풀기 · 5xx · 429) — 재시도와 수신처 차단이 이것만 센다
bool transient(const WebhookOutcome& o) {
  return o.reason == "timeout" || o.reason == "unreachable" || o.reason == "no_reply" || o.reason == "resolve_failed" ||
         (o.reason == "status" && (o.status >= 500 || o.status == 429));
}
}  // namespace

int64_t WebhookSender::backoffMs(int n) const {
  return std::min<int64_t>(int64_t{opts_.retry_base_ms} << std::min(n, 16), 30'000);
}

WebhookOutcome WebhookSender::once(const WebhookJob& job) {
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
  WebhookOutcome out = attempt(job, token);
  if (!token.empty()) kc_secure_zero(token.data(), token.size());
  return out;
}

WebhookOutcome WebhookSender::deliver(const WebhookJob& job) {
  WebhookOutcome out;
  int sent = 0;
  for (int n = 0;; ++n) {
    out = once(job);
    sent += out.attempts;
    if (out.ok || !transient(out) || n >= job.retries) break;
    std::unique_lock lk(mu_);
    if (cv_.wait_for(lk, std::chrono::milliseconds(backoffMs(n)), [this] { return stop_; })) break;
  }
  out.attempts = sent;
  return out;
}

void WebhookSender::finish(const WebhookJob& job, const std::string& host, const WebhookOutcome& o) {
  if (!audit_) return;
  try {
    json detail = {{"rule", job.rule_name}, {"event_id", job.event_id}, {"host", host}, {"ok", o.ok}, {"attempts", o.attempts}};
    if (o.status) detail["status"] = o.status;
    if (!o.ok) detail["reason"] = o.reason;
    auth::AuditEvent e;
    e.action = "event_rule.webhook";
    e.target = job.rule_id;
    e.detail = std::move(detail);
    audit_->write(e);
  } catch (const std::exception& ex) {
    nvr::log::json({{"level", "warn"}, {"event", "event_rule.webhook_audit_failed"}, {"rule", job.rule_id}, {"error", ex.what()}});
  }
}

// 작업 스레드: 때가 된 것 중 보내는 중이 아닌 수신처의 가장 앞 것을 한 번 보낸다. 일시 실패면 「다음 시각」 을 달아 큐에
// 되넣고 곧바로 다음 것으로 간다 — 기다리며 자지 않는다(리뷰2 10f3 M1).
void WebhookSender::run() {
  std::unique_lock lk(mu_);
  for (;;) {
    if (stop_) {
      idle_cv_.notify_all();
      return;
    }
    const auto now = Clock::now();
    auto pick = q_.end();
    std::optional<Clock::time_point> next;
    for (auto it = q_.begin(); it != q_.end(); ++it) {
      if (inflight_.count(it->host)) continue;
      if (it->due <= now) {
        pick = it;
        break;
      }
      if (!next || it->due < *next) next = it->due;
    }
    if (pick == q_.end()) {
      if (next) cv_.wait_until(lk, *next);
      else cv_.wait(lk);
      continue;
    }
    Pending p = std::move(*pick);
    q_.erase(pick);
    inflight_.insert(p.host);
    ++busy_;
    const auto h = hosts_.find(p.host);
    const bool blocked = h != hosts_.end() && h->second.blocked_until > now;
    lk.unlock();

    WebhookOutcome o;
    if (blocked) {
      o.reason = "host_blocked";
    } else {
      try {
        o = once(p.job);
      } catch (const std::exception& ex) {
        o.reason = "no_reply";
        nvr::log::json({{"level", "warn"}, {"event", "event_rule.webhook_failed"}, {"rule", p.job.rule_id}, {"error", ex.what()}});
      }
    }
    p.sent += o.attempts;
    o.attempts = p.sent;
    ++p.tries;

    lk.lock();
    inflight_.erase(p.host);
    bool again = false;
    if (!blocked) {
      HostState& hs = hosts_[p.host];
      if (o.ok) {
        hs.fails = 0;
      } else if (transient(o) && ++hs.fails >= opts_.breaker_fails) {
        hs.fails = 0;
        hs.blocked_until = Clock::now() + std::chrono::milliseconds(opts_.breaker_ms);
        nvr::log::json({{"level", "warn"}, {"event", "event_rule.webhook_host_blocked"}, {"host", p.host},
                        {"ms", opts_.breaker_ms}});
      }
      again = !o.ok && transient(o) && p.tries <= p.job.retries && !stop_;
    }
    std::optional<Pending> done;
    if (again) {
      p.due = Clock::now() + std::chrono::milliseconds(backoffMs(p.tries - 1));
      q_.push_back(std::move(p));
    } else {
      done = std::move(p);
    }
    lk.unlock();
    if (done) finish(done->job, done->host, o);
    lk.lock();
    --busy_;
    cv_.notify_all();  // 수신처가 풀렸다 — 그 수신처의 다음 것을 다른 작업 스레드가 집을 수 있다
    idle_cv_.notify_all();
  }
}

}  // namespace nvr::server::api
