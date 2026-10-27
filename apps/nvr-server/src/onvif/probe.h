#pragma once
// 기능 조사(PRD R5.2 1~10단계). DB 를 모르는 순수 조사 — 저장은 OnvifManager 가 한다.
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "nvrcore/dto.h"
#include "onvif/soap.h"

namespace nvr::server::onvif {

struct ProbeTarget {
  std::string device_url;  // http(s)://host:port/onvif/device_service
  std::string username, password;
  SoapSecurity security;   // https 신뢰 규칙 · 인증 구성(V10)
};

// 단계 이름(1~10): time · device · services · media · encoder_options · ptz · imaging · events · io · recording
// 진행 JSON: {"state":"running|done","steps":[{"step","name","status":"pending|running|ok|failed|skipped","error"?}],
//             "probe_state"?(끝났을 때)}
using ProgressFn = std::function<void(const nlohmann::json& progress)>;

// 결과는 cameras 열 이름 그대로의 필드(vendor · model · firmware · serial · hardware_id · mac · onvif_profiles · services ·
// capabilities · media_profiles · record_profile · live_profile · time_offset_ms · probe_state · probed_us)와 "steps".
// probe_state: media 단계가 실패하면 failed, 그 밖에 실패한 단계가 있으면 partial, 아니면 ok.
// 평문(http)으로 닿은 카메라가 GetServices · GetCapabilities 로 https device 주소를 알리면 그 뒤 호출은 https 로 하고
// 결과에 "onvif_url"(그 https 주소)을 싣는다(V10).
nlohmann::json probeDevice(const ProbeTarget& target, const ProgressFn& progress = {});

// {녹화 토큰, 라이브 토큰}. 녹화 = 해상도(가로×세로) 최대 · 같으면 h265 > h264 · 그다음 fps 높은 것, 라이브 = 너비 ≤ 1280 중
// fps 가 kMinLiveFps 이상(모르면 이상으로 본다)인 것을 먼저, 그 안에서 같은 기준 최대 · 너비 ≤ 1280 이 없으면 녹화와 같은 것.
// 프로파일이 없으면 둘 다 "".
inline constexpr double kMinLiveFps = 10;
std::pair<std::string, std::string> selectProfiles(const std::vector<nvr::dto::MediaProfile>& profiles);

std::string deviceServiceUrl(const std::string& host, int port);

}  // namespace nvr::server::onvif
