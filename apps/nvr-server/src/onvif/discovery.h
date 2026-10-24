#pragma once
// WS-Discovery(PRD R5.1): UDP 멀티캐스트 239.255.255.250:3702 로 Probe 를 보내고 ProbeMatch 를 모은다.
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

// message_id 는 "uuid:<UUID>"
std::string buildProbe(std::string_view types, std::string_view message_id);
std::vector<DiscoveredDevice> parseProbeMatches(std::string_view xml, const std::string& from_ip);

// 1초 간격으로 Probe 를 2회 보내고 timeout_ms 동안 모은다. 같은 EPR(없으면 IP)은 하나로 합친다.
// 네트워크 오류는 빈 결과로 끝낸다.
std::vector<DiscoveredDevice> discover(int timeout_ms = 3000);

}  // namespace nvr::server::onvif
