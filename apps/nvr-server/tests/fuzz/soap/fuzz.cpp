// ONVIF SOAP 응답 파서들(PRD R23) — 카메라가 보내는 HTTP 본문. 운영 경로(SoapClient::call)와 같이 1 MiB ·
// XML 깊이 · 요소 상한을 먼저 보고, 통과한 본문만 Fault · 응답 파서에 넘긴다.
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "onvif/parsers.h"
#include "onvif/soap.h"

using namespace nvr::server::onvif;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  if (size > kMaxSoapBytes) return 0;
  const std::string_view xml(reinterpret_cast<const char*>(data), size);
  if (!withinXmlLimits(xml)) return 0;
  (void)parseFault(xml);
  (void)parseSystemDateAndTime(xml);
  (void)parseDeviceInformation(xml);
  (void)parseHostname(xml);
  (void)parseNetworkInterfaces(xml);
  (void)profilesFromScopes(parseScopes(xml));
  if (auto s = parseServices(xml)) (void)estimateProfiles(s->urls);
  if (auto s = parseCapabilities(xml)) (void)estimateProfiles(s->urls);
  (void)parseMedia2Profiles(xml);
  (void)parseMedia1Profiles(xml);
  (void)parseMediaUri(xml);
  (void)parseVideoEncoderOptions(xml);
  (void)parsePtzNodes(xml);
  (void)parsePtzConfigurations(xml);
  (void)parsePtzPresets(xml);
  (void)parseImagingOptions(xml);
  (void)parseImagingSettings(xml);
  (void)parseEventTopics(xml);
  (void)parseIoTokens(xml);
  (void)parseDigitalInputs(xml);
  (void)parseRelayOutputs(xml);
  return 0;
}
