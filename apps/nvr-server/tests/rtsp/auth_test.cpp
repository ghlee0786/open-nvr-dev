#include <gtest/gtest.h>

#include <string>

#include "nvrcore/legacy_hash.h"
#include "rtsp/auth.h"

using namespace nvr::server::rtsp;

namespace {

const HashHex kMd5 = [](std::string_view s) { return nvr::md5Hex(s); };

}  // namespace

// RFC 2617 3.5 의 예
TEST(RtspAuth, DigestRfc2617Example) {
  EXPECT_EQ(digestResponse(kMd5, "Mufasa", "testrealm@host.com", "Circle Of Life", "GET", "/dir/index.html",
                           "dcd98b7102dd2f0e8b11d0f600bfb0c093", "auth", "00000001", "0a4f113b"),
            "6629fae49393a05397450978507c4ef1");
  // qop 가 없으면 RFC 2069 형식
  EXPECT_EQ(digestResponse(kMd5, "Mufasa", "testrealm@host.com", "Circle Of Life", "GET", "/dir/index.html",
                           "dcd98b7102dd2f0e8b11d0f600bfb0c093", "", "", ""),
            "670fd8c2df070c60b045671b8b24ff02");
}

TEST(RtspAuth, AuthorizationHeaderWithQopCountsNc) {
  auto cs = parseChallenges({"Digest realm=\"testrealm@host.com\", qop=\"auth,auth-int\", "
                             "nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c093\", opaque=\"5ccc069c403ebaf9f0171e9517f40e41\""});
  ASSERT_EQ(cs.size(), 1u);
  EXPECT_EQ(cs[0].algorithm, "MD5");
  Authenticator a("Mufasa", "Circle Of Life", nullptr);
  a.setCnonce("0a4f113b");
  ASSERT_TRUE(a.setChallenge(cs[0]));
  EXPECT_EQ(a.header("GET", "/dir/index.html"),
            "Digest username=\"Mufasa\", realm=\"testrealm@host.com\", nonce=\"dcd98b7102dd2f0e8b11d0f600bfb0c093\", "
            "uri=\"/dir/index.html\", response=\"6629fae49393a05397450978507c4ef1\", "
            "opaque=\"5ccc069c403ebaf9f0171e9517f40e41\", qop=auth, nc=00000001, cnonce=\"0a4f113b\"");
  EXPECT_NE(a.header("GET", "/dir/index.html").find("nc=00000002"), std::string::npos);
  // 새 challenge 면 nc 를 1 부터 다시 센다.
  ASSERT_TRUE(a.setChallenge(cs[0]));
  EXPECT_NE(a.header("GET", "/dir/index.html").find("nc=00000001"), std::string::npos);
}

TEST(RtspAuth, DigestWithoutQopForRtsp) {
  Authenticator a("u1", "p1", nullptr);
  ASSERT_TRUE(a.setChallenge(parseChallenges({"Digest realm=\"ipcam\", nonce=\"abc123\", algorithm=\"MD5\""})[0]));
  EXPECT_EQ(a.header("DESCRIBE", "rtsp://127.0.0.1:8554/main"),
            "Digest username=\"u1\", realm=\"ipcam\", nonce=\"abc123\", uri=\"rtsp://127.0.0.1:8554/main\", "
            "response=\"a814798464af56e80b4138ab5a16e533\"");
}

TEST(RtspAuth, Basic) {
  Authenticator a("Aladdin", "open sesame", nullptr);
  ASSERT_TRUE(a.setChallenge(parseChallenges({"Basic realm=\"x\""})[0]));
  EXPECT_EQ(a.header("DESCRIBE", "rtsp://h/"), "Basic QWxhZGRpbjpvcGVuIHNlc2FtZQ==");
}

TEST(RtspAuth, ChooseChallenge) {
  auto offered = parseChallenges({"Digest realm=\"r\", nonce=\"1\", algorithm=SHA-256",
                                  "Digest realm=\"r\", nonce=\"2\", algorithm=MD5", "Negotiate abc"});
  ASSERT_EQ(offered.size(), 2u);  // 모르는 방식은 버린다
  // SHA-256 함수가 없으면 MD5, 있으면 SHA-256
  EXPECT_EQ(chooseChallenge(offered, false)->nonce, "2");
  EXPECT_EQ(chooseChallenge(offered, true)->nonce, "1");
  // Basic 과 Digest 를 함께 제안하면 Basic 을 허용해도 Digest(R15 — SHA-256 → MD5 → Basic)
  offered.push_back(parseChallenges({"Basic realm=\"r\""})[0]);
  EXPECT_EQ(chooseChallenge(offered, true)->nonce, "1");
  AuthPolicy allow_basic{true, true};
  EXPECT_EQ(chooseChallenge(offered, true, allow_basic)->nonce, "1");
  EXPECT_EQ(chooseChallenge(offered, false, allow_basic)->nonce, "2");
  // SHA-256 만 제안했는데 함수가 없으면 고를 수 없다.
  EXPECT_FALSE(chooseChallenge(parseChallenges({"Digest realm=\"r\", nonce=\"1\", algorithm=SHA-256"}), false));
}

TEST(RtspAuth, Sha256UsesGivenFunction) {
  // 해시 대신 입력을 그대로 감싸는 함수로 계산 구조(RFC 7616: H(H(A1):nonce:nc:cnonce:qop:H(A2)))를 본다.
  HashHex fake = [](std::string_view s) { return "h(" + std::string(s) + ")"; };
  Authenticator a("u", "p", fake);
  a.setCnonce("c");
  ASSERT_TRUE(a.setChallenge(parseChallenges({"Digest realm=\"r\", nonce=\"n\", qop=\"auth\", algorithm=SHA-256"})[0]));
  std::string h = a.header("SETUP", "rtsp://h/t");
  EXPECT_NE(h.find("response=\"h(h(u:r:p):n:00000001:c:auth:h(SETUP:rtsp://h/t))\""), std::string::npos) << h;
  EXPECT_NE(h.find("algorithm=SHA-256"), std::string::npos);
  // 함수가 없으면 SHA-256 challenge 를 받지 않는다.
  Authenticator b("u", "p", nullptr);
  EXPECT_FALSE(b.setChallenge(parseChallenges({"Digest realm=\"r\", nonce=\"n\", algorithm=SHA-256"})[0]));
}

// allow_basic_auth 가 꺼져 있으면(기본) Basic 만 제시한 challenge 는 고르지 않고 basic_only 로 알린다(R15).
TEST(RtspAuth, BasicOnlyNeedsAllowBasic) {
  auto basic = parseChallenges({"Basic realm=\"r\""});
  EXPECT_FALSE(chooseChallenge(basic, true));
  EXPECT_TRUE(basicOnly(basic, AuthPolicy{}));
  AuthPolicy allow_basic{true, true};
  ASSERT_TRUE(chooseChallenge(basic, true, allow_basic));
  EXPECT_EQ(chooseChallenge(basic, true, allow_basic)->scheme, "basic");
  EXPECT_FALSE(basicOnly(basic, allow_basic));
  // Digest 가 함께 있으면 basic_only 가 아니다
  EXPECT_FALSE(basicOnly(parseChallenges({"Basic realm=\"r\"", "Digest realm=\"r\", nonce=\"n\""}), AuthPolicy{}));
  EXPECT_FALSE(basicOnly({}, AuthPolicy{}));
}
