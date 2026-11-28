#include "onvif/discovery.h"

#include <asio.hpp>

#include <cctype>
#include <chrono>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

#include "nvrcore/edition.h"
#include "nvrcore/uuid.h"
#include "onvif/parsers.h"
#include "onvif/soap.h"
#include "onvif/xml.h"

namespace nvr::server::onvif {

namespace {

std::vector<std::string> splitWs(const std::string& s) {
  std::vector<std::string> out;
  std::istringstream in(s);
  for (std::string w; in >> w;) out.push_back(w);
  return out;
}

std::string urlDecode(std::string_view s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size() && std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
        std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
      out += static_cast<char>(std::stoi(std::string(s.substr(i + 1, 2)), nullptr, 16));
      i += 2;
    } else {
      out += s[i] == '+' ? ' ' : s[i];
    }
  }
  return out;
}

void appendScope(std::string& field, std::string value) {
  if (!field.empty()) field += " ";
  field += value;
}

// "IPv4[:포트]" → 끝점. 틀리면 nullopt.
std::optional<asio::ip::udp::endpoint> parseTarget(const std::string& s) {
  auto colon = s.find(':');
  std::error_code ec;
  auto addr = asio::ip::make_address_v4(s.substr(0, colon), ec);
  if (ec) return std::nullopt;
  int port = 3702;
  if (colon != std::string::npos) {
    std::string p = s.substr(colon + 1);
    if (p.empty() || p.size() > 5 || p.find_first_not_of("0123456789") != std::string::npos) return std::nullopt;
    port = std::stoi(p);
    if (port < 1 || port > 65535) return std::nullopt;
  }
  return asio::ip::udp::endpoint(addr, static_cast<unsigned short>(port));
}

}  // namespace

void to_json(nlohmann::json& j, const DiscoveredDevice& d) {
  j = {{"endpoint_ref", d.endpoint_ref}, {"ip", d.ip},         {"xaddrs", d.xaddrs},     {"types", d.types},
       {"scopes", d.scopes},             {"name", d.name},     {"hardware", d.hardware}, {"location", d.location},
       {"profiles", d.profiles}};
}

std::string buildProbe(std::string_view types, std::string_view message_id) {
  std::string out =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
      "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\""
      " xmlns:a=\"http://schemas.xmlsoap.org/ws/2004/08/addressing\""
      " xmlns:d=\"http://schemas.xmlsoap.org/ws/2005/04/discovery\""
      " xmlns:dn=\"http://www.onvif.org/ver10/network/wsdl\""
      " xmlns:tds=\"http://www.onvif.org/ver10/device/wsdl\">"
      "<s:Header>"
      "<a:Action s:mustUnderstand=\"1\">http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe</a:Action>"
      "<a:MessageID>";
  out += message_id;
  out +=
      "</a:MessageID>"
      "<a:ReplyTo><a:Address>http://schemas.xmlsoap.org/ws/2004/08/addressing/role/anonymous</a:Address></a:ReplyTo>"
      "<a:To s:mustUnderstand=\"1\">urn:schemas-xmlsoap-org:ws:2005:04:discovery</a:To>"
      "</s:Header>"
      "<s:Body><d:Probe><d:Types>";
  out += types;
  out += "</d:Types></d:Probe></s:Body></s:Envelope>";
  return out;
}

std::vector<std::string> scopeValues(const std::vector<std::string>& scopes, std::string_view kind) {
  std::vector<std::string> out;
  const std::string prefix = "onvif://www.onvif.org/" + std::string(kind) + "/";
  for (const auto& s : scopes)
    if (s.starts_with(prefix)) out.push_back(urlDecode(std::string_view(s).substr(prefix.size())));
  return out;
}

std::vector<DiscoveredDevice> parseProbeMatches(std::string_view text, const std::string& from_ip) {
  std::vector<DiscoveredDevice> out;
  pugi::xml_document doc;
  // 같은 망의 아무 장치나 보낼 수 있다 — findAll 이 재귀로 내려가기 전에 SOAP 와 같은 XML 상한을 본다.
  if (!withinXmlLimits(text) || !xml::load(doc, text)) return out;
  for (auto m : xml::findAll(doc, "ProbeMatch")) {
    DiscoveredDevice d;
    d.ip = from_ip;
    d.endpoint_ref = xml::text(xml::path(m, {"EndpointReference", "Address"}));
    d.xaddrs = splitWs(xml::text(xml::child(m, "XAddrs")));
    if (d.xaddrs.size() > kMaxDiscoveryXAddrs) d.xaddrs.resize(kMaxDiscoveryXAddrs);
    d.types = splitWs(xml::text(xml::child(m, "Types")));
    std::string scopes = xml::text(xml::child(m, "Scopes"));
    if (scopes.size() > kMaxDiscoveryScopesBytes) {
      // 상한 안에서 끝나는 Scope 까지만 남긴다 — 상한 바로 뒤가 공백이면 마지막 것도 온전하다.
      scopes.resize(kMaxDiscoveryScopesBytes + 1);
      auto ws = scopes.find_last_of(" \t\r\n");
      scopes.resize(ws == std::string::npos ? 0 : ws);
    }
    d.scopes = splitWs(scopes);
    for (const auto& s : d.scopes) {
      constexpr std::string_view base = "onvif://www.onvif.org/";
      if (!s.starts_with(base)) continue;
      std::string_view rest = std::string_view(s).substr(base.size());
      auto slash = rest.find('/');
      if (slash == std::string_view::npos) continue;
      auto kind = rest.substr(0, slash);
      auto value = urlDecode(rest.substr(slash + 1));
      if (kind == "name") appendScope(d.name, value);
      if (kind == "hardware") appendScope(d.hardware, value);
      if (kind == "location") appendScope(d.location, value);
    }
    d.profiles = profilesFromScopes(d.scopes);
    out.push_back(std::move(d));
    if (out.size() == kMaxDiscoveredDevices) break;
  }
  return out;
}

void addDiscovered(std::map<std::string, DiscoveredDevice>& found, DiscoveredDevice d) {
  std::string key = d.endpoint_ref.empty() ? d.ip : d.endpoint_ref;
  if (found.size() < kMaxDiscoveredDevices || found.count(key)) found.try_emplace(key, std::move(d));
}

DiscoveryOptions parseDiscoveryOptions(const nlohmann::json& onvif, const nvr::Edition& ed) {
  DiscoveryOptions o;
  if (onvif.is_null()) return o;
  if (!onvif.is_object()) throw std::runtime_error("설정 onvif 는 객체여야 한다");
  auto it = onvif.find("discovery");
  if (it == onvif.end()) return o;
  if (!ed.isDev()) throw std::runtime_error("설정 onvif.discovery 는 개발 판에서만 받는다(설치판은 늘 멀티캐스트로 찾는다)");
  const auto& d = *it;
  if (!d.is_object()) throw std::runtime_error("설정 onvif.discovery 는 객체여야 한다");
  if (auto m = d.find("multicast"); m != d.end()) {
    if (!m->is_boolean()) throw std::runtime_error("설정 onvif.discovery.multicast 는 true|false 여야 한다");
    o.multicast = m->get<bool>();
  }
  if (auto l = d.find("allow_loopback"); l != d.end()) {
    if (!l->is_boolean()) throw std::runtime_error("설정 onvif.discovery.allow_loopback 은 true|false 여야 한다");
    o.allow_loopback = l->get<bool>();
  }
  if (auto t = d.find("targets"); t != d.end()) {
    if (!t->is_array()) throw std::runtime_error("설정 onvif.discovery.targets 는 문자열 배열이어야 한다");
    for (const auto& v : *t) {
      if (!v.is_string() || !parseTarget(v.get<std::string>()))
        throw std::runtime_error("설정 onvif.discovery.targets 의 값은 \"IPv4[:포트]\" 여야 한다: " + v.dump());
      o.targets.push_back(v.get<std::string>());
    }
  }
  return o;
}

std::string probeMatchRelatesTo(std::string_view text) {
  pugi::xml_document doc;
  if (!withinXmlLimits(text) || !xml::load(doc, text)) return "";
  return xml::text(xml::path(doc.document_element(), {"Header", "RelatesTo"}));
}

std::optional<std::string> probeEndpointRef(const std::string& target, int timeout_ms) {
  using asio::ip::udp;
  auto to = parseTarget(target);
  if (!to) return std::nullopt;
  asio::io_context io;
  udp::socket sock(io);
  std::error_code ec;
  sock.open(udp::v4(), ec);
  if (!ec) sock.bind(udp::endpoint(udp::v4(), 0), ec);
  if (ec) return std::nullopt;
  std::set<std::string> ids;
  for (const char* t : kProbeTypes) {
    std::string id = "uuid:" + nvr::Uuid::generate().str();
    std::string p = buildProbe(t, id);
    ids.insert(std::move(id));
    sock.send_to(asio::buffer(p), *to, 0, ec);
  }
  std::optional<std::string> epr;
  std::vector<char> buf(65536);
  udp::endpoint from;
  std::function<void()> receive = [&] {
    sock.async_receive_from(asio::buffer(buf), from, [&](std::error_code e, size_t n) {
      if (e == asio::error::operation_aborted) return;
      const std::string_view msg(buf.data(), e ? 0 : n);
      // 다른 주소 · 다른 Probe 에 대한 응답(같은 망의 위조 · 늦게 온 응답)은 버린다.
      if (!e && from.address() == to->address() && ids.contains(probeMatchRelatesTo(msg)))
        for (auto& d : parseProbeMatches(msg, from.address().to_string()))
          if (!d.endpoint_ref.empty()) {
            epr = std::move(d.endpoint_ref);
            io.stop();
            return;
          }
      receive();
    });
  };
  receive();
  io.run_for(std::chrono::milliseconds(timeout_ms));
  return epr;
}

std::vector<DiscoveredDevice> discover(int timeout_ms, const DiscoveryOptions& opts) {
  using asio::ip::udp;
  asio::io_context io;
  udp::socket sock(io);
  std::error_code ec;
  sock.open(udp::v4(), ec);
  asio::ip::address_v4 local = asio::ip::address_v4::any();
  if (!ec && !opts.interface_ipv4.empty()) local = asio::ip::make_address_v4(opts.interface_ipv4, ec);
  if (!ec) sock.bind(udp::endpoint(local, 0), ec);
  if (!ec && !local.is_unspecified()) sock.set_option(asio::ip::multicast::outbound_interface(local), ec);
  if (ec) return {};
  std::vector<udp::endpoint> dests, target_dests;
  if (opts.multicast) dests.emplace_back(asio::ip::make_address_v4("239.255.255.250"), 3702);
  for (const auto& t : opts.targets)
    if (auto ep = parseTarget(t)) target_dests.push_back(*ep);
  // 개발 판 targets(루프백 시뮬레이터 등)는 검색 위치 NIC 에 묶지 않고 기본 경로로 — NIC 주소에 묶은 소켓으로는 루프백에 닿지
  // 않는다. NIC 을 고르지 않았으면 한 소켓으로 같이 보낸다.
  udp::socket tsock(io);
  const bool split = !local.is_unspecified() && !target_dests.empty();
  if (split) {
    tsock.open(udp::v4(), ec);
    if (!ec) tsock.bind(udp::endpoint(asio::ip::address_v4::any(), 0), ec);
    if (ec) return {};
  } else {
    dests.insert(dests.end(), target_dests.begin(), target_dests.end());
  }

  std::vector<std::string> probes;
  for (const char* t : kProbeTypes) probes.push_back(buildProbe(t, "uuid:" + nvr::Uuid::generate().str()));
  auto sendAll = [&] {
    for (const auto& to : dests)
      for (const auto& p : probes) {
        std::error_code e;  // 보낼 경로가 없는 망이면 실패한다 — 결과가 없을 뿐이다.
        sock.send_to(asio::buffer(p), to, 0, e);
      }
    if (split)
      for (const auto& to : target_dests)
        for (const auto& p : probes) {
          std::error_code e;
          tsock.send_to(asio::buffer(p), to, 0, e);
        }
  };

  std::map<std::string, DiscoveredDevice> found;
  struct Rx {
    udp::socket* sock;
    std::vector<char> buf = std::vector<char>(65536);
    udp::endpoint from;
  };
  Rx rx_main{&sock}, rx_targets{&tsock};
  std::function<void(Rx&)> receive = [&](Rx& rx) {
    rx.sock->async_receive_from(asio::buffer(rx.buf), rx.from, [&](std::error_code e, size_t n) {
      if (e == asio::error::operation_aborted) return;
      if (!e) {
        for (auto& d : parseProbeMatches(std::string_view(rx.buf.data(), n), rx.from.address().to_string()))
          addDiscovered(found, std::move(d));
      }
      receive(rx);
    });
  };

  sendAll();
  receive(rx_main);
  if (split) receive(rx_targets);
  asio::steady_timer again(io, std::chrono::seconds(1));
  again.async_wait([&](std::error_code e) {
    if (!e) sendAll();
  });
  io.run_for(std::chrono::milliseconds(timeout_ms));

  std::vector<DiscoveredDevice> out;
  for (auto& [_, d] : found) out.push_back(std::move(d));
  return out;
}

}  // namespace nvr::server::onvif
