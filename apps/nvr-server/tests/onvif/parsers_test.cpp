#include <gtest/gtest.h>

#include <algorithm>

#include "nvrcore/time.h"
#include "onvif/parsers.h"
#include "samples.h"

using namespace nvr::server::onvif;
using nlohmann::json;
using onvif_test::sample;

namespace {

bool has(const std::vector<std::string>& v, const std::string& s) { return std::find(v.begin(), v.end(), s) != v.end(); }

}  // namespace

TEST(OnvifParsers, SystemDateAndTime) {
  auto hik = parseSystemDateAndTime(sample("hikvision/tds_GetSystemDateAndTime.xml"));
  ASSERT_TRUE(hik);
  EXPECT_EQ(nvr::isoUtc(*hik), "2026-10-23T08:15:30.000000Z");  // LocalDateTime(17시)이 아니라 UTC
  auto dh = parseSystemDateAndTime(sample("dahua/tds_GetSystemDateAndTime.xml"));
  ASSERT_TRUE(dh);
  EXPECT_EQ(nvr::isoUtc(*dh), "2026-02-28T23:59:58.000000Z");
  auto ax = parseSystemDateAndTime(sample("axis/tds_GetSystemDateAndTime.xml"));
  ASSERT_TRUE(ax);
  EXPECT_EQ(nvr::isoUtc(*ax), "2026-10-23T12:00:05.000000Z");
  EXPECT_FALSE(parseSystemDateAndTime(sample("hikvision/tds_GetHostname.xml")));
}

TEST(OnvifParsers, DeviceInformationAllVendors) {
  auto hik = parseDeviceInformation(sample("hikvision/tds_GetDeviceInformation.xml"));
  ASSERT_TRUE(hik);
  EXPECT_EQ(hik->manufacturer, "HIKVISION");
  EXPECT_EQ(hik->model, "DS-2DE4A425IWG-E");
  EXPECT_EQ(hik->firmware, "V5.7.3 build 220112");
  EXPECT_EQ(hik->serial, "DS-2DE4A425IWG-E20220301AAWRJ12345678");
  EXPECT_EQ(hik->hardware_id, "88");

  auto dh = parseDeviceInformation(sample("dahua/tds_GetDeviceInformation.xml"));
  ASSERT_TRUE(dh);
  EXPECT_EQ(dh->manufacturer, "Dahua");
  EXPECT_EQ(dh->model, "IPC-HDW5442TM-AS");
  EXPECT_EQ(dh->firmware, "2.800.0000000.25.R, Build Date 2021-08-10");
  EXPECT_EQ(dh->serial, "6J0A1B2PAZ12345");

  // Axis 형 — 응답 요소가 접두사 없는 기본 네임스페이스
  auto ax = parseDeviceInformation(sample("axis/tds_GetDeviceInformation.xml"));
  ASSERT_TRUE(ax);
  EXPECT_EQ(ax->manufacturer, "AXIS");
  EXPECT_EQ(ax->model, "P1375");
  EXPECT_EQ(ax->firmware, "10.12.153");
  EXPECT_EQ(ax->serial, "ACCC8E123456");
  EXPECT_EQ(ax->hardware_id, "7D1");

  EXPECT_FALSE(parseDeviceInformation(sample("hikvision/tds_GetHostname.xml")));
  EXPECT_FALSE(parseDeviceInformation("<broken"));
}

TEST(OnvifParsers, HostnameAndNetworkInterfaces) {
  EXPECT_EQ(parseHostname(sample("hikvision/tds_GetHostname.xml")).value_or(""), "IPDome-Lobby");
  EXPECT_EQ(parseHostname(sample("dahua/tds_GetHostname.xml")).value_or(""), "IPC");

  auto hik = parseNetworkInterfaces(sample("hikvision/tds_GetNetworkInterfaces.xml"));
  ASSERT_EQ(hik.size(), 1u);
  EXPECT_EQ(hik[0]["token"], "eth0");
  EXPECT_EQ(hik[0]["mac"], "44:19:B6:12:34:56");
  EXPECT_EQ(hik[0]["ipv4"], "192.168.1.64");
  EXPECT_EQ(hik[0]["enabled"], true);

  auto dh = parseNetworkInterfaces(sample("dahua/tds_GetNetworkInterfaces.xml"));
  ASSERT_EQ(dh.size(), 2u);
  EXPECT_EQ(dh[0]["enabled"], false);
  EXPECT_EQ(dh[1]["mac"], "3C:EF:8C:A1:B2:C3");
  EXPECT_EQ(dh[1]["ipv4"], "192.168.1.108");  // FromDHCP
}

TEST(OnvifParsers, ScopesAndProfiles) {
  auto hik = parseScopes(sample("hikvision/tds_GetScopes.xml"));
  EXPECT_EQ(hik.size(), 8u);
  EXPECT_TRUE(has(hik, "onvif://www.onvif.org/name/HIKVISION%20DS-2DE4A425IWG-E"));
  EXPECT_EQ(profilesFromScopes(hik), (std::vector<std::string>{"S", "T", "G"}));
  EXPECT_EQ(profilesFromScopes(parseScopes(sample("dahua/tds_GetScopes.xml"))), std::vector<std::string>{"S"});
  EXPECT_EQ(profilesFromScopes(parseScopes(sample("axis/tds_GetScopes.xml"))),
            (std::vector<std::string>{"S", "T", "G", "M"}));
}

TEST(OnvifParsers, GetServicesWithCapabilities) {
  auto hik = parseServices(sample("hikvision/tds_GetServices.xml"));
  ASSERT_TRUE(hik);
  EXPECT_EQ(hik->urls.size(), 11u);
  EXPECT_EQ(hik->urls["device"], "http://192.168.1.64/onvif/device_service");
  EXPECT_EQ(hik->urls["media"], "http://192.168.1.64/onvif/Media");
  EXPECT_EQ(hik->urls["media2"], "http://192.168.1.64/onvif/Media2");
  EXPECT_EQ(hik->urls["ptz"], "http://192.168.1.64/onvif/PTZ");
  EXPECT_EQ(hik->urls["deviceio"], "http://192.168.1.64/onvif/DeviceIO");
  EXPECT_EQ(hik->urls["replay"], "http://192.168.1.64/onvif/Replay");
  EXPECT_EQ(hik->versions["media2"], "20.6");
  EXPECT_EQ(hik->capabilities["media2"]["SnapshotUri"], "true");
  EXPECT_EQ(hik->capabilities["media2"]["ProfileCapabilities"]["MaximumNumberOfProfiles"], "10");
  EXPECT_EQ(hik->capabilities["device"]["Security"]["HttpDigest"], "true");
  EXPECT_EQ(estimateProfiles(hik->urls), (std::vector<std::string>{"S", "T", "G", "M"}));

  auto dh = parseServices(sample("dahua/tds_GetServices.xml"));
  ASSERT_TRUE(dh);
  EXPECT_FALSE(dh->urls.contains("media2"));
  EXPECT_FALSE(dh->urls.contains("ptz"));
  EXPECT_EQ(dh->urls["media"], "http://192.168.1.108/onvif/media_service");
  EXPECT_EQ(dh->capabilities["media"]["StreamingCapabilities"]["RTP_RTSP_TCP"], "true");
  EXPECT_EQ(estimateProfiles(dh->urls), std::vector<std::string>{"S"});

  auto ax = parseServices(sample("axis/tds_GetServices.xml"));
  ASSERT_TRUE(ax);
  EXPECT_EQ(ax->urls["media2"], "http://192.168.0.90/onvif/services");
  EXPECT_EQ(ax->versions["device"], "21.12");
  EXPECT_EQ(ax->capabilities["media2"]["Rotation"], "true");
  EXPECT_EQ(estimateProfiles(ax->urls), (std::vector<std::string>{"S", "T", "G", "M"}));
}

TEST(OnvifParsers, GetCapabilitiesFallback) {
  auto c = parseCapabilities(sample("hikvision/tds_GetCapabilities.xml"));
  ASSERT_TRUE(c);
  EXPECT_EQ(c->urls["media"], "http://192.168.1.64/onvif/Media");
  EXPECT_EQ(c->urls["ptz"], "http://192.168.1.64/onvif/PTZ");
  EXPECT_EQ(c->urls["deviceio"], "http://192.168.1.64/onvif/DeviceIO");  // Extension 아래
  EXPECT_EQ(c->urls["recording"], "http://192.168.1.64/onvif/Recording");
  EXPECT_EQ(c->urls["search"], "http://192.168.1.64/onvif/SearchRecording");
  EXPECT_FALSE(c->urls.contains("media2"));
  EXPECT_EQ(c->capabilities["media"]["StreamingCapabilities"]["RTP_TCP"], "true");
  EXPECT_FALSE(parseCapabilities(sample("hikvision/tds_GetServices.xml")));
}

TEST(OnvifParsers, Media2Profiles) {
  auto hik = parseMedia2Profiles(sample("hikvision/tr2_GetProfiles.xml"));
  ASSERT_TRUE(hik);
  ASSERT_EQ(hik->size(), 3u);
  const auto& p1 = (*hik)[0];
  EXPECT_EQ(p1.profile.token, "Profile_1");
  EXPECT_EQ(p1.profile.name, "mainStream");
  EXPECT_EQ(p1.profile.codec, "h265");
  EXPECT_EQ(p1.profile.width, 2560);
  EXPECT_EQ(p1.profile.height, 1440);
  EXPECT_EQ(p1.profile.fps, 25);
  EXPECT_EQ(p1.profile.bitrate_kbps, 4096);
  EXPECT_EQ(p1.profile.gov, 50);
  EXPECT_EQ(p1.video_source_token, "VideoSource_1");
  EXPECT_EQ((*hik)[1].profile.codec, "h264");
  EXPECT_EQ((*hik)[1].profile.width, 640);
  EXPECT_EQ((*hik)[2].profile.token, "Profile_3");
  EXPECT_EQ((*hik)[2].profile.width, 1280);

  auto ax = parseMedia2Profiles(sample("axis/tr2_GetProfiles.xml"));
  ASSERT_TRUE(ax);
  ASSERT_EQ(ax->size(), 2u);
  EXPECT_EQ((*ax)[0].profile.token, "profile_1_h264");
  EXPECT_EQ((*ax)[0].profile.codec, "h264");
  EXPECT_EQ((*ax)[1].profile.codec, "h265");
  EXPECT_EQ((*ax)[1].profile.width, 1920);
  EXPECT_EQ((*ax)[1].profile.fps, 30);
  EXPECT_EQ((*ax)[1].profile.gov, 32);
  EXPECT_EQ((*ax)[1].video_source_token, "0");
}

TEST(OnvifParsers, Media1Profiles) {
  auto hik = parseMedia1Profiles(sample("hikvision/trt_GetProfiles.xml"));
  ASSERT_TRUE(hik);
  ASSERT_EQ(hik->size(), 3u);
  EXPECT_EQ((*hik)[0].profile.token, "Profile_1");
  EXPECT_EQ((*hik)[0].profile.codec, "h264");
  EXPECT_EQ((*hik)[0].profile.width, 2560);
  EXPECT_EQ((*hik)[0].profile.gov, 50);  // H264/GovLength
  EXPECT_EQ((*hik)[0].video_source_token, "VideoSource_1");

  auto dh = parseMedia1Profiles(sample("dahua/trt_GetProfiles.xml"));
  ASSERT_TRUE(dh);
  ASSERT_EQ(dh->size(), 2u);
  const auto& sub = (*dh)[1].profile;
  EXPECT_EQ(sub.token, "MediaProfile00001");
  EXPECT_EQ(sub.name, "MediaProfile_Channel1_SubStream1");
  EXPECT_EQ(sub.width, 704);
  EXPECT_EQ(sub.height, 576);
  EXPECT_EQ(sub.fps, 15);
  EXPECT_EQ(sub.bitrate_kbps, 512);
  EXPECT_EQ(sub.gov, 30);
  EXPECT_EQ((*dh)[1].video_source_token, "00000");

  EXPECT_FALSE(parseMedia1Profiles(sample("hikvision/tds_GetScopes.xml")));
}

TEST(OnvifParsers, StreamAndSnapshotUri) {
  EXPECT_EQ(parseMediaUri(sample("hikvision/tr2_GetStreamUri.xml")).value_or(""),
            "rtsp://192.168.1.64:554/Streaming/Channels/101?transportmode=unicast&profile=Profile_1");
  EXPECT_EQ(parseMediaUri(sample("hikvision/tr2_GetSnapshotUri.xml")).value_or(""),
            "http://192.168.1.64/onvif-http/snapshot?Profile_1");
  EXPECT_EQ(parseMediaUri(sample("dahua/trt_GetStreamUri.xml")).value_or(""),
            "rtsp://192.168.1.108:554/cam/realmonitor?channel=1&subtype=0&unicast=true&proto=Onvif");
  EXPECT_EQ(parseMediaUri(sample("dahua/trt_GetSnapshotUri.xml")).value_or(""),
            "http://192.168.1.108/onvifsnapshot/media_service/snapshot?channel=1&subtype=0");
  EXPECT_EQ(parseMediaUri(sample("axis/tr2_GetStreamUri.xml")).value_or(""),
            "rtsp://192.168.0.90/onvif-media/media.amp?profile=profile_1_h264&sessiontimeout=60&streamtype=unicast");
  EXPECT_FALSE(parseMediaUri(sample("hikvision/tds_GetScopes.xml")));
}

TEST(OnvifParsers, VideoEncoderOptionsMedia2AndMedia1) {
  auto hik = parseVideoEncoderOptions(sample("hikvision/tr2_GetVideoEncoderConfigurationOptions.xml"));
  ASSERT_EQ(hik.size(), 2u);
  EXPECT_EQ(hik[0]["encoding"], "h265");
  EXPECT_EQ(hik[0]["gov_min"], 1);
  EXPECT_EQ(hik[0]["gov_max"], 400);
  EXPECT_EQ(hik[0]["fps_min"], 1);
  EXPECT_EQ(hik[0]["fps_max"], 25);
  EXPECT_EQ(hik[0]["bitrate_min"], 32);
  EXPECT_EQ(hik[0]["bitrate_max"], 16384);
  EXPECT_EQ(hik[0]["resolutions"], json::parse("[[2560,1440],[1920,1080],[1280,720]]"));
  EXPECT_EQ(hik[1]["profiles"], json::parse(R"(["Baseline","Main","High"])"));

  auto dh = parseVideoEncoderOptions(sample("dahua/trt_GetVideoEncoderConfigurationOptions.xml"));
  ASSERT_EQ(dh.size(), 2u);
  EXPECT_EQ(dh[0]["encoding"], "mjpeg");
  EXPECT_EQ(dh[0]["bitrate_max"], 12288);
  const auto& h264 = dh[1];
  EXPECT_EQ(h264["encoding"], "h264");
  EXPECT_EQ(h264["resolutions"].size(), 4u);
  EXPECT_EQ(h264["gov_max"], 150);
  EXPECT_EQ(h264["fps_max"], 20);
  EXPECT_EQ(h264["bitrate_min"], 32);
  EXPECT_EQ(h264["bitrate_max"], 10240);
  EXPECT_EQ(h264["profiles"], json::parse(R"(["Baseline","Main","High"])"));
}

// 인코더 인스턴스 수(참고용, R20.2) — Media2 Info/Total · Media1 TotalNumber. 인스턴스 조회의 ConfigurationToken 은
// VideoSourceConfiguration 의 token 이다(SourceToken 이 아니다).
TEST(OnvifParsers, VideoEncoderInstancesMedia2AndMedia1) {
  EXPECT_EQ(parseVideoEncoderInstances(sample("hikvision/tr2_GetVideoEncoderInstances.xml")), 3);
  EXPECT_EQ(parseVideoEncoderInstances(sample("dahua/trt_GetGuaranteedNumberOfVideoEncoderInstances.xml")), 4);
  EXPECT_FALSE(parseVideoEncoderInstances(sample("hikvision/tr2_GetVideoEncoderConfigurationOptions.xml")));
  EXPECT_FALSE(parseVideoEncoderInstances("<not xml"));

  auto hik = parseMedia2Profiles(sample("hikvision/tr2_GetProfiles.xml"));
  ASSERT_TRUE(hik && !hik->empty());
  EXPECT_EQ((*hik)[0].video_source_config_token, "VideoSourceToken");
  EXPECT_EQ((*hik)[0].video_source_token, "VideoSource_1");
  auto dh = parseMedia1Profiles(sample("dahua/trt_GetProfiles.xml"));
  ASSERT_TRUE(dh && !dh->empty());
  EXPECT_EQ((*dh)[0].video_source_config_token, "00000");
}

TEST(OnvifParsers, PtzNodesConfigurationsPresets) {
  auto nodes = parsePtzNodes(sample("hikvision/tptz_GetNodes.xml"));
  ASSERT_EQ(nodes.size(), 1u);
  EXPECT_EQ(nodes[0]["token"], "PTZNODETOKEN");
  EXPECT_EQ(nodes[0]["name"], "PTZNODE");
  EXPECT_EQ(nodes[0]["max_presets"], 300);
  EXPECT_EQ(nodes[0]["home_supported"], true);
  EXPECT_EQ(nodes[0]["spaces"].size(), 5u);
  EXPECT_EQ(nodes[0]["spaces"][0], "AbsolutePanTiltPositionSpace");

  auto cfg = parsePtzConfigurations(sample("hikvision/tptz_GetConfigurations.xml"));
  ASSERT_EQ(cfg.size(), 1u);
  EXPECT_EQ(cfg[0]["token"], "PTZToken");
  EXPECT_EQ(cfg[0]["node_token"], "PTZNODETOKEN");

  auto presets = parsePtzPresets(sample("hikvision/tptz_GetPresets.xml"));
  ASSERT_EQ(presets.size(), 2u);
  EXPECT_EQ(presets[0], json::parse(R"({"token":"1","name":"Entrance"})"));
  EXPECT_EQ(presets[1]["name"], "Parking");
}

TEST(OnvifParsers, ImagingOptionsAndSettings) {
  auto o = parseImagingOptions(sample("hikvision/timg_GetOptions.xml"));
  ASSERT_TRUE(o);
  EXPECT_EQ((*o)["brightness"], json::parse(R"({"min":0.0,"max":100.0})"));
  EXPECT_EQ((*o)["ir_cut_modes"], json::parse(R"(["ON","OFF","AUTO"])"));
  EXPECT_EQ((*o)["wdr_modes"], json::parse(R"(["OFF","ON"])"));
  EXPECT_EQ((*o)["wdr_level"]["max"], 100);
  EXPECT_EQ((*o)["backlight_modes"], json::parse(R"(["OFF","ON"])"));

  auto s = parseImagingSettings(sample("hikvision/timg_GetImagingSettings.xml"));
  ASSERT_TRUE(s);
  EXPECT_EQ((*s)["brightness"], 50);
  EXPECT_EQ((*s)["color_saturation"], 55);
  EXPECT_EQ((*s)["ir_cut"], "AUTO");
  EXPECT_EQ((*s)["wdr_mode"], "ON");
  EXPECT_EQ((*s)["wdr_level"], 50);
  EXPECT_EQ((*s)["backlight"], "OFF");

  auto dh = parseImagingOptions(sample("dahua/timg_GetOptions.xml"));
  ASSERT_TRUE(dh);
  EXPECT_EQ((*dh)["wdr_level"]["min"], 1);
  EXPECT_EQ(parseImagingSettings(sample("dahua/timg_GetImagingSettings.xml")).value()["wdr_mode"], "OFF");
}

TEST(OnvifParsers, EventTopicsIgnorePrefixes) {
  auto hik = parseEventTopics(sample("hikvision/tev_GetEventProperties.xml"));
  ASSERT_TRUE(hik);
  EXPECT_EQ(*hik, (std::vector<std::string>{"VideoSource/MotionAlarm", "VideoSource/GlobalSceneChange/ImagingService",
                                            "RuleEngine/CellMotionDetector/Motion", "RuleEngine/TamperDetector/Tamper",
                                            "RuleEngine/FieldDetector/ObjectsInside", "Device/Trigger/DigitalInput",
                                            "Device/Trigger/Relay"}));

  // Dahua 형 — 중간 노드에 wstop:topic="false" 가 붙어 있다.
  auto dh = parseEventTopics(sample("dahua/tev_GetEventProperties.xml"));
  ASSERT_TRUE(dh);
  EXPECT_EQ(dh->size(), 5u);
  EXPECT_TRUE(has(*dh, "VideoSource/ImageTooBlurry/AnalyticsService"));
  EXPECT_TRUE(has(*dh, "RuleEngine/LineDetector/Crossed"));
  EXPECT_FALSE(has(*dh, "VideoSource"));

  // Axis 형 — 제조사 접두사(tnsaxis:)도 로컬 이름으로
  auto ax = parseEventTopics(sample("axis/tev_GetEventProperties.xml"));
  ASSERT_TRUE(ax);
  EXPECT_EQ(*ax, (std::vector<std::string>{"VideoSource/MotionAlarm", "VideoSource/Tampering",
                                           "CameraApplicationPlatform/VMD/Camera1Profile1", "Device/IO/Port"}));
}

TEST(OnvifParsers, DeviceIo) {
  EXPECT_EQ(parseIoTokens(sample("hikvision/tmd_GetVideoSources.xml")), std::vector<std::string>{"VideoSource_1"});
  EXPECT_EQ(parseIoTokens(sample("hikvision/tmd_GetAudioSources.xml")), std::vector<std::string>{"AudioSourceChannel"});
  EXPECT_EQ(parseDigitalInputs(sample("hikvision/tmd_GetDigitalInputs.xml")),
            json::parse(R"([{"token":"AlarmIn_1","idle_state":"open"}])"));
  EXPECT_EQ(parseRelayOutputs(sample("hikvision/tmd_GetRelayOutputs.xml")),
            json::parse(R"([{"token":"AlarmOut_1","mode":"Monostable","idle_state":"open","delay":"PT5S"}])"));
  EXPECT_EQ(parseDigitalInputs(sample("dahua/tmd_GetDigitalInputs.xml")).size(), 2u);
  EXPECT_EQ(parseRelayOutputs(sample("dahua/tmd_GetRelayOutputs.xml"))[0]["mode"], "Bistable");
}
