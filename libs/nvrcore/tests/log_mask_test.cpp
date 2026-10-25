#include <gtest/gtest.h>

#include <string>

#include "nvrcore/log.h"

using nlohmann::json;
using nvr::log::mask;
using nvr::log::maskText;

namespace {

json masked(json j) {
  mask(j);
  return j;
}

const std::string kHex64(64, 'a');

}  // namespace

TEST(LogMask, BlocksEachSecretFieldName) {
  for (const char* name : {"password", "passphrase", "token", "ticket", "authorization", "cookie", "secret", "key", "kek",
                           "dek", "private_key"}) {
    auto j = masked({{name, "s3cr3t"}, {"cam", "c1"}});
    EXPECT_EQ(j[name], "***") << name;
    EXPECT_EQ(j["cam"], "c1") << name;
  }
}

TEST(LogMask, FieldNamesIgnoreCaseAndMatchSuffixAndPrefix) {
  auto j = masked({{"Password", "a"},
                   {"ADMIN_PASSWORD", "b"},
                   {"resume_secret", "c"},
                   {"session_token", "d"},
                   {"sessionToken", "e"},
                   {"newpassword", "f"},
                   {"password_hash", "g"},
                   {"X-Auth-Token", "h"},
                   {"Proxy-Authorization", "i"},
                   {"set_cookie", "j"},
                   {"media_ticket", "k"},
                   {"node_private_key", "l"}});
  for (auto& [k, v] : j.items()) EXPECT_EQ(v, "***") << k;
}

TEST(LogMask, SecretValuesOfAnyTypeAreReplaced) {
  auto j = masked({{"token", {{"a", 1}}}, {"secret", json::array({1, 2})}, {"password", 1234}, {"ticket", nullptr}});
  EXPECT_EQ(j["token"], "***");
  EXPECT_EQ(j["secret"], "***");
  EXPECT_EQ(j["password"], "***");
  EXPECT_TRUE(j["ticket"].is_null());  // 가릴 값이 없다
}

TEST(LogMask, KeyFamilyOnlyOnWordBoundaryAndKeepsNumbers) {
  auto j = masked({{"api_key", "k1"},
                   {"apiKey", "k2"},
                   {"node.kek", "k3"},
                   {"wrapped-dek", "k4"},
                   {"Key", "k5"},
                   {"key_id", "kid-1"},
                   {"kek_id", "kek-7"},
                   {"keys_count", 3},
                   {"hotkey", "F5"},
                   {"monkey", "m"},
                   {"has_key", true},
                   {"min_key", 3}});
  for (auto n : {"api_key", "apiKey", "node.kek", "wrapped-dek", "Key"}) EXPECT_EQ(j[n], "***") << n;
  EXPECT_EQ(j["key_id"], "kid-1");
  EXPECT_EQ(j["kek_id"], "kek-7");
  EXPECT_EQ(j["keys_count"], 3);
  EXPECT_EQ(j["hotkey"], "F5");
  EXPECT_EQ(j["monkey"], "m");
  EXPECT_EQ(j["has_key"], true);
  EXPECT_EQ(j["min_key"], 3);
  EXPECT_EQ(masked({{"api_key", {{"x", 1}}}})["api_key"], "***");
}

TEST(LogMask, NestedObjectsAndArrays) {
  auto j = masked({{"user", {{"name", "admin"}, {"auth", {{"password", "pw"}, {"tokens", {{{"token", "t1"}}}}}}}},
                   {"cams", json::array({{{"url", "rtsp://u:p@10.0.0.1/s"}, {"admin_password", "x"}},
                                         json::array({"rtsp://a:b@h/x", 5})})}});
  EXPECT_EQ(j["user"]["name"], "admin");
  EXPECT_EQ(j["user"]["auth"]["password"], "***");
  EXPECT_EQ(j["user"]["auth"]["tokens"][0]["token"], "***");
  EXPECT_EQ(j["cams"][0]["url"], "rtsp://10.0.0.1/s");
  EXPECT_EQ(j["cams"][0]["admin_password"], "***");
  EXPECT_EQ(j["cams"][1][0], "rtsp://h/x");
  EXPECT_EQ(j["cams"][1][1], 5);
  // 배열 안의 문자열 · 최상위 문자열도 값 기준 정규화를 거친다
  EXPECT_EQ(masked(json::array({"http://u:p@h"}))[0], "http://h");
  EXPECT_EQ(masked(json("Authorization: Basic YWE6YmI=")), "Authorization: ***");
}

TEST(LogMask, UrlUserinfoIsRemoved) {
  EXPECT_EQ(maskText("rtsp://admin:pw@192.168.0.10:554/Streaming/101"), "rtsp://192.168.0.10:554/Streaming/101");
  EXPECT_EQ(maskText("RTSPS://u:p@cam.local:322/s"), "RTSPS://cam.local:322/s");
  EXPECT_EQ(maskText("open http://u:p@h:80/onvif/device_service failed"), "open http://h:80/onvif/device_service failed");
  EXPECT_EQ(maskText("https://user@h/?q=1"), "https://h/?q=1");
  EXPECT_EQ(maskText("rtsp://u:p@host"), "rtsp://host");
  // IPv6 리터럴(대괄호 안의 ':' 를 userinfo 로 보지 않는다)
  EXPECT_EQ(maskText("rtsp://admin:pw@[fe80::1%25eth0]:554/s"), "rtsp://[fe80::1%25eth0]:554/s");
  EXPECT_EQ(maskText("rtsp://[2001:db8::5]:554/s"), "rtsp://[2001:db8::5]:554/s");
  // 퍼센트 인코딩된 비밀번호 · 인코딩하지 않은 '@'
  EXPECT_EQ(maskText("rtsp://admin:p%40ss%3Aw%2F0rd@10.1.1.1/s"), "rtsp://10.1.1.1/s");
  EXPECT_EQ(maskText("rtsp://admin:p@ss@10.1.1.1/s"), "rtsp://10.1.1.1/s");
  // 한 줄에 여러 URL · 따옴표로 끝나는 URL
  EXPECT_EQ(maskText("from 'rtsp://a:b@h1/x' to \"http://c:d@h2\""), "from 'rtsp://h1/x' to \"http://h2\"");
  // 다른 scheme · '@' 가 경로에 있는 URL 은 두다
  EXPECT_EQ(maskText("ftp://u:p@h/x"), "ftp://u:p@h/x");
  EXPECT_EQ(maskText("http://h/users/@me"), "http://h/users/@me");
}

TEST(LogMask, SoapUsernameTokenIsBlanked) {
  std::string soap =
      "<wsse:UsernameToken><wsse:Username>admin</wsse:Username>"
      "<wsse:Password Type=\"http://docs.oasis-open.org/wss#PasswordDigest\">tuOSpGlFlIXsozq4HFNeeGeFLEI=</wsse:Password>"
      "<wsse:Nonce EncodingType=\"x\">LKqI6G/AikKCQrN0zqZFlg==</wsse:Nonce>"
      "<wsu:Created>2026-10-25T00:00:00Z</wsu:Created></wsse:UsernameToken>";
  std::string want =
      "<wsse:UsernameToken><wsse:Username>admin</wsse:Username>"
      "<wsse:Password Type=\"http://docs.oasis-open.org/wss#PasswordDigest\">***</wsse:Password>"
      "<wsse:Nonce EncodingType=\"x\">***</wsse:Nonce>"
      "<wsu:Created>2026-10-25T00:00:00Z</wsu:Created></wsse:UsernameToken>";
  EXPECT_EQ(maskText(soap), want);
  EXPECT_EQ(maskText(want), want);  // 다시 걸어도 같다
  EXPECT_EQ(maskText("<Password>plain</Password>"), "<Password>***</Password>");
  EXPECT_EQ(maskText("truncated <wsse:Password>abc"), "truncated <wsse:Password>***");
  EXPECT_EQ(maskText("<wsse:Password/>"), "<wsse:Password/>");
}

TEST(LogMask, AuthorizationHeaderBodyIsBlanked) {
  EXPECT_EQ(maskText("Authorization: Digest username=\"admin\", response=\"abc\"\r\nCSeq: 3\r\n"),
            "Authorization: ***\r\nCSeq: 3\r\n");
  EXPECT_EQ(maskText("authorization:Bearer eyJhbGciOi"), "authorization:***");
  EXPECT_EQ(maskText("Proxy-Authorization: Basic YQ==\nx"), "Proxy-Authorization: ***\nx");
  EXPECT_EQ(maskText("Authorization: ***"), "Authorization: ***");
}

TEST(LogMask, LongHexRunsAreTruncated) {
  EXPECT_EQ(maskText(kHex64), "aaaa\xE2\x80\xA6");
  std::string mixed = "kek=0123456789ABCDEF0123456789abcdef0123456789ABCDEF0123456789abcdef00 end";
  EXPECT_EQ(maskText(mixed), "kek=0123\xE2\x80\xA6 end");
  std::string hex63(63, 'f');
  EXPECT_EQ(maskText("sha " + hex63), "sha " + hex63);  // 63자는 두다
  EXPECT_EQ(maskText(hex63 + "g" + hex63), hex63 + "g" + hex63);
}

TEST(LogMask, CleanLinesAreUntouched) {
  std::string out = "untouched";
  for (std::string s : {"", "stage PLAY t_ms=184 cam=c1", "rtsp://10.0.0.1:554/s", "uuid 0f8fad5b-d9cb-469f-a165-70867728950e",
                        "한글 로그 줄 <tag>값</tag>", "authorization", "http://"}) {
    EXPECT_FALSE(maskText(s, out)) << s;
    EXPECT_EQ(out, "untouched");  // 바꿀 것이 없으면 출력 버퍼도 건드리지 않는다
    EXPECT_EQ(maskText(s), s);
  }
  json j = {{"cam", "c1"}, {"stage", "PLAY"}, {"t_ms", 184}, {"ok", true}, {"list", {1, "a"}}};
  EXPECT_EQ(masked(j), j);
}
