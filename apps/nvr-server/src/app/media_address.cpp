#include "app/media_address.h"

#include <asio/ip/address.hpp>

#include <algorithm>
#include <cctype>

namespace nvr::server::app {

namespace {

// Host 헤더("이름[:포트]" · "[IPv6][:포트]")의 이름(소문자). 형식이 틀리면 "".
std::string hostName(std::string h) {
  if (const auto colon = h.rfind(':'); colon != std::string::npos) {
    if (colon + 1 == h.size() || !std::all_of(h.begin() + static_cast<std::ptrdiff_t>(colon) + 1, h.end(),
                                              [](unsigned char c) { return std::isdigit(c); }))
      return {};
    h.resize(colon);
  }
  for (char& c : h) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '.') return {};  // DNS 이름 글자만
  }
  return h;
}

// URL 에 쓸 주소 — IPv4 대응 IPv6 는 IPv4 로, IPv6 는 대괄호로. 주소가 아니면 "".
std::string urlAddress(const std::string& s) {
  asio::error_code ec;
  auto a = asio::ip::make_address(s, ec);
  if (ec || a.is_unspecified()) return {};
  if (a.is_v6() && a.to_v6().is_v4_mapped()) a = asio::ip::make_address_v4(asio::ip::v4_mapped, a.to_v6());
  return a.is_v6() ? "[" + a.to_string() + "]" : a.to_string();
}

}  // namespace

std::string advertisedMediaUrl(const Config& cfg, const std::vector<std::string>& cert_san, const httplib::Request& req) {
  if (!cfg.cluster.media_url.empty()) return cfg.cluster.media_url;
  std::string host;
  if (const auto name = hostName(req.get_header_value("Host")); !name.empty()) {
    const bool listed = std::any_of(cert_san.begin(), cert_san.end(), [&](std::string s) {
      std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
      return s == "dns:" + name;
    });
    if (listed) host = name;
  }
  if (host.empty()) host = urlAddress(req.local_addr);
  if (host.empty()) host = urlAddress(cfg.bind);
  if (host.empty()) host = "127.0.0.1";
  return "tls://" + host + ":" + std::to_string(cfg.media_port);
}

}  // namespace nvr::server::app
