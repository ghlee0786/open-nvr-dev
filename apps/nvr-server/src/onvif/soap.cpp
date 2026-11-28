#include "onvif/soap.h"

#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <httplib.h>
#include <kcrypto/kcrypto.h>

#include <cctype>
#include <chrono>
#include <map>
#include <memory>
#include <vector>

#include <openssl/ssl.h>

#include "nvrcore/encoding.h"
#include "nvrcore/legacy_hash.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"
#include "onvif/xml.h"

namespace nvr::server::onvif {

namespace {

constexpr const char* kNamespaces =
    " xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\""
    " xmlns:wsse=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd\""
    " xmlns:wsu=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd\""
    " xmlns:tds=\"http://www.onvif.org/ver10/device/wsdl\""
    " xmlns:trt=\"http://www.onvif.org/ver10/media/wsdl\""
    " xmlns:tr2=\"http://www.onvif.org/ver20/media/wsdl\""
    " xmlns:tt=\"http://www.onvif.org/ver10/schema\""
    " xmlns:tptz=\"http://www.onvif.org/ver20/ptz/wsdl\""
    " xmlns:timg=\"http://www.onvif.org/ver20/imaging/wsdl\""
    " xmlns:tev=\"http://www.onvif.org/ver10/events/wsdl\""
    " xmlns:tmd=\"http://www.onvif.org/ver10/deviceIO/wsdl\""
    " xmlns:wsnt=\"http://docs.oasis-open.org/wsn/b-2\"";

bool randomBytes(uint8_t* out, size_t n) { return kc_random(out, n) == KC_OK; }

// WWW-Authenticate: Digest realm="…", nonce="…", qop="auth", … → {키(소문자): 값}
std::map<std::string, std::string> parseChallenge(std::string_view h) {
  std::map<std::string, std::string> out;
  size_t i = h.find(' ');
  while (i != std::string_view::npos && i < h.size()) {
    while (i < h.size() && (h[i] == ' ' || h[i] == ',')) ++i;
    auto eq = h.find('=', i);
    if (eq == std::string_view::npos) break;
    std::string key(xml::trim(h.substr(i, eq - i)));
    for (auto& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    std::string value;
    i = eq + 1;
    if (i < h.size() && h[i] == '"') {
      auto end = h.find('"', i + 1);
      if (end == std::string_view::npos) end = h.size();
      value = h.substr(i + 1, end - i - 1);
      i = end + 1;
    } else {
      auto end = h.find(',', i);
      if (end == std::string_view::npos) end = h.size();
      value = xml::trim(h.substr(i, end - i));
      i = end;
    }
    out[key] = value;
  }
  return out;
}

std::string sha256Hex(std::string_view s) {
  uint8_t d[32];
  if (kc_sha256(reinterpret_cast<const uint8_t*>(s.data()), s.size(), d) != KC_OK) return {};
  return nvr::hexEncode(d);
}

// Digest challenge 의 algorithm(대문자). 없으면 MD5.
std::string digestAlgorithm(std::string_view challenge) {
  auto c = parseChallenge(challenge);
  std::string a = c.count("algorithm") ? c["algorithm"] : "MD5";
  for (auto& ch : a) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  return a;
}

// RFC 7616 Digest(SHA-256 · MD5, qop=auth 또는 qop 없음)
std::optional<std::string> digestAuthorization(std::string_view challenge, const std::string& user,
                                               const std::string& password, const std::string& method,
                                               const std::string& uri) {
  auto c = parseChallenge(challenge);
  if (!c.count("nonce")) return std::nullopt;
  const std::string algorithm = digestAlgorithm(challenge);
  std::string (*h)(std::string_view);
  if (algorithm == "SHA-256")
    h = &sha256Hex;
  else if (algorithm == "MD5")
    h = [](std::string_view s) { return nvr::md5Hex(s); };
  else
    return std::nullopt;
  const std::string& realm = c["realm"];
  const std::string& nonce = c["nonce"];
  std::string ha1 = h(user + ":" + realm + ":" + password);
  std::string ha2 = h(method + ":" + uri);
  std::string out = "Digest username=\"" + user + "\", realm=\"" + realm + "\", nonce=\"" + nonce + "\", uri=\"" +
                    uri + "\", algorithm=" + algorithm;
  bool qop_auth = c["qop"].find("auth") != std::string::npos;
  if (qop_auth) {
    uint8_t cn[8];
    if (!randomBytes(cn, sizeof cn)) return std::nullopt;
    std::string cnonce = nvr::hexEncode(cn), nc = "00000001";
    out += ", qop=auth, nc=" + nc + ", cnonce=\"" + cnonce + "\", response=\"" +
           h(ha1 + ":" + nonce + ":" + nc + ":" + cnonce + ":auth:" + ha2) + "\"";
  } else {
    out += ", response=\"" + h(ha1 + ":" + nonce + ":" + ha2) + "\"";
  }
  if (c.count("opaque")) out += ", opaque=\"" + c["opaque"] + "\"";
  return out;
}

// Digest challenge 를 고른다 — SHA-256 이 있으면 그것, 없으면 MD5(allow_md5 일 때만). 고를 것이 없으면 "".
std::string digestChallenge(const httplib::Response& r, bool allow_md5) {
  std::string md5;
  for (size_t i = 0; i < r.get_header_value_count("WWW-Authenticate"); ++i) {
    auto v = r.get_header_value("WWW-Authenticate", "", i);
    std::string scheme = v.substr(0, 6);
    for (auto& c : scheme) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (scheme != "digest") continue;
    const std::string a = digestAlgorithm(v);
    if (a == "SHA-256") return v;
    if (a == "MD5" && allow_md5 && md5.empty()) md5 = v;
  }
  return md5;
}

bool hasDigestChallenge(const httplib::Response& r) {
  for (size_t i = 0; i < r.get_header_value_count("WWW-Authenticate"); ++i) {
    std::string scheme = r.get_header_value("WWW-Authenticate", "", i).substr(0, 6);
    for (auto& c : scheme) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (scheme == "digest") return true;
  }
  return false;
}

SoapResult toResult(const httplib::Result& r) {
  SoapResult out;
  if (!r) {
    out.error = r.error() == httplib::Error::ExceedMaxPayloadSize ? "응답 본문이 상한(1 MiB)을 넘는다"
                                                                   : "연결 실패: " + httplib::to_string(r.error());
    return out;
  }
  out.http_status = r->status;
  // 파서들(xml.h 의 findAll 등)은 재귀로 내려가므로 깊이 · 개수를 넘는 본문은 아예 넘기지 않는다.
  if (!withinXmlLimits(r->body)) {
    out.error = "HTTP " + std::to_string(r->status) + " 응답 XML 이 상한(깊이 64 · 요소 100,000)을 넘는다";
    return out;
  }
  out.body = r->body;
  out.fault = parseFault(r->body);
  out.ok = r->status == 200 && !out.fault;
  if (!out.ok)
    out.error = "HTTP " + std::to_string(r->status) + (out.fault ? " " + out.fault->subcode + " " + out.fault->reason : "");
  return out;
}

}  // namespace

// WS-Security 가 거절됐다고 보는 응답 — 카메라마다 401 · 400 · 500 에 NotAuthorized 류 Fault 를 싣는다.
bool authRejected(const SoapResult& r) {
  if (r.http_status == 401 || r.http_status == 403) return true;
  if (!r.fault) return false;
  std::string all = r.fault->code + " " + r.fault->subcode + " " + r.fault->reason;
  for (const char* k : {"NotAuthorized", "FailedAuthentication", "InvalidSecurity", "not authorized", "Unauthorized"})
    if (all.find(k) != std::string::npos) return true;
  return false;
}

std::string xmlEscape(std::string_view s) {
  std::string out;
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&apos;"; break;
      default: out += c;
    }
  }
  return out;
}

std::string buildEnvelope(std::string_view body_xml, std::string_view header_xml) {
  std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?><s:Envelope";
  out += kNamespaces;
  out += ">";
  if (!header_xml.empty()) out += "<s:Header>" + std::string(header_xml) + "</s:Header>";
  out += "<s:Body>" + std::string(body_xml) + "</s:Body></s:Envelope>";
  return out;
}

std::string passwordDigest(std::span<const uint8_t> nonce, std::string_view created, std::string_view password) {
  std::string buf(nonce.begin(), nonce.end());
  buf += created;
  buf += password;
  auto h = nvr::sha1(buf);
  return nvr::base64Encode(std::span<const uint8_t>(h));
}

std::string usernameTokenHeader(std::string_view username, std::string_view password, std::span<const uint8_t> nonce,
                                std::string_view created) {
  return "<wsse:Security s:mustUnderstand=\"1\"><wsse:UsernameToken><wsse:Username>" + xmlEscape(username) +
         "</wsse:Username><wsse:Password Type=\"http://docs.oasis-open.org/wss/2004/01/"
         "oasis-200401-wss-username-token-profile-1.0#PasswordDigest\">" +
         passwordDigest(nonce, created, password) +
         "</wsse:Password><wsse:Nonce EncodingType=\"http://docs.oasis-open.org/wss/2004/01/"
         "oasis-200401-wss-soap-message-security-1.0#Base64Binary\">" +
         nvr::base64Encode(nonce) + "</wsse:Nonce><wsu:Created>" + std::string(created) +
         "</wsu:Created></wsse:UsernameToken></wsse:Security>";
}

std::string createdNow(int64_t time_offset_ms) {
  // isoUtc 는 마이크로초 6자리 — 밀리초까지만 받는 카메라가 있어 3자리로 자른다.
  std::string iso = nvr::isoUtc(nvr::nowUs() + time_offset_ms * 1000);
  return iso.substr(0, 23) + "Z";
}

bool withinXmlLimits(std::string_view text) {
  // pugixml 의 파싱 · traverse 는 반복문이라 깊은 문서에서도 스택을 쓰지 않는다. depth() 는 루트 요소가 0 이다.
  struct Walker : pugi::xml_tree_walker {
    size_t elements = 0;
    bool over = false;
    bool for_each(pugi::xml_node& n) override {
      if (n.type() != pugi::node_element) return true;
      over = ++elements > kMaxXmlElements || static_cast<size_t>(depth()) + 1 > kMaxXmlDepth;
      return !over;
    }
  };
  pugi::xml_document doc;
  doc.load_buffer(text.data(), text.size());
  Walker w;
  doc.traverse(w);
  return !w.over;
}

std::optional<SoapFault> parseFault(std::string_view text) {
  pugi::xml_document doc;
  if (!xml::load(doc, text)) return std::nullopt;
  auto fault = xml::find(doc, "Fault");
  if (!fault) return std::nullopt;
  SoapFault f;
  if (auto code = xml::child(fault, "Code")) {  // SOAP 1.2
    f.code = xml::text(xml::child(code, "Value"));
    // Subcode 는 겹칠 수 있다 — 가장 안쪽 것이 구체적인 이유다.
    for (auto sub = xml::child(code, "Subcode"); sub; sub = xml::child(sub, "Subcode"))
      f.subcode = xml::text(xml::child(sub, "Value"));
    f.reason = xml::text(xml::path(fault, {"Reason", "Text"}));
  } else {  // SOAP 1.1
    f.code = xml::text(xml::child(fault, "faultcode"));
    f.reason = xml::text(xml::child(fault, "faultstring"));
  }
  return f;
}

std::optional<Url> parseUrl(std::string_view s) {
  auto sep = s.find("://");
  if (sep == std::string_view::npos) return std::nullopt;
  Url u;
  u.scheme = s.substr(0, sep);
  for (auto& c : u.scheme) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  auto rest = s.substr(sep + 3);
  auto slash = rest.find('/');
  auto hostport = rest.substr(0, slash);
  u.path = slash == std::string_view::npos ? "/" : std::string(rest.substr(slash));
  if (auto at = hostport.rfind('@'); at != std::string_view::npos) hostport = hostport.substr(at + 1);
  size_t colon;
  if (!hostport.empty() && hostport[0] == '[') {  // IPv6 리터럴
    auto close = hostport.find(']');
    if (close == std::string_view::npos) return std::nullopt;
    u.host = hostport.substr(1, close - 1);
    colon = hostport.find(':', close);
  } else {
    colon = hostport.find(':');
    u.host = hostport.substr(0, colon);
  }
  if (u.host.empty()) return std::nullopt;
  if (colon != std::string_view::npos) {
    try {
      u.port = std::stoi(std::string(hostport.substr(colon + 1)));
    } catch (const std::exception&) {
      return std::nullopt;
    }
  } else {
    u.port = u.scheme == "https" ? 443 : u.scheme == "rtsp" ? 554 : 80;
  }
  return u;
}

std::string urlString(const Url& u) {
  bool v6 = u.host.find(':') != std::string::npos;
  return u.scheme + "://" + (v6 ? "[" + u.host + "]" : u.host) + ":" + std::to_string(u.port) + u.path;
}

SoapClient::SoapClient(std::string username, std::string password, int64_t time_offset_ms, int timeout_ms)
    : username_(std::move(username)),
      password_(std::move(password)),
      time_offset_ms_(time_offset_ms),
      timeout_ms_(timeout_ms) {}

// 카메라 HTTP(S) 연결 준비 — POST(call) · GET(getBytes)가 같이 쓴다. 실패면 error 가 비지 않는다.
struct SoapClient::Conn {
  Url u;
  bool https = false;
  std::unique_ptr<httplib::ClientImpl> client;
  std::shared_ptr<nvr::tls::TlsProvider> provider;
  std::string mismatch;  // 지문 판정에 걸린 받은 지문
  bool rejected = false;
  std::string error;
};

std::unique_ptr<SoapClient::Conn> SoapClient::open(const std::string& url, size_t max_payload) {
  auto c = std::make_unique<Conn>();
  auto u = parseUrl(url);
  if (!u || (u->scheme != "http" && u->scheme != "https")) {
    c->error = "지원하지 않는 주소: " + url;
    return c;
  }
  c->u = *u;
  const bool https = c->https = u->scheme == "https";
  // 인증 구성은 평문 카메라에 연결하지 않는다(PRD R17.4) — 모든 카메라 HTTP 호출이 지나는 이 한 곳에서 막는다(빈 onvif_url 이 만든
  // http 주소, 장치가 알린 http XAddr · 스냅샷 주소도).
  if (security_.certified && !https) {
    c->error = "인증 구성: 평문(http) 카메라 주소에는 연결하지 않는다";
    return c;
  }
  // 이름 host: 여기서 한 번 풀어 모든 주소를 검사하고, 연결은 고른 주소로만(httplib 가 다시 풀지 않게).
  std::string pinned;
  if (security_.check_address) {
    asio::error_code ec;
    asio::ip::make_address(u->host, ec);
    if (ec) {
      asio::io_context io;
      asio::ip::tcp::resolver r(io);
      auto res = r.resolve(u->host, "", ec);
      if (ec || res.empty()) {
        c->error = "주소를 풀 수 없다: " + u->host;
        return c;
      }
      for (const auto& e : res) {
        const std::string ip = e.endpoint().address().to_string();
        if (auto why = security_.check_address(ip)) {
          c->error = "address_rejected: " + u->host + " → " + *why;
          return c;
        }
        if (pinned.empty() || (e.endpoint().address().is_v4() && pinned.find(':') != std::string::npos)) pinned = ip;
      }
    }
  }
  // https: 신뢰 규칙(V10). TLS 정책(1.2 이상 · 스위트)은 nvrtls, 판정은 핸드셰이크 직후 · 요청 전에 한다.
  if (https) {
    auto s = std::make_unique<httplib::SSLClient>(u->host, u->port);
    try {
      c->provider = rtsp::cameraTlsProvider(security_.tls);
    } catch (const std::exception& e) {
      c->error = std::string("TLS 문맥을 만들지 못했다: ") + e.what();
      return c;
    }
    c->provider->configureClient(s->tls_context());
    if (security_.tls.trust == "ca") {
      if (!security_.tls.ca_pem.empty()) s->load_ca_cert_store(security_.tls.ca_pem.data(), security_.tls.ca_pem.size());
    } else {
      s->enable_server_certificate_verification(false);
      Conn* cp = c.get();
      s->set_session_verifier([this, cp](httplib::tls::session_t session) {
        const std::string fp = nvr::hexEncode(nvr::tls::TlsProvider::sessionInfo(session).peer_cert_sha256);
        if (!rtsp::judgePeer(security_.tls, fp)) return httplib::SSLVerifierResponse::CertificateAccepted;
        cp->mismatch = fp;
        cp->rejected = true;
        return httplib::SSLVerifierResponse::CertificateRejected;
      });
    }
    c->client = std::move(s);
  } else {
    c->client = std::make_unique<httplib::ClientImpl>(u->host, u->port);
  }
  httplib::ClientImpl& cli = *c->client;
  if (!pinned.empty()) cli.set_hostname_addr_map({{u->host, pinned}});
  auto sec = std::chrono::milliseconds(timeout_ms_);
  cli.set_connection_timeout(sec);
  cli.set_read_timeout(sec);
  cli.set_write_timeout(sec);
  // 받는 중에 끊는다(Content-Length 가 크면 읽기 전에) — 다 받은 뒤에 재면 카메라가 보내는 만큼 메모리를 쓴다.
  cli.set_payload_max_length(max_payload);
  return c;
}

// 서버 인증서가 규칙에 맞지 않았다 — 요청은 나가지 않았다. 그때의 오류 문구.
std::optional<std::string> SoapClient::identityError(Conn& c, const httplib::Result& r) {
  if (!c.https || r || r.error() != httplib::Error::SSLServerVerification) return std::nullopt;
  if (security_.on_identity_mismatch) security_.on_identity_mismatch(c.rejected ? c.mismatch : "");
  return c.rejected ? "카메라 인증서 지문이 저장값과 다르다(" + security_.tls.trust + ")"
                    : std::string("카메라 인증서를 검증하지 못했다(ca)");
}

SoapResult SoapClient::call(const std::string& url, const std::string& body_xml, bool auth, const std::string& header_xml) {
  auto conn = open(url, kMaxSoapBytes);
  if (!conn->error.empty()) {
    SoapResult out;
    out.error = conn->error;
    return out;
  }
  const Url* u = &conn->u;
  httplib::ClientImpl& cli = *conn->client;
  auto identityFailure = [&](const httplib::Result& r) -> std::optional<SoapResult> {
    auto e = identityError(*conn, r);
    if (!e) return std::nullopt;
    SoapResult out;
    out.error = *e;
    return out;
  };
  auto post = [&](const std::string& envelope, httplib::Headers headers) {
    // httplib 는 1 KiB 넘는 본문에 Expect: 100-continue 를 스스로 붙이고 100 Continue 를 1초 기다린 뒤에야 본문을 보낸다.
    // 실 카메라(Dahua · TRUEN)는 100 을 보내지 않아 WS-Security 가 붙은 호출마다 1초씩 늦었다(조사 한 번 24~35초).
    // 빈 Expect 를 미리 넣으면 자동으로 붙이지 않는다(빈 목록은 RFC 9110 상 유효하고 세 카메라 모두 받아들였다).
    headers.emplace("Expect", "");
    return cli.Post(u->path, headers, envelope, "application/soap+xml; charset=utf-8");
  };

  const bool wss = auth && !username_.empty();
  std::string header;
  if (wss) {
    uint8_t nonce[16];
    if (!randomBytes(nonce, sizeof nonce)) {
      SoapResult out;
      out.error = "kc_random 실패(kcrypto 상태 확인)";
      return out;
    }
    header = usernameTokenHeader(username_, password_, nonce, createdNow(time_offset_ms_));
  }
  auto r = post(buildEnvelope(body_xml, header + header_xml), {});
  if (auto f = identityFailure(r)) return *f;
  auto out = toResult(r);
  if (out.ok || !authRejected(out) || !wss) return out;

  // WS-Security 가 거절됐다 → 보안 헤더 없이 HTTP Digest 로 다시 보낸다.
  const bool allow_md5 = !security_.certified;
  std::string plain = buildEnvelope(body_xml, header_xml);
  std::string challenge = r ? digestChallenge(*r, allow_md5) : "";
  if (challenge.empty()) {
    r = post(plain, {});
    out = toResult(r);
    if (out.http_status != 401) return out;
    challenge = digestChallenge(*r, allow_md5);
  }
  if (challenge.empty()) {
    if (r && !allow_md5 && hasDigestChallenge(*r))
      out.error = "인증 구성: HTTP Digest 는 SHA-256 만 쓴다 — 카메라가 MD5 만 제시했다";
    return out;
  }
  if (digestAlgorithm(challenge) == "MD5")
    nvr::log::json({{"level", "warn"}, {"event", "camera.weak_auth"}, {"host", u->host},
                    {"msg", "ONVIF HTTP Digest MD5 로 보낸다 — 인증 구성에서는 거부된다(SHA-256 필요)"}});
  auto authz = digestAuthorization(challenge, username_, password_, "POST", u->path);
  if (!authz) return out;
  return toResult(post(plain, {{"Authorization", *authz}}));
}

HttpBytes SoapClient::getBytes(const std::string& url, size_t max_bytes) {
  HttpBytes out;
  auto conn = open(url, max_bytes);
  if (!conn->error.empty()) {
    out.error = conn->error;
    return out;
  }
  auto get = [&](httplib::Headers headers) { return conn->client->Get(conn->u.path, headers); };
  auto fill = [&](const httplib::Result& r) {
    if (auto e = identityError(*conn, r)) {
      out.error = *e;
      return;
    }
    if (!r) {
      out.error = r.error() == httplib::Error::ExceedMaxPayloadSize ? std::string("응답 본문이 상한을 넘는다")
                                                                     : "연결 실패: " + httplib::to_string(r.error());
      return;
    }
    out.http_status = r->status;
    out.content_type = r->get_header_value("Content-Type");
    out.ok = r->status == 200;
    if (out.ok)
      out.body = r->body;
    else
      out.error = "HTTP " + std::to_string(r->status);
  };
  auto r = get({});
  fill(r);
  if (out.ok || out.http_status != 401 || username_.empty()) return out;
  // 401 의 도전으로 HTTP Digest 를 한 번 더(SHA-256 먼저, 인증 구성은 SHA-256 만 — call 과 같은 규칙)
  const bool allow_md5 = !security_.certified;
  const std::string challenge = digestChallenge(*r, allow_md5);
  if (challenge.empty()) {
    if (!allow_md5 && hasDigestChallenge(*r)) out.error = "인증 구성: HTTP Digest 는 SHA-256 만 쓴다 — 카메라가 MD5 만 제시했다";
    return out;
  }
  if (digestAlgorithm(challenge) == "MD5")
    nvr::log::json({{"level", "warn"}, {"event", "camera.weak_auth"}, {"host", conn->u.host},
                    {"msg", "카메라 HTTP Digest MD5 로 보낸다 — 인증 구성에서는 거부된다(SHA-256 필요)"}});
  auto authz = digestAuthorization(challenge, username_, password_, "GET", conn->u.path);
  if (!authz) return out;
  out = {};
  fill(get({{"Authorization", *authz}}));
  return out;
}

}  // namespace nvr::server::onvif
