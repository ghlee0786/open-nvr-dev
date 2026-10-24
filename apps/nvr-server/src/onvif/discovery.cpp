#include "onvif/discovery.h"

#include <asio.hpp>

#include <cctype>
#include <chrono>
#include <functional>
#include <map>
#include <sstream>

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

std::vector<DiscoveredDevice> discover(int timeout_ms) {
  using asio::ip::udp;
  asio::io_context io;
  udp::socket sock(io);
  std::error_code ec;
  sock.open(udp::v4(), ec);
  if (!ec) sock.bind(udp::endpoint(udp::v4(), 0), ec);
  if (ec) return {};
  const udp::endpoint group(asio::ip::make_address_v4("239.255.255.250"), 3702);

  std::vector<std::string> probes;
  for (const char* t : kProbeTypes) probes.push_back(buildProbe(t, "uuid:" + nvr::Uuid::generate().str()));
  auto sendAll = [&] {
    for (const auto& p : probes) {
      std::error_code e;  // 보낼 경로가 없는 망이면 실패한다 — 결과가 없을 뿐이다.
      sock.send_to(asio::buffer(p), group, 0, e);
    }
  };

  std::map<std::string, DiscoveredDevice> found;
  std::vector<char> buf(65536);
  udp::endpoint from;
  std::function<void()> receive = [&] {
    sock.async_receive_from(asio::buffer(buf), from, [&](std::error_code e, size_t n) {
      if (e == asio::error::operation_aborted) return;
      if (!e) {
        for (auto& d : parseProbeMatches(std::string_view(buf.data(), n), from.address().to_string()))
          addDiscovered(found, std::move(d));
      }
      receive();
    });
  };

  sendAll();
  receive();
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
