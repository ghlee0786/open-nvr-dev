// WS-Discovery ProbeMatch(parseProbeMatches, PRD R23) — 같은 망의 아무 장치나 보내는 UDP 데이터그램(64 KiB 이하).
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <string_view>

#include "onvif/discovery.h"

using namespace nvr::server::onvif;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size > 65535) return 0;
  std::map<std::string, DiscoveredDevice> found;
  for (auto& d : parseProbeMatches(std::string_view(reinterpret_cast<const char*>(data), size), "192.0.2.1")) {
    if (d.xaddrs.size() > kMaxDiscoveryXAddrs) std::abort();
    size_t scopes = 0;
    for (const auto& s : d.scopes) scopes += s.size();
    if (scopes > kMaxDiscoveryScopesBytes) std::abort();
    // dump 는 하지 않는다 — 장치가 보낸 잘못된 UTF-8 은 nlohmann::json::dump 가 예외로 알리는 것이 정상 동작이다.
    nlohmann::json j = d;
    addDiscovered(found, std::move(d));
  }
  if (found.size() > kMaxDiscoveredDevices) std::abort();
  return 0;
}
