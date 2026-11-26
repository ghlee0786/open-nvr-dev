#include "onvif/camera_scope.h"

#include <asio/io_context.hpp>
#include <asio/ip/address.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/ip/udp.hpp>

#include <algorithm>
#include <set>
#include <stdexcept>

#include "db/repos.h"
#include "net/netfilter.h"
#include "nvrcore/log.h"
#include "onvif/soap.h"

namespace nvr::server::onvif {

using nlohmann::json;

namespace {

constexpr const char* kKey = "camera_subnets";

// 늘 거부하는 주소면 까닭. IPv4 대응 IPv6 는 IPv4 로 본다.
std::optional<std::string> reservedReason(asio::ip::address a) {
  if (a.is_v6() && a.to_v6().is_v4_mapped()) a = asio::ip::make_address_v4(asio::ip::v4_mapped, a.to_v6());
  if (a.is_unspecified()) return "미지정 주소다";
  if (a.is_loopback()) return "루프백 주소다";
  if (a.is_multicast()) return "멀티캐스트 주소다";
  if (a.is_v4()) {
    const auto b = a.to_v4().to_bytes();
    if (b[0] == 169 && b[1] == 254) return "링크 로컬 주소다";
    if (a.to_v4() == asio::ip::address_v4::broadcast()) return "브로드캐스트 주소다";
  } else if (a.to_v6().is_link_local()) {
    return "링크 로컬 주소다";
  }
  return std::nullopt;
}

// 이 PC 의 주소인가 — 그 주소로 가는 경로가 고른 출발 주소가 그 주소 자신이면 그렇다. UDP connect 는 아무것도 보내지 않는다.
// bind 가 0.0.0.0 이어도, 주소가 실행 중에 바뀌어도 맞다.
bool ownAddress(const asio::ip::address& a) {
  asio::io_context io;
  asio::ip::udp::socket s(io);
  const asio::ip::udp::endpoint to(a, 9);
  asio::error_code ec;
  s.open(to.protocol(), ec);
  if (!ec) s.connect(to, ec);
  if (ec) return false;
  const auto from = s.local_endpoint(ec);
  return !ec && from.address() == a;
}

}  // namespace

void to_json(json& j, const CameraSubnets& s) { j = {{"subnets", s.subnets}, {"ports", s.ports}}; }

CameraSubnets parseCameraSubnets(const json& j) {
  if (!j.is_object()) throw std::invalid_argument("camera_subnets 는 객체다");
  for (const auto& [k, v] : j.items())
    if (k != "subnets" && k != "ports") throw std::invalid_argument("모르는 키: " + k);
  CameraSubnets out;
  if (auto it = j.find("subnets"); it != j.end()) {
    if (!it->is_array()) throw std::invalid_argument("subnets 는 문자열 배열이다");
    std::set<std::string> seen;
    for (const auto& v : *it) {
      if (!v.is_string()) throw std::invalid_argument("subnets 의 값은 CIDR 문자열이다");
      auto n = net::normalizeCidr(v.get<std::string>());
      if (!n) throw std::invalid_argument("CIDR 가 아니다: " + v.get<std::string>());
      if (n->ends_with("/0")) throw std::invalid_argument("/0 대역은 받지 않는다: " + *n);
      if (seen.insert(*n).second) out.subnets.push_back(*n);
    }
    if (out.subnets.size() > kMaxCameraSubnets) throw std::invalid_argument("subnets 가 너무 많다");
  }
  if (auto it = j.find("ports"); it != j.end()) {
    if (!it->is_array()) throw std::invalid_argument("ports 는 정수 배열이다");
    for (const auto& v : *it) {
      if (!v.is_number_integer() || v.get<int64_t>() < 1 || v.get<int64_t>() > 65535)
        throw std::invalid_argument("ports 의 값은 1~65535 다: " + v.dump());
      const int p = v.get<int>();
      if (std::find(out.ports.begin(), out.ports.end(), p) == out.ports.end()) out.ports.push_back(p);
    }
    if (out.ports.size() > kMaxCameraPorts) throw std::invalid_argument("ports 가 너무 많다");
  }
  return out;
}

CameraSubnets loadCameraSubnets(db::Database& db) {
  auto v = db::SettingsRepo(db).get(kKey);
  if (!v) return {};
  try {
    return parseCameraSubnets(*v);
  } catch (const std::invalid_argument&) {
    return {};  // 틀린 저장 값은 빈 목록(멀티캐스트 검색만)으로 본다
  }
}

void saveCameraSubnets(db::Database& db, const CameraSubnets& s) { db::SettingsRepo(db).put(kKey, json(s)); }

std::vector<std::string> seedCameraSubnets(db::Database& db, auth::AuditLog* audit) {
  if (db.query("SELECT name FROM upgrade_tasks WHERE name = 'camera_subnets_seed'").empty()) return {};
  std::vector<std::string> added, skipped;
  const CameraSubnets before = loadCameraSubnets(db);
  // 이미 camera_subnets 가 있으면(관리자가 둔 값 — 비운 목록 포함, 또는 다른 노드가 채워 복제된 값) 채우지 않고 표시만 지운다
  // (정확성 재리뷰 n4 — Standby 에 남은 표시가 나중 첫 승격 때 관리자가 비운 대역을 되돌리지 않게).
  if (!db::SettingsRepo(db).get(kKey)) {
    CameraSubnets after = before;
    for (const auto& c : db::CameraRepo(db).list()) {
      asio::error_code ec;
      auto a = asio::ip::make_address(c.host, ec);
      if (ec || reservedReason(a)) {
        skipped.push_back(c.host);
        continue;
      }
      if (a.is_v6() && a.to_v6().is_v4_mapped()) a = asio::ip::make_address_v4(asio::ip::v4_mapped, a.to_v6());
      auto n = net::normalizeCidr(a.to_string() + (a.is_v4() ? "/32" : "/128"));
      if (!n || std::find(after.subnets.begin(), after.subnets.end(), *n) != after.subnets.end()) continue;
      if (after.subnets.size() >= kMaxCameraSubnets) {
        skipped.push_back(c.host);
        continue;
      }
      after.subnets.push_back(*n);
      added.push_back(*n);
    }
    saveCameraSubnets(db, after);  // 채울 것이 없어도 남긴다 — 「한 번 끝」 을 복제 테이블에 적는다
    if (!added.empty()) {
      if (audit) {
        auth::AuditEvent e;
        e.action = "camera_subnets.change";
        e.category = "config";
        e.target = "camera_subnets";
        e.reason = "upgrade_seed";
        e.detail = {{"before", before}, {"after", after}};
        audit->write(e);
      }
    }
    nvr::log::json({{"level", "warn"},
                    {"event", "camera_subnets.upgrade_seed"},
                    {"added", added},
                    {"skipped_hosts", skipped},
                    {"hint", "기존 카메라 호스트로 카메라 대역을 채웠다 — PUT /api/v1/system/camera-subnets 로 실제 대역을 넣는다"}});
  }
  db.exec("DELETE FROM upgrade_tasks WHERE name = 'camera_subnets_seed'");
  return added;
}

CameraScope::CameraScope(db::Database& db, CameraScopeOptions opts) : db_(db), opts_(std::move(opts)) {}

std::optional<std::string> CameraScope::check(const std::string& host, int port) const {
  if (host.empty()) return "host 가 비었다";
  // IP 가 아니면 이름을 푼다 — 나온 주소가 모두 범위 안이어야 한다.
  std::vector<asio::ip::address> addrs;
  asio::error_code ec;
  if (auto a = asio::ip::make_address(host, ec); !ec) {
    addrs.push_back(a);
  } else {
    asio::io_context io;
    asio::ip::tcp::resolver r(io);
    auto res = r.resolve(host, "", ec);
    if (ec) return "주소를 풀 수 없다: " + host;
    for (const auto& e : res) addrs.push_back(e.endpoint().address());
    if (addrs.empty()) return "주소를 풀 수 없다: " + host;
  }
  const auto cfg = loadCameraSubnets(db_);
  net::NetFilterConfig allow{"allow", {}};
  for (const auto& s : cfg.subnets) allow.entries.push_back({s, ""});
  bool all_loopback = true;
  for (auto a : addrs) {
    const std::string ip = a.to_string();
    if (a.is_v6() && a.to_v6().is_v4_mapped()) a = asio::ip::make_address_v4(asio::ip::v4_mapped, a.to_v6());
    // 시험 카메라는 서버와 같은 루프백에 뜬다(서버 bind 가 127.0.0.1 이어도 연다).
    if (opts_.allow_loopback && a.is_loopback()) continue;
    if (std::find(opts_.self_addresses.begin(), opts_.self_addresses.end(), ip) != opts_.self_addresses.end())
      return "서버 자신의 주소다: " + ip;
    all_loopback = false;
    if (auto why = reservedReason(a)) return *why + ": " + ip;
    if (ownAddress(a)) return "서버 자신의 주소다: " + ip;
    if (cfg.subnets.empty()) return "카메라 대역(camera_subnets)이 비어 있다 — 멀티캐스트 검색만 허용한다";
    if (!net::netfilterAllows(allow, ip)) return "카메라 대역 밖이다: " + ip;
  }
  if (all_loopback || port == 0) return std::nullopt;
  if (std::find(std::begin(kCameraPorts), std::end(kCameraPorts), port) == std::end(kCameraPorts) &&
      std::find(cfg.ports.begin(), cfg.ports.end(), port) == cfg.ports.end())
    return "허용하지 않은 포트다: " + std::to_string(port);
  return std::nullopt;
}

std::optional<std::string> CameraScope::checkUrl(const std::string& url) const {
  auto u = parseUrl(url);
  if (!u) return "URL 이 아니다";
  return check(u->host, u->port);
}

}  // namespace nvr::server::onvif
