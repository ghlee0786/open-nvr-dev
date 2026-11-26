// 재연결 앞 인증 없는 장치 대조(P3a · R15 ③) — 대조 규칙(5분 캐시 · 1시간에 한 번 「확인 못함」)과 유니캐스트 EPR 조회
// (RelatesTo 확인 · 일치 응답에서 바로 끝).
#include <gtest/gtest.h>

#include <asio.hpp>

#include <array>
#include <chrono>
#include <stdexcept>
#include <thread>

#include <pugixml.hpp>

#include "onvif/discovery.h"
#include "onvif/identity_check.h"
#include "support/test_support.h"

using namespace nvr::server::onvif;
using Kind = IdentityVerdict::Kind;

namespace {

struct FakeLookup {
  int calls = 0;
  ObservedIdentity reply;
  IdentityGate::Lookup fn() {
    return [this](const std::string&, const StoredIdentity&) {
      ++calls;
      return reply;
    };
  }
};

// Probe 를 받으면 먼저 다른 MessageID 를 가리키는(RelatesTo) 위조 응답, 이어서 맞는 응답을 돌려주는 가짜 장치.
class RelatesToDevice {
 public:
  RelatesToDevice() : sock_(io_) {
    port_ = nvr::test::allocatePort();
    sock_.open(asio::ip::udp::v4());
    sock_.bind({asio::ip::make_address_v4("127.0.0.1"), port_});
    sock_.async_receive_from(asio::buffer(buf_), from_, [this](std::error_code e, size_t n) {
      if (e) return;
      pugi::xml_document doc;
      doc.load_buffer(buf_.data(), n);
      const std::string id = doc.document_element().child("s:Header").child_value("a:MessageID");
      for (const auto& [rel, epr] : {std::pair{std::string("uuid:forged"), "urn:uuid:forged"}, std::pair{id, "urn:uuid:real"}}) {
        std::string reply =
            "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\""
            " xmlns:a=\"http://schemas.xmlsoap.org/ws/2004/08/addressing\""
            " xmlns:d=\"http://schemas.xmlsoap.org/ws/2005/04/discovery\"><s:Header><a:RelatesTo>" +
            rel + "</a:RelatesTo></s:Header><s:Body><d:ProbeMatches><d:ProbeMatch><a:EndpointReference><a:Address>" +
            epr + "</a:Address></a:EndpointReference></d:ProbeMatch></d:ProbeMatches></s:Body></s:Envelope>";
        std::error_code se;
        sock_.send_to(asio::buffer(reply), from_, 0, se);
      }
    });
    thread_ = std::thread([this] { io_.run(); });
  }
  ~RelatesToDevice() {
    asio::post(io_, [this] { sock_.close(); });
    thread_.join();
  }
  std::string target() const { return "127.0.0.1:" + std::to_string(port_); }

 private:
  asio::io_context io_;
  asio::ip::udp::socket sock_;
  uint16_t port_ = 0;
  std::array<char, 65536> buf_{};
  asio::ip::udp::endpoint from_;
  std::thread thread_;
};

}  // namespace

TEST(IdentityGate, ChangedEndpointRefIsMismatchButMacDifferenceIsNot) {
  FakeLookup l;
  IdentityGate gate({.lookup = l.fn()});
  l.reply = {"urn:uuid:new", std::nullopt};
  auto v = gate.check("c1", "10.0.0.5", {"urn:uuid:old", ""});
  EXPECT_EQ(v.kind, Kind::Mismatch);
  EXPECT_EQ(v.field, "endpoint_ref");
  EXPECT_EQ(v.got, "urn:uuid:new");
  // MAC 은 표기(구분자 · 대소문자)를 무시하고 견준다
  l.reply = {std::nullopt, "00-1A-2B-3C-4D-5E"};
  EXPECT_EQ(gate.check("c2", "10.0.0.6", {"", "00:1a:2b:3c:4d:5e"}).kind, Kind::Ok);
  // 리뷰 ed99 A1: 저장 MAC(카메라가 알린 NIC) ≠ ARP 관측은 정상 카메라에도 있다 — 막지 않는다. EPR 이 같으면 Ok,
  // EPR 이 없으면 「확인 못함」.
  l.reply = {std::nullopt, "00-1A-2B-3C-4D-5F"};
  EXPECT_EQ(gate.check("c3", "10.0.0.7", {"", "00:1a:2b:3c:4d:5e"}).kind, Kind::Unverified);
  l.reply = {"urn:uuid:same", "00-1A-2B-3C-4D-5F"};
  EXPECT_EQ(gate.check("c5", "10.0.0.9", {"urn:uuid:same", "00:1a:2b:3c:4d:5e"}).kind, Kind::Ok);
  // 조회가 던지면 얻지 못한 것과 같다
  IdentityGate throwing({.lookup = [](const std::string&, const StoredIdentity&) -> ObservedIdentity {
    throw std::runtime_error("조회 실패");
  }});
  EXPECT_EQ(throwing.check("c6", "10.0.0.10", {"urn:uuid:x", ""}).kind, Kind::Unverified);
  // 저장된 지문이 없으면 조회하지 않는다
  const int before = l.calls;
  EXPECT_EQ(gate.check("c4", "10.0.0.8", {}).kind, Kind::Ok);
  EXPECT_EQ(l.calls, before);
}

TEST(IdentityGate, SuccessIsCachedFiveMinutesAndUnverifiedIsReportedHourly) {
  FakeLookup l;
  int64_t now = 1'000'000'000;
  IdentityGate gate({.lookup = l.fn(), .now_us = [&] { return now; }});
  l.reply = {"urn:uuid:a", std::nullopt};
  EXPECT_EQ(gate.check("c1", "h", {"urn:uuid:a", ""}).kind, Kind::Ok);
  now += 299'000'000;
  EXPECT_EQ(gate.check("c1", "h", {"urn:uuid:a", ""}).kind, Kind::Ok);
  EXPECT_EQ(l.calls, 1);  // 5분 안의 재연결은 Probe 0회
  now += 2'000'000;
  gate.check("c1", "h", {"urn:uuid:a", ""});
  EXPECT_EQ(l.calls, 2);

  l.reply = {};
  auto v = gate.check("c2", "h", {"urn:uuid:b", ""});
  EXPECT_EQ(v.kind, Kind::Unverified);
  EXPECT_TRUE(v.report);
  now += 1'800'000'000;
  EXPECT_FALSE(gate.check("c2", "h", {"urn:uuid:b", ""}).report);  // 1시간 안이라 다시 내지 않는다
  now += 1'800'000'000;
  EXPECT_TRUE(gate.check("c2", "h", {"urn:uuid:b", ""}).report);
}

TEST(IdentityGate, UnicastLookupChecksRelatesToAndReturnsOnFirstMatch) {
  RelatesToDevice dev;
  const auto t0 = std::chrono::steady_clock::now();
  auto epr = probeEndpointRef(dev.target(), 3000);
  ASSERT_TRUE(epr.has_value());
  EXPECT_EQ(*epr, "urn:uuid:real");  // 다른 Probe 를 가리키는 응답은 버린다
  EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::milliseconds(2000));  // 시한을 다 기다리지 않는다
  EXPECT_FALSE(probeEndpointRef("127.0.0.1:" + std::to_string(nvr::test::allocatePort()), 300).has_value());
}
