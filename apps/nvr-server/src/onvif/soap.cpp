#include "onvif/soap.h"

#include <httplib.h>
#include <kcrypto/kcrypto.h>

#include <cctype>
#include <chrono>
#include <map>
#include <vector>

#include "nvrcore/encoding.h"
#include "nvrcore/legacy_hash.h"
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

// RFC 2617 Digest(MD5, qop=auth 또는 qop 없음)
std::optional<std::string> digestAuthorization(std::string_view challenge, const std::string& user,
                                               const std::string& password, const std::string& method,
                                               const std::string& uri) {
  auto c = parseChallenge(challenge);
  if (!c.count("nonce")) return std::nullopt;
  const std::string& realm = c["realm"];
  const std::string& nonce = c["nonce"];
  std::string ha1 = nvr::md5Hex(user + ":" + realm + ":" + password);
  std::string ha2 = nvr::md5Hex(method + ":" + uri);
  std::string out = "Digest username=\"" + user + "\", realm=\"" + realm + "\", nonce=\"" + nonce + "\", uri=\"" +
                    uri + "\", algorithm=MD5";
  bool qop_auth = c["qop"].find("auth") != std::string::npos;
  if (qop_auth) {
    uint8_t cn[8];
    if (!randomBytes(cn, sizeof cn)) return std::nullopt;
    std::string cnonce = nvr::hexEncode(cn), nc = "00000001";
    out += ", qop=auth, nc=" + nc + ", cnonce=\"" + cnonce + "\", response=\"" +
           nvr::md5Hex(ha1 + ":" + nonce + ":" + nc + ":" + cnonce + ":auth:" + ha2) + "\"";
  } else {
    out += ", response=\"" + nvr::md5Hex(ha1 + ":" + nonce + ":" + ha2) + "\"";
  }
  if (c.count("opaque")) out += ", opaque=\"" + c["opaque"] + "\"";
  return out;
}

std::string digestChallenge(const httplib::Response& r) {
  for (size_t i = 0; i < r.get_header_value_count("WWW-Authenticate"); ++i) {
    auto v = r.get_header_value("WWW-Authenticate", "", i);
    std::string scheme = v.substr(0, 6);
    for (auto& c : scheme) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (scheme == "digest") return v;
  }
  return {};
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

// WS-Security 가 거절됐다고 보는 응답 — 카메라마다 401 · 400 · 500 에 NotAuthorized 류 Fault 를 싣는다.
bool authRejected(const SoapResult& r) {
  if (r.http_status == 401 || r.http_status == 403) return true;
  if (!r.fault) return false;
  std::string all = r.fault->code + " " + r.fault->subcode + " " + r.fault->reason;
  for (const char* k : {"NotAuthorized", "FailedAuthentication", "InvalidSecurity", "not authorized", "Unauthorized"})
    if (all.find(k) != std::string::npos) return true;
  return false;
}

}  // namespace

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

SoapResult SoapClient::call(const std::string& url, const std::string& body_xml, bool auth, const std::string& header_xml) {
  auto u = parseUrl(url);
  if (!u || u->scheme != "http") {
    SoapResult out;
    out.error = "지원하지 않는 주소: " + url;
    return out;
  }
  httplib::Client cli(u->host, u->port);
  auto sec = std::chrono::milliseconds(timeout_ms_);
  cli.set_connection_timeout(sec);
  cli.set_read_timeout(sec);
  cli.set_write_timeout(sec);
  // 받는 중에 끊는다(Content-Length 가 크면 읽기 전에) — 다 받은 뒤에 재면 카메라가 보내는 만큼 메모리를 쓴다.
  cli.set_payload_max_length(kMaxSoapBytes);
  auto post = [&](const std::string& envelope, httplib::Headers headers) {
    // httplib 는 1 KiB 넘는 본문에 Expect: 100-continue 를 스스로 붙이고 100 Continue 를 1초 기다린 뒤에야 본문을 보낸다.
    // 실 카메라(Dahua · TRUEN)는 100 을 보내지 않아 WS-Security 가 붙은 호출마다 1초씩 늦었다(조사 한 번 24~35초).
    // 빈 Expect 를 미리 넣으면 자동으로 붙이지 않는다(빈 목록은 RFC 9110 상 유효하고 세 카메라 모두 받아들였다).
    headers.emplace("Expect", "");
    return cli.Post(u->path, headers, envelope, "application/soap+xml; charset=utf-8");
  };

  bool wss = auth && !username_.empty();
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
  auto out = toResult(r);
  if (!wss || out.ok || !authRejected(out)) return out;

  // WS-Security 가 거절됐다 → 보안 헤더 없이 HTTP Digest 로 다시 보낸다.
  std::string plain = buildEnvelope(body_xml, header_xml);
  std::string challenge = r ? digestChallenge(*r) : "";
  if (challenge.empty()) {
    r = post(plain, {});
    out = toResult(r);
    if (out.http_status != 401) return out;
    challenge = digestChallenge(*r);
    if (challenge.empty()) return out;
  }
  auto authz = digestAuthorization(challenge, username_, password_, "POST", u->path);
  if (!authz) return out;
  return toResult(post(plain, {{"Authorization", *authz}}));
}

}  // namespace nvr::server::onvif
