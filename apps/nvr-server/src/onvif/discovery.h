#pragma once
// WS-Discovery(PRD R5.1): UDP 멀티캐스트 239.255.255.250:3702 로 Probe 를 보내고 ProbeMatch 를 모은다.
// 개발 판은 설정 onvif.discovery 로 멀티캐스트를 끄고 유니캐스트 대상(시뮬레이터)에만 보낼 수 있다.
#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace nvr {
class Edition;
}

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
// Scopes 중 onvif://www.onvif.org/<kind>/… 의 값(URL 디코딩)을 차례대로 — 조사 결과의 location 으로 지역을 제안할 때(U-054).
std::vector<std::string> scopeValues(const std::vector<std::string>& scopes, std::string_view kind);
// Scopes 는 공백을 다듬은 본문 4 KiB 안에서 끝나는 것까지만 남긴다.
std::vector<DiscoveredDevice> parseProbeMatches(std::string_view xml, const std::string& from_ip);
// 스캔 결과(키: EPR, 없으면 IP)에 d 를 더한다. 같은 키는 처음 것을 남기고, 장치 상한이 차면 새 장치는 버린다.
void addDiscovered(std::map<std::string, DiscoveredDevice>& found, DiscoveredDevice d);

// Probe 를 보낼 곳(설정 onvif.discovery). 기본값은 멀티캐스트만이다.
struct DiscoveryOptions {
  bool multicast = true;
  // "IPv4[:포트]"(포트를 빼면 3702) — 멀티캐스트와 같은 Probe 를 이 주소로도 보낸다.
  std::vector<std::string> targets;
  // 루프백 카메라(시뮬레이터 · 시험 카메라)를 카메라 대역 검사 없이 받는다(onvif/camera_scope.h, 개발 판 시험용).
  bool allow_loopback = false;
  // 비지 않으면 이 IPv4(서버 NIC 주소 — S8-03 검색 위치)로 묶고 멀티캐스트도 이 인터페이스로 보낸다.
  std::string interface_ipv4;
};
// 설정 파일의 "onvif" 값(없으면 null)에서 discovery 를 읽는다. 형식이 틀리거나, 설치판(ed)에서 onvif.discovery 를
// 쓰면 std::runtime_error — 멀티캐스트를 끄는 것은 실제 LAN 카메라와 섞이지 않게 하려는 개발 · 시험용이다.
DiscoveryOptions parseDiscoveryOptions(const nlohmann::json& onvif, const nvr::Edition& ed);

// ProbeMatches 머리의 RelatesTo(응답이 가리키는 Probe 의 MessageID). 없거나 XML 이 틀리면 빈 문자열.
std::string probeMatchRelatesTo(std::string_view xml);
// 카메라 하나에 유니캐스트 Probe(인증 없음 — 재연결 앞 장치 대조, R15 ③). target 은 "IPv4[:포트]". 보낸 MessageID 를
// RelatesTo 로 가진 그 주소의 ProbeMatch 를 받는 즉시 EPR 을 돌려준다(남은 시간을 기다리지 않는다). 없으면 nullopt.
std::optional<std::string> probeEndpointRef(const std::string& target, int timeout_ms);

// 1초 간격으로 Probe 를 2회 보내고 timeout_ms 동안 모은다(addDiscovered). 네트워크 오류는 빈 결과로 끝낸다.
// opts.multicast 면 멀티캐스트 그룹으로, 그리고 opts.targets 마다 유니캐스트로 같은 Probe 를 보낸다.
std::vector<DiscoveredDevice> discover(int timeout_ms = 3000, const DiscoveryOptions& opts = {});

}  // namespace nvr::server::onvif
