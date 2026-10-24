#pragma once
// WS-Discovery(PRD R5.1): UDP 멀티캐스트 239.255.255.250:3702 로 Probe 를 보내고 ProbeMatch 를 모은다.
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace nvr::server::onvif {

// Probe 마다 Types 하나 — 두 Types 를 한 Probe 에 넣으면 둘 다 가진 장치만 답하므로 따로 보낸다.
inline constexpr const char* kProbeTypes[] = {"dn:NetworkVideoTransmitter", "tds:Device"};

struct DiscoveredDevice {
  std::string endpoint_ref;  // EndpointReference/Address(예 "urn:uuid:…")
  std::string ip;            // 응답을 보낸 주소
  std::vector<std::string> xaddrs, types, scopes;
  // Scopes 의 onvif://www.onvif.org/<name|hardware|location>/… 를 URL 디코딩한 값(여럿이면 " " 로 잇는다)
  std::string name, hardware, location;
  std::vector<std::string> profiles;  // S/T/G/M
};
// {"endpoint_ref","ip","xaddrs","types","scopes","name","hardware","location","profiles"}
void to_json(nlohmann::json& j, const DiscoveredDevice& d);

// WS-Discovery 상한(PRD R23): 스캔 하나에 장치 1,024개 · 장치당 XAddrs 10개 · Scopes 4 KiB. 넘는 것은 버린다.
// 메시지 XML 의 깊이 · 요소 수는 SOAP 상한(soap.h)을 따르고, 넘으면 그 메시지를 버린다.
inline constexpr size_t kMaxDiscoveredDevices = 1024;
inline constexpr size_t kMaxDiscoveryXAddrs = 10;
inline constexpr size_t kMaxDiscoveryScopesBytes = 4 * 1024;

// message_id 는 "uuid:<UUID>"
std::string buildProbe(std::string_view types, std::string_view message_id);
// Scopes 는 공백을 다듬은 본문 4 KiB 안에서 끝나는 것까지만 남긴다.
std::vector<DiscoveredDevice> parseProbeMatches(std::string_view xml, const std::string& from_ip);
// 스캔 결과(키: EPR, 없으면 IP)에 d 를 더한다. 같은 키는 처음 것을 남기고, 장치 상한이 차면 새 장치는 버린다.
void addDiscovered(std::map<std::string, DiscoveredDevice>& found, DiscoveredDevice d);

// 1초 간격으로 Probe 를 2회 보내고 timeout_ms 동안 모은다(addDiscovered). 네트워크 오류는 빈 결과로 끝낸다.
std::vector<DiscoveredDevice> discover(int timeout_ms = 3000);

}  // namespace nvr::server::onvif
