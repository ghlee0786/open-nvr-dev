#pragma once
// ONVIF 응답 파서(PRD R5.2). 입력은 SOAP 응답 봉투 전체이고, 요소는 접두사와 무관하게 로컬 이름으로 찾는다.
// 형식이 깨졌거나 기대한 응답 요소가 없으면 nullopt(목록 파서는 빈 결과)를 돌려준다.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

#include "nvrcore/dto.h"

namespace nvr::server::onvif {

// GetSystemDateAndTime → 카메라 UTC 시각(마이크로초)
std::optional<int64_t> parseSystemDateAndTime(std::string_view xml);

struct DeviceInfo {
  std::string manufacturer, model, firmware, serial, hardware_id;
};
std::optional<DeviceInfo> parseDeviceInformation(std::string_view xml);
std::optional<std::string> parseHostname(std::string_view xml);
// [{"token","name","enabled","mac","ipv4"}]
nlohmann::json parseNetworkInterfaces(std::string_view xml);
// ScopeItem 문자열 목록
std::vector<std::string> parseScopes(std::string_view xml);
// Scope URI 에서 "Profile/<x>" 를 S/T/G/M 으로(Profile/Streaming = S)
std::vector<std::string> profilesFromScopes(const std::vector<std::string>& scopes);

struct ServicesInfo {
  nlohmann::json urls = nlohmann::json::object();          // {"device":url,"media":url,"media2":url,…} (PRD R5.3 services)
  nlohmann::json versions = nlohmann::json::object();      // {"media2":"2.60",…}
  nlohmann::json capabilities = nlohmann::json::object();  // 서비스별 Capabilities 요소를 JSON 으로
};
// GetServices(IncludeCapability=true)
std::optional<ServicesInfo> parseServices(std::string_view xml);
// GetCapabilities(GetServices 를 못 쓰는 카메라용) — media2 는 알 수 없다
std::optional<ServicesInfo> parseCapabilities(std::string_view xml);
// 서비스 유무로 S/T/G/M 추정
std::vector<std::string> estimateProfiles(const nlohmann::json& service_urls);

struct ProfileInfo {
  nvr::dto::MediaProfile profile;  // rtsp_uri · snapshot_uri 는 비어 있다(GetStreamUri · GetSnapshotUri 로 채운다)
  std::string video_source_token;
  std::string video_source_config_token;  // VideoSourceConfiguration 의 token — 인코더 인스턴스 조회의 ConfigurationToken
};
// Media2 GetProfiles(tr2:Profiles/Configurations/VideoEncoder)
std::optional<std::vector<ProfileInfo>> parseMedia2Profiles(std::string_view xml);
// Media1 GetProfiles(trt:Profiles/VideoEncoderConfiguration)
std::optional<std::vector<ProfileInfo>> parseMedia1Profiles(std::string_view xml);
// GetStreamUri · GetSnapshotUri(Media1 MediaUri/Uri · Media2 Uri 둘 다)
std::optional<std::string> parseMediaUri(std::string_view xml);

// GetVideoEncoderConfigurationOptions(Media1 · Media2) →
// [{"encoding","resolutions":[[w,h]…],"gov_min","gov_max","fps_min","fps_max","bitrate_min","bitrate_max","profiles":[…]}]
nlohmann::json parseVideoEncoderOptions(std::string_view xml);
// GetVideoEncoderInstances(Media2 Info/Total) · GetGuaranteedNumberOfVideoEncoderInstances(Media1 TotalNumber) →
// 인코더 인스턴스 수. capabilities.encoder_instances 에 참고로만 둔다 — RTSP 세션 한도가 아니다(R20.2).
std::optional<int> parseVideoEncoderInstances(std::string_view xml);

// PTZ GetNodes → [{"token","name","spaces":[…],"max_presets","home_supported"}]
nlohmann::json parsePtzNodes(std::string_view xml);
// PTZ GetConfigurations → [{"token","name","node_token"}]
nlohmann::json parsePtzConfigurations(std::string_view xml);
// PTZ GetPresets → [{"token","name"}]
nlohmann::json parsePtzPresets(std::string_view xml);

// Imaging GetOptions → {"brightness":{"min","max"},…,"ir_cut_modes":[…],"wdr_modes":[…],"wdr_level":{…},"backlight_modes":[…]}
std::optional<nlohmann::json> parseImagingOptions(std::string_view xml);
// Imaging GetImagingSettings → {"brightness","color_saturation","contrast","sharpness","ir_cut","wdr_mode","wdr_level","backlight"}
std::optional<nlohmann::json> parseImagingSettings(std::string_view xml);

// GetEventProperties → "RuleEngine/CellMotionDetector/Motion" 꼴 토픽 경로(접두사 없이 로컬 이름을 "/" 로 잇는다)
std::optional<std::vector<std::string>> parseEventTopics(std::string_view xml);

// Events GetServiceCapabilities → {"ws_pullpoint":bool,"max_pullpoints":int}(R5.4 — capabilities.events 에 넣는다)
std::optional<nlohmann::json> parseEventServiceCapabilities(std::string_view xml);

// PullPoint 구독(R5.4). CreatePullPointSubscription · Renew 응답 둘 다 이 꼴로 읽는다(Renew 는 address 가 비어 있다).
struct PullPointSubscription {
  std::string address;               // SubscriptionReference/Address — 카메라가 알린 그대로(wsa:To 로 되돌려 보낸다)
  std::string reference_parameters;  // ReferenceParameters 의 자식들(XML, 접두사 선언 포함) — 요청 헤더에 그대로 싣는다
  std::optional<int64_t> current_us, termination_us;  // 카메라 시계
};
std::optional<PullPointSubscription> parseCreatePullPointSubscription(std::string_view xml);
std::optional<PullPointSubscription> parseRenew(std::string_view xml);

struct NotificationInfo {
  std::string topic;               // "RuleEngine/CellMotionDetector/Motion" 꼴(parseEventTopics 와 같은 모양)
  std::optional<int64_t> utc_us;   // Message@UtcTime(카메라 시계)
  std::string property_operation;  // Initialized · Changed · Deleted(없으면 "")
  nlohmann::json source = nlohmann::json::object(), data = nlohmann::json::object();  // SimpleItem Name → Value
};
// PullMessages 응답. 응답 요소가 없으면 nullopt, 알림이 없으면 빈 목록.
std::optional<std::vector<NotificationInfo>> parsePullMessages(std::string_view xml);

// DeviceIO GetVideoSources · GetAudioSources → 토큰 목록
std::vector<std::string> parseIoTokens(std::string_view xml);
// DeviceIO GetDigitalInputs → [{"token","idle_state"}]
nlohmann::json parseDigitalInputs(std::string_view xml);
// DeviceIO GetRelayOutputs → [{"token","mode","idle_state","delay"}]
nlohmann::json parseRelayOutputs(std::string_view xml);

}  // namespace nvr::server::onvif
