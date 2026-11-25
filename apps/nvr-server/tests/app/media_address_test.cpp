// 클라이언트에 알리는 Media 주소: 설정이 없으면 요청이 닿은 서버 주소(모든 주소로 열었을 때도 자기 루프백이 아니라), 이름은 활성
// 인증서 SAN 의 DNS 이름일 때만 쓴다(Host 헤더를 그대로 믿지 않는다).
#include <gtest/gtest.h>

#include "app/media_address.h"

using namespace nvr::server::app;

namespace {

const std::vector<std::string> kSan = {"DNS:localhost", "DNS:nvr.example.kr", "IP:127.0.0.1"};

std::string url(const std::string& host, const std::string& local, const std::string& bind = "0.0.0.0",
                const std::string& fixed = "") {
  Config cfg;
  cfg.bind = bind;
  cfg.media_port = 7081;
  cfg.cluster.media_url = fixed;
  httplib::Request req;
  if (!host.empty()) req.headers.emplace("Host", host);
  req.local_addr = local;
  return advertisedMediaUrl(cfg, kSan, req);
}

}  // namespace

TEST(AdvertisedMediaUrl, WildcardBindAnswersWithTheAddressTheRequestReached) {
  EXPECT_EQ(url("192.0.2.5:7443", "192.0.2.5"), "tls://192.0.2.5:7081");
  EXPECT_EQ(url("127.0.0.1:7443", "127.0.0.1"), "tls://127.0.0.1:7081");
  EXPECT_EQ(url("", "192.0.2.5"), "tls://192.0.2.5:7081");
  EXPECT_EQ(url("[2001:db8::5]:7443", "2001:db8::5", "::"), "tls://[2001:db8::5]:7081");
  EXPECT_EQ(url("192.0.2.5", "::ffff:192.0.2.5", "::"), "tls://192.0.2.5:7081");  // 이중 스택 소켓
  EXPECT_EQ(url("x", "", "0.0.0.0"), "tls://127.0.0.1:7081");                     // 주소를 모르면 전과 같다
}

TEST(AdvertisedMediaUrl, NameIsUsedOnlyWhenTheCertificateHasIt) {
  EXPECT_EQ(url("nvr.example.kr:7443", "192.0.2.5"), "tls://nvr.example.kr:7081");
  EXPECT_EQ(url("NVR.Example.KR", "192.0.2.5"), "tls://nvr.example.kr:7081");
  EXPECT_EQ(url("localhost:7443", "127.0.0.1", "127.0.0.1"), "tls://localhost:7081");
  for (const char* bad : {"evil.example", "198.51.100.7", "nvr.example.kr@evil.example", "nvr.example.kr/x",
                          "nvr.example.kr:7443:1", "nvr.example.kr:", "nvr.example.kr:x", "[nvr.example.kr]", "[", "]", ":"})
    EXPECT_EQ(url(bad, "192.0.2.5"), "tls://192.0.2.5:7081") << bad;
}

TEST(AdvertisedMediaUrl, ConfiguredUrlAndBoundAddressStay) {
  EXPECT_EQ(url("nvr.example.kr", "192.0.2.5", "0.0.0.0", "tls://media.example:9000"), "tls://media.example:9000");
  EXPECT_EQ(url("evil.example", "192.0.2.5", "192.0.2.5"), "tls://192.0.2.5:7081");
}
