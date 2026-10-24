#include <gtest/gtest.h>

#include <chrono>
#include <string>

#include <pugixml.hpp>

#include "onvif/discovery.h"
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
