#include <gtest/gtest.h>

#include <chrono>
#include <map>
#include <string>
#include <vector>

#include <pugixml.hpp>

#include "onvif/discovery.h"
#include "onvif/soap.h"
#include "samples.h"

using namespace nvr::server::onvif;
using onvif_test::sample;

TEST(OnvifDiscovery, ProbeMessageFormat) {
  EXPECT_STREQ(kProbeTypes[0], "dn:NetworkVideoTransmitter");
  EXPECT_STREQ(kProbeTypes[1], "tds:Device");

  const std::string id = "uuid:6e3a0b5c-6f1d-4a0e-9c1b-1f2e3d4c5b6a";
  for (const char* types : kProbeTypes) {
    std::string msg = buildProbe(types, id);
    pugi::xml_document doc;
    ASSERT_TRUE(doc.load_string(msg.c_str())) << msg;
    auto env = doc.document_element();
    EXPECT_STREQ(env.name(), "s:Envelope");
    EXPECT_STREQ(env.attribute("xmlns:s").value(), "http://www.w3.org/2003/05/soap-envelope");
    EXPECT_STREQ(env.attribute("xmlns:a").value(), "http://schemas.xmlsoap.org/ws/2004/08/addressing");
    EXPECT_STREQ(env.attribute("xmlns:d").value(), "http://schemas.xmlsoap.org/ws/2005/04/discovery");
    // Types 의 접두사(dn · tds)가 봉투에서 풀려야 장치가 형식을 알아본다.
    EXPECT_STREQ(env.attribute("xmlns:dn").value(), "http://www.onvif.org/ver10/network/wsdl");
    EXPECT_STREQ(env.attribute("xmlns:tds").value(), "http://www.onvif.org/ver10/device/wsdl");

    auto h = env.child("s:Header");
    EXPECT_STREQ(h.child_value("a:Action"), "http://schemas.xmlsoap.org/ws/2005/04/discovery/Probe");
    EXPECT_STREQ(h.child_value("a:MessageID"), id.c_str());
    EXPECT_STREQ(h.child_value("a:To"), "urn:schemas-xmlsoap-org:ws:2005:04:discovery");
    EXPECT_STREQ(h.child("a:ReplyTo").child_value("a:Address"),
                 "http://schemas.xmlsoap.org/ws/2004/08/addressing/role/anonymous");
    EXPECT_STREQ(env.child("s:Body").child("d:Probe").child_value("d:Types"), types);
  }
}

TEST(OnvifDiscovery, ParseProbeMatchHikvision) {
  auto m = parseProbeMatches(sample("discovery/probematch_hikvision.xml"), "192.168.1.64");
  ASSERT_EQ(m.size(), 1u);
  const auto& d = m[0];
  EXPECT_EQ(d.endpoint_ref, "urn:uuid:9f1c6a80-1dd2-11b2-8a2c-4419b6123456");
  EXPECT_EQ(d.ip, "192.168.1.64");
  EXPECT_EQ(d.xaddrs, (std::vector<std::string>{"http://192.168.1.64/onvif/device_service",
                                                "http://[fe80::4619:b6ff:fe12:3456]/onvif/device_service"}));
  EXPECT_EQ(d.types, (std::vector<std::string>{"dn:NetworkVideoTransmitter", "tds:Device"}));
  EXPECT_EQ(d.scopes.size(), 8u);
  EXPECT_EQ(d.name, "HIKVISION DS-2DE4A425IWG-E");
  EXPECT_EQ(d.hardware, "DS-2DE4A425IWG-E");
  EXPECT_EQ(d.location, "city/hangzhou");
  EXPECT_EQ(d.profiles, (std::vector<std::string>{"S", "T", "G"}));

  nlohmann::json j = d;
  EXPECT_EQ(j["endpoint_ref"], d.endpoint_ref);
  EXPECT_EQ(j["xaddrs"].size(), 2u);
}

TEST(OnvifDiscovery, ParseProbeMatchAxis) {
  // wsdd · wsa 접두사, Scopes 앞뒤 줄바꿈, location 두 개
  auto m = parseProbeMatches(sample("discovery/probematch_axis.xml"), "192.168.0.90");
  ASSERT_EQ(m.size(), 1u);
  const auto& d = m[0];
  EXPECT_EQ(d.endpoint_ref, "urn:uuid:5d2f3a00-0000-1000-8000-accc8e123456");
  EXPECT_EQ(d.xaddrs, std::vector<std::string>{"http://192.168.0.90/onvif/device_service"});
  EXPECT_EQ(d.scopes.size(), 9u);
  EXPECT_EQ(d.name, "AXIS P1375");
  EXPECT_EQ(d.hardware, "P1375");
  EXPECT_EQ(d.location, "country/sweden city/lund");
  EXPECT_EQ(d.profiles, (std::vector<std::string>{"S", "T", "G", "M"}));
}

TEST(OnvifDiscovery, NonMatchMessagesYieldNothing) {
  EXPECT_TRUE(parseProbeMatches(buildProbe("tds:Device", "uuid:x"), "1.2.3.4").empty());
  EXPECT_TRUE(parseProbeMatches("garbage", "1.2.3.4").empty());
}

// 실제 멀티캐스트 송수신 — 망에 카메라가 있을 수도 없을 수도 있으므로 시간 안에 끝나는지만 본다.
TEST(OnvifDiscovery, MulticastDiscoverEndsWithinTimeout) {
  auto t0 = std::chrono::steady_clock::now();
  auto found = discover(1500);
  auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  EXPECT_GE(ms, 1400);
  EXPECT_LT(ms, 5000);
  for (const auto& d : found) EXPECT_FALSE(d.ip.empty());
}

namespace {

struct Match {
  std::string epr, xaddrs, scopes;
};

std::string probeMatches(const std::vector<Match>& ms) {
  std::string s =
      "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\""
      " xmlns:a=\"http://schemas.xmlsoap.org/ws/2004/08/addressing\""
      " xmlns:d=\"http://schemas.xmlsoap.org/ws/2005/04/discovery\"><s:Body><d:ProbeMatches>";
  for (const auto& m : ms)
    s += "<d:ProbeMatch><a:EndpointReference><a:Address>" + m.epr + "</a:Address></a:EndpointReference><d:XAddrs>" +
         m.xaddrs + "</d:XAddrs><d:Scopes>" + m.scopes + "</d:Scopes></d:ProbeMatch>";
  return s + "</d:ProbeMatches></s:Body></s:Envelope>";
}

std::string xaddrList(size_t n) {
  std::string s;
  for (size_t i = 0; i < n; ++i) s += (i ? " " : "") + std::string("http://10.0.0.") + std::to_string(i + 1) + "/onvif";
  return s;
}

}  // namespace

// PRD R23: 장치 1,024개 — 메시지 하나에서도 · 스캔 전체(addDiscovered)에서도 나머지는 버린다.
TEST(OnvifDiscovery, DeviceLimitBoundary) {
  std::vector<Match> ms;
  for (size_t i = 0; i <= kMaxDiscoveredDevices; ++i) ms.push_back({"urn:uuid:" + std::to_string(i), "http://x/", ""});
  EXPECT_EQ(parseProbeMatches(probeMatches({ms.begin(), ms.end() - 1}), "10.0.0.1").size(), kMaxDiscoveredDevices);
  EXPECT_EQ(parseProbeMatches(probeMatches(ms), "10.0.0.1").size(), kMaxDiscoveredDevices);

  std::map<std::string, DiscoveredDevice> found;
  for (size_t i = 0; i < kMaxDiscoveredDevices; ++i) addDiscovered(found, {.endpoint_ref = "urn:" + std::to_string(i)});
  EXPECT_EQ(found.size(), kMaxDiscoveredDevices);
  addDiscovered(found, {.endpoint_ref = "urn:new"});
  EXPECT_EQ(found.size(), kMaxDiscoveredDevices);
  EXPECT_FALSE(found.count("urn:new"));
  // 이미 있는 장치(EPR 이 없으면 IP 가 키)는 다시 와도 그대로다.
  addDiscovered(found, {.endpoint_ref = "urn:0", .ip = "10.9.9.9"});
  EXPECT_EQ(found.at("urn:0").ip, "");
}

// PRD R23: 장치당 XAddrs 10개 — 11번째부터 버린다.
TEST(OnvifDiscovery, XAddrsLimitBoundary) {
  auto ten = parseProbeMatches(probeMatches({{"urn:a", xaddrList(kMaxDiscoveryXAddrs), ""}}), "10.0.0.1");
  ASSERT_EQ(ten.size(), 1u);
  EXPECT_EQ(ten[0].xaddrs.size(), kMaxDiscoveryXAddrs);
  auto eleven = parseProbeMatches(probeMatches({{"urn:a", xaddrList(kMaxDiscoveryXAddrs + 1), ""}}), "10.0.0.1");
  ASSERT_EQ(eleven.size(), 1u);
  EXPECT_EQ(eleven[0].xaddrs, ten[0].xaddrs);
}

// PRD R23: Scopes 4 KiB — 상한 안에서 끝나는 Scope 만 남긴다.
TEST(OnvifDiscovery, ScopesLimitBoundary) {
  const std::string name = "onvif://www.onvif.org/name/cam";
  auto scopesOf = [&](const std::string& text) {
    auto m = parseProbeMatches(probeMatches({{"urn:a", "http://x/", text}}), "10.0.0.1");
    EXPECT_EQ(m.size(), 1u);
    return m.empty() ? std::vector<std::string>{} : m[0].scopes;
  };
  const std::string fill = "onvif://www.onvif.org/location/";
  auto filler = [&](size_t n) { return fill + std::string(n - fill.size(), 'x'); };
  // 정확히 4 KiB: 둘 다 남는다
  EXPECT_EQ(scopesOf(name + " " + filler(kMaxDiscoveryScopesBytes - name.size() - 1)).size(), 2u);
  // 4 KiB + 1: 상한을 넘어 끝나는 마지막 Scope 를 버린다
  auto cut = scopesOf(name + " " + filler(kMaxDiscoveryScopesBytes - name.size()));
  EXPECT_EQ(cut, std::vector<std::string>{name});
  // 상한 바로 뒤가 공백이면 상한에서 끝나는 Scope 까지 남고 그 뒤는 버린다
  EXPECT_EQ(scopesOf(name + " " + filler(kMaxDiscoveryScopesBytes - name.size() - 1) + " " + name).size(), 2u);
}

// 깊이 상한(soap.h)을 넘는 메시지는 통째로 버린다 — findAll 재귀로 넘기지 않는다.
TEST(OnvifDiscovery, DeepMessageIsDropped) {
  auto wrapped = [](size_t extra) {
    std::string open, close;
    for (size_t i = 0; i < extra; ++i) open += "<w>", close += "</w>";
    std::string s = probeMatches({{"urn:a", "http://x/", ""}});
    s.insert(s.find("<d:ProbeMatch>"), open);
    s.insert(s.find("</d:ProbeMatches>"), close);
    return s;
  };
  // Envelope · Body · ProbeMatches · ProbeMatch · EndpointReference · Address = 6단계
  EXPECT_EQ(parseProbeMatches(wrapped(kMaxXmlDepth - 6), "10.0.0.1").size(), 1u);
  EXPECT_TRUE(parseProbeMatches(wrapped(kMaxXmlDepth - 5), "10.0.0.1").empty());
}
