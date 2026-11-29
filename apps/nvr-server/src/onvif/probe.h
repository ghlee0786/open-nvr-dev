#pragma once
// 기능 조사(PRD R5.2 1~10단계). DB 를 모르는 순수 조사 — 저장은 OnvifManager 가 한다.
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "nvrcore/dto.h"
#include "onvif/soap.h"

namespace nvr::server::onvif {

// 장치 지문(R15) — 빈 값은 대조하지 않는다.
struct DeviceIdentity {
  std::string endpoint_ref, mac, serial, hardware_id;
};

struct ProbeTarget {
  std::string device_url;  // http(s)://host:port/onvif/device_service
  std::string username, password;
  SoapSecurity security;   // https 신뢰 규칙 · 인증 구성(V10)
  // 저장된 장치 지문. expected.endpoint_ref 가 있고 lookup_epr 이 있으면 인증 호출 전에 인증 없는 EPR(유니캐스트
  // WS-Discovery)을 대조하고, GetDeviceInformation · GetNetworkInterfaces 뒤에 시리얼 · HW ID · MAC 을 대조한다.
  // 다르면 나머지 단계를 부르지 않고 결과에 "identity_mismatch":{field, expected, got} 를 싣는다(R15 — 바뀐 장치에
  // 자격 증명을 보내지 않는다). lookup_epr 이 답을 못 얻으면(nullopt) EPR 은 대조하지 않는다.
  DeviceIdentity expected;
  std::function<std::optional<std::string>()> lookup_epr;
};

// 단계 이름(1~10): time · device · services · media · encoder_options · ptz · imaging · events · io · recording
// 진행 JSON: {"state":"running|done","steps":[{"step","name","status":"pending|running|ok|failed|skipped","error"?,"ms"?}],
//             "probe_state"?(끝났을 때)}
using ProgressFn = std::function<void(const nlohmann::json& progress)>;

// 결과는 cameras 열 이름 그대로의 필드(vendor · model · firmware · serial · hardware_id · mac · onvif_profiles · services ·
// capabilities · media_profiles · record_profile · live_profile · time_offset_ms · probe_state · probed_us)와 "steps".
// probe_state: media 단계가 실패하면 failed, 그 밖에 실패한 단계가 있으면 partial, 아니면 ok.
// 평문(http)으로 닿은 카메라가 GetServices · GetCapabilities 로 https device 주소를 알리면 그 뒤 호출은 https 로 하고
// 결과에 "onvif_url"(그 https 주소)을 싣는다(V10).
// 카메라가 알린 주소(GetServices · GetCapabilities XAddr · GetStreamUri · GetSnapshotUri)의 호스트가 닿은 device 주소의
// 호스트와 다르면 그 URI 를 버리고(조용히 고쳐 쓰지 않는다 — 자격 증명이 다른 호스트로 가지 않게, R15) 결과의
// "uri_rejected":[{kind, uri}] 에 남기며 그 단계의 error 는 "host_mismatch: …" 다.
// "identity_mismatch" · "uri_rejected" 는 cameras 열이 아니다 — 저장하는 쪽이 뺀다.
nlohmann::json probeDevice(const ProbeTarget& target, const ProgressFn& progress = {});

// 카메라 시각을 NTP 로(S9-04 권고 적용, POST /discovery/ntp): SetNTP(DHCP 끔 · 수동 서버 하나, ipv4 면 IPv4 아니면 DNS) →
// SetSystemDateAndTime(DateTimeType=NTP — DaylightSavings · TimeZone 은 카메라 값 그대로) → 시각을 다시 잰다.
// error: 빈 문자열(성공) · "auth"(카메라가 계정을 거부) · "rejected"(그 밖의 거부 · 미지원) · "unreachable"(연결 실패) · "not_applied"(SetNTP 를 받고도 GetNTP 에 그 서버가 없음 — NTP 만).
struct NtpResult {
  std::string error;
  int64_t offset_ms = 0;       // 바꾼 뒤 잰 카메라 시각 − 서버 시각(못 재면 0)
  std::string date_time_type;  // 바꾼 뒤 카메라가 알린 방식(못 읽으면 "NTP")
  bool verified = true;        // SetNTP 를 GetNTP 로 확인했나 — GetNTP 미구현(ActionNotSupported) 카메라는 false
};
NtpResult setCameraNtp(const ProbeTarget& target, const std::string& ntp_server, bool ipv4);

// 프로파일의 GOP(I-frame 간격 프레임 수)를 바꾼다(S9-04 권고 적용 · 되돌리기, POST /discovery/encoder). 카메라가 알린 미디어
// 서비스(닿은 호스트와 같은 것만)에서 인코더 설정을 읽어 GovLength 만 바꿔 그대로 돌려보낸다 — Media2 면
// GetVideoEncoderConfigurations → SetVideoEncoderConfiguration(GovLength 속성), 아니면 Media1 GetProfile →
// SetVideoEncoderConfiguration(코덱 하위 GovLength, ForcePersistence). 돌려주는 값은 NtpResult::error 와 같은 사유 코드.
std::string setCameraGov(const ProbeTarget& target, const std::string& profile, int gov);

// {녹화 토큰, 라이브 토큰}. 녹화 = 해상도(가로×세로) 최대 · 같으면 h265 > h264 · 그다음 fps 높은 것, 라이브 = 너비 ≤ 1280 중
// fps 가 kMinLiveFps 이상(모르면 이상으로 본다)인 것을 먼저, 그 안에서 같은 기준 최대 · 너비 ≤ 1280 이 없으면 녹화와 같은 것.
// 프로파일이 없으면 둘 다 "".
inline constexpr double kMinLiveFps = 10;
std::pair<std::string, std::string> selectProfiles(const std::vector<nvr::dto::MediaProfile>& profiles);

std::string deviceServiceUrl(const std::string& host, int port);

}  // namespace nvr::server::onvif
