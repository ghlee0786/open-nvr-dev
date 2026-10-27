#include "rtsp/camera_tls.h"

#include <cctype>

#include <asio/ip/address.hpp>

namespace nvr::server::rtsp {

bool validTrust(std::string_view trust) { return trust == "pinned" || trust == "ca" || trust == "tofu"; }

std::string normalizeFingerprint(std::string_view s) {
  std::string out;
  for (char c : s) {
    if (c == ':' || c == ' ') continue;
    if (!std::isxdigit(static_cast<unsigned char>(c))) return {};
    out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out.size() == 64 ? out : std::string();
}

std::optional<std::string> judgePeer(const CameraTls& t, const std::string& peer_fingerprint) {
  if (t.trust == "ca") return std::nullopt;
  if (t.fingerprint.empty()) {
    if (t.trust == "pinned") return "pinned 인데 저장된 인증서 지문이 없다";
    if (t.on_learn) t.on_learn(peer_fingerprint);
    return std::nullopt;
  }
  if (t.fingerprint == peer_fingerprint) return std::nullopt;
  return "카메라 인증서 지문이 저장값과 다르다(저장 " + t.fingerprint.substr(0, 16) + "… · 받은 " +
         peer_fingerprint.substr(0, 16) + "…)";
}

std::shared_ptr<nvr::tls::TlsProvider> cameraTlsProvider(const CameraTls& t) {
  nvr::tls::TlsConfig cfg;
  cfg.verify_peer = t.trust == "ca";
  if (cfg.verify_peer) cfg.ca_pem = t.ca_pem;
  return nvr::tls::TlsProvider::create(cfg);
}

bool isIpLiteral(const std::string& host) {
  std::error_code ec;
  asio::ip::make_address(host, ec);
  return !ec;
}

}  // namespace nvr::server::rtsp
