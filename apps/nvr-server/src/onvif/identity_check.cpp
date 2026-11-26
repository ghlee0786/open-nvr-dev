#include "onvif/identity_check.h"

#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <ws2tcpip.h>
#endif

#include "nvrcore/time.h"
#include "onvif/discovery.h"

namespace nvr::server::onvif {

namespace {
constexpr int kEprLookupMs = 1500;
}

std::string normalizeMac(const std::string& mac) {
  std::string out;
  for (unsigned char c : mac)
    if (std::isxdigit(c)) out += static_cast<char>(std::tolower(c));
  return out;
}

std::optional<std::string> arpMac(const std::string& ipv4) {
#ifdef _WIN32
  IN_ADDR want{};
  if (inet_pton(AF_INET, ipv4.c_str(), &want) != 1) return std::nullopt;
  PMIB_IPNET_TABLE2 table = nullptr;
  if (GetIpNetTable2(AF_INET, &table) != NO_ERROR) return std::nullopt;
  std::optional<std::string> out;
  for (ULONG i = 0; i < table->NumEntries && !out; ++i) {
    const auto& r = table->Table[i];
    if (r.Address.Ipv4.sin_addr.S_un.S_addr != want.S_un.S_addr || r.PhysicalAddressLength != 6) continue;
    if (r.State == NlnsUnreachable || r.State == NlnsIncomplete) continue;
    std::string mac;
    for (ULONG k = 0; k < 6; ++k) {
      char b[3];
      std::snprintf(b, sizeof b, "%02x", r.PhysicalAddress[k]);
      mac += b;
    }
    if (mac != "000000000000") out = mac;
  }
  FreeMibTable(table);
  return out;
#else
  std::ifstream in("/proc/net/arp");
  std::string line;
  std::getline(in, line);  // 머리 줄
  while (std::getline(in, line)) {
    std::istringstream s(line);
    std::string ip, hw, flags, mac;
    s >> ip >> hw >> flags >> mac;
    if (ip == ipv4 && flags != "0x0" && normalizeMac(mac) != "000000000000") return normalizeMac(mac);
  }
  return std::nullopt;
#endif
}

ObservedIdentity lookupIdentity(const std::string& host, const StoredIdentity& want) {
  ObservedIdentity got;
  if (host.empty() || host.find_first_not_of("0123456789.") != std::string::npos) return got;  // IPv4 만
  if (!want.endpoint_ref.empty()) got.endpoint_ref = probeEndpointRef(host, kEprLookupMs);
  if (!want.mac.empty()) got.mac = arpMac(host);
  return got;
}

IdentityGate::IdentityGate(Options o) : o_(std::move(o)) {
  if (!o_.lookup) o_.lookup = lookupIdentity;
  if (!o_.now_us) o_.now_us = [] { return nvr::nowUs(); };
}

IdentityVerdict IdentityGate::check(const std::string& camera_id, const std::string& host, const StoredIdentity& want) {
  IdentityVerdict v;
  if (want.endpoint_ref.empty() && want.mac.empty()) return v;  // 견줄 지문이 없다
  {
    std::lock_guard lk(mu_);
    auto it = ok_until_.find(camera_id);
    if (it != ok_until_.end() && o_.now_us() < it->second) return v;
  }
  ObservedIdentity got;
  try {
    got = o_.lookup(host, want);  // 조회 실패(예외)는 얻지 못한 것과 같다 — 아래 Unverified
  } catch (const std::exception&) {
  }
  bool compared = false;
  if (!want.endpoint_ref.empty() && got.endpoint_ref) {
    compared = true;
    if (*got.endpoint_ref != want.endpoint_ref) {
      v.kind = IdentityVerdict::Kind::Mismatch;
      v.field = "endpoint_ref", v.expected = want.endpoint_ref, v.got = *got.endpoint_ref;
    }
  }
  // MAC 은 같으면 확인으로 치고, 달라도 불일치로 보지 않는다 — 저장값은 카메라가 알린 NIC(GetNetworkInterfaces)이고 ARP 는
  // 이 PC 가 본 값이라 다중 NIC · 무선 브리지(ARP NAT) 같은 정상 카메라에서도 다르다(리뷰 ed99 A1). 막는 것은 EPR 불일치뿐이다.
  if (v.kind == IdentityVerdict::Kind::Ok && !want.mac.empty() && got.mac && normalizeMac(*got.mac) == normalizeMac(want.mac))
    compared = true;
  std::lock_guard lk(mu_);
  const int64_t now = o_.now_us();
  if (v.kind == IdentityVerdict::Kind::Mismatch) {
    ok_until_.erase(camera_id);
  } else if (compared) {
    ok_until_[camera_id] = now + o_.cache_us;
  } else {
    v.kind = IdentityVerdict::Kind::Unverified;
    auto it = reported_at_.find(camera_id);
    v.report = it == reported_at_.end() || now - it->second >= o_.report_every_us;
    if (v.report) reported_at_[camera_id] = now;
  }
  return v;
}

void IdentityGate::forget(const std::string& camera_id) {
  std::lock_guard lk(mu_);
  ok_until_.erase(camera_id);
}

}  // namespace nvr::server::onvif
