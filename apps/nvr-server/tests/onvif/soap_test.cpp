#include <gtest/gtest.h>
#include <httplib.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <map>
#include <regex>
#include <thread>

#include <pugixml.hpp>

#include "nvrcore/encoding.h"
#include "nvrcore/legacy_hash.h"
#include "onvif/soap.h"
#include "samples.h"
#include "support/test_support.h"

using namespace nvr::server::onvif;

namespace {

constexpr const char* kSoap12 = "http://www.w3.org/2003/05/soap-envelope";
constexpr const char* kWsse = "http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd";
constexpr const char* kWsu = "http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd";
constexpr const char* kTds = "http://www.onvif.org/ver10/device/wsdl";

std::vector<uint8_t> bytes0to15() {
  std::vector<uint8_t> v(16);
  for (int i = 0; i < 16; ++i) v[i] = static_cast<uint8_t>(i);
  return v;
}

}  // namespace

// 기대값은 Python hashlib 으로 따로 계산했다: base64(sha1(nonce + created + password)).
TEST(OnvifSoap, PasswordDigestKnownValues) {
  // WS-Security UsernameToken Profile 1.0 문서 예의 입력값
  auto nonce = nvr::base64Decode("WScqanjCEAC4mQoBE07sAQ==");
  ASSERT_TRUE(nonce);
  EXPECT_EQ(passwordDigest(*nonce, "2003-07-16T01:24:32Z", "taadtaadpstcsm"), "AtYMdWClJo7PIuTpqmhmEEoEZyc=");
  EXPECT_EQ(passwordDigest(bytes0to15(), "2026-10-23T01:02:03.456Z", "Adm1n!pass"), "gD0z7KzEIH7VDmuK4mrWy8QfPF0=");
}

TEST(OnvifSoap, EnvelopeHasUsernameTokenElementsAndNamespaces) {
  auto nonce = bytes0to15();
  std::string header = usernameTokenHeader("ad<min", "Adm1n!pass", nonce, "2026-10-23T01:02:03.456Z");
  std::string env = buildEnvelope("<tds:GetDeviceInformation/>", header);

  pugi::xml_document doc;
  ASSERT_TRUE(doc.load_string(env.c_str())) << env;
  auto root = doc.document_element();
  EXPECT_STREQ(root.name(), "s:Envelope");
  EXPECT_STREQ(root.attribute("xmlns:s").value(), kSoap12);
  EXPECT_STREQ(root.attribute("xmlns:wsse").value(), kWsse);
  EXPECT_STREQ(root.attribute("xmlns:wsu").value(), kWsu);
  EXPECT_STREQ(root.attribute("xmlns:tds").value(), kTds);

  auto sec = root.child("s:Header").child("wsse:Security");
  ASSERT_TRUE(sec);
  EXPECT_STREQ(sec.attribute("s:mustUnderstand").value(), "1");
  auto tok = sec.child("wsse:UsernameToken");
  EXPECT_STREQ(tok.child_value("wsse:Username"), "ad<min");  // 이스케이프되어 실렸다가 그대로 풀린다
  auto pw = tok.child("wsse:Password");
  EXPECT_TRUE(std::string(pw.attribute("Type").value()).ends_with("#PasswordDigest"));
  EXPECT_STREQ(pw.child_value(), "gD0z7KzEIH7VDmuK4mrWy8QfPF0=");
  auto n = tok.child("wsse:Nonce");
  EXPECT_TRUE(std::string(n.attribute("EncodingType").value()).ends_with("#Base64Binary"));
  EXPECT_STREQ(n.child_value(), "AAECAwQFBgcICQoLDA0ODw==");
  EXPECT_STREQ(tok.child_value("wsu:Created"), "2026-10-23T01:02:03.456Z");
  EXPECT_TRUE(root.child("s:Body").child("tds:GetDeviceInformation"));

  // 헤더 없는 봉투에는 Header 가 없다.
  pugi::xml_document plain;
  ASSERT_TRUE(plain.load_string(buildEnvelope("<tds:GetSystemDateAndTime/>").c_str()));
  EXPECT_FALSE(plain.document_element().child("s:Header"));
}

TEST(OnvifSoap, CreatedNowReflectsCameraOffset) {
  std::regex fmt(R"(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z)");
  auto now = createdNow(0);
  auto ahead = createdNow(int64_t{36} * 3600 * 1000);  // 카메라가 36시간 앞선다
  EXPECT_TRUE(std::regex_match(now, fmt)) << now;
  EXPECT_TRUE(std::regex_match(ahead, fmt)) << ahead;
  EXPECT_GT(ahead, now);
  EXPECT_NE(ahead.substr(0, 10), now.substr(0, 10));  // 날짜가 바뀐다
}

TEST(OnvifSoap, ParseFaultSoap12AndSoap11) {
  auto f = parseFault(
      "<env:Envelope xmlns:env=\"http://www.w3.org/2003/05/soap-envelope\" "
      "xmlns:ter=\"http://www.onvif.org/ver10/error\"><env:Body><env:Fault><env:Code><env:Value>env:Sender</env:Value>"
      "<env:Subcode><env:Value>ter:NotAuthorized</env:Value></env:Subcode></env:Code><env:Reason><env:Text "
      "xml:lang=\"en\">Sender not Authorized</env:Text></env:Reason></env:Fault></env:Body></env:Envelope>");
  ASSERT_TRUE(f);
  EXPECT_EQ(f->code, "env:Sender");
  EXPECT_EQ(f->subcode, "ter:NotAuthorized");
  EXPECT_EQ(f->reason, "Sender not Authorized");

  auto f11 = parseFault(
      "<SOAP-ENV:Envelope xmlns:SOAP-ENV=\"http://schemas.xmlsoap.org/soap/envelope/\"><SOAP-ENV:Body><SOAP-ENV:Fault>"
      "<faultcode>SOAP-ENV:Client</faultcode><faultstring>Method not found</faultstring></SOAP-ENV:Fault>"
      "</SOAP-ENV:Body></SOAP-ENV:Envelope>");
  ASSERT_TRUE(f11);
  EXPECT_EQ(f11->code, "SOAP-ENV:Client");
  EXPECT_EQ(f11->reason, "Method not found");

  EXPECT_FALSE(parseFault(onvif_test::sample("hikvision/tds_GetDeviceInformation.xml")));
  EXPECT_FALSE(parseFault("not xml"));
}

TEST(OnvifSoap, ParseUrl) {
  auto u = parseUrl("http://192.168.1.64/onvif/device_service");
  ASSERT_TRUE(u);
  EXPECT_EQ(u->host, "192.168.1.64");
  EXPECT_EQ(u->port, 80);
  EXPECT_EQ(u->path, "/onvif/device_service");
  auto r = parseUrl("rtsp://admin:pw@cam.local:8554/Streaming/Channels/101?x=1");
  ASSERT_TRUE(r);
  EXPECT_EQ(r->host, "cam.local");
  EXPECT_EQ(r->port, 8554);
  EXPECT_EQ(r->path, "/Streaming/Channels/101?x=1");
  auto v6 = parseUrl("http://[fe80::1]/onvif/device_service");
  ASSERT_TRUE(v6);
  EXPECT_EQ(v6->host, "fe80::1");
  EXPECT_EQ(urlString(*v6), "http://[fe80::1]:80/onvif/device_service");
  EXPECT_EQ(parseUrl("rtsp://h/x")->port, 554);
  EXPECT_FALSE(parseUrl("192.168.1.64/onvif"));
}

// WS-Security 를 받지 않고 HTTP Digest 만 받는 카메라 — 401 의 도전으로 다시 보내야 성공한다.
TEST(OnvifSoap, FallsBackToHttpDigestWhenWsSecurityRejected) {
  ASSERT_EQ(kc_init(), KC_OK);
  const std::string user = "admin", pass = "Dig3st!pw", realm = "IP Camera(12345)", nonce = "4e6f6e63652d31";
  std::atomic<int> requests{0}, wsse_seen{0};
  httplib::Server svr;
  svr.Post("/onvif/device_service", [&](const httplib::Request& req, httplib::Response& res) {
    ++requests;
    if (req.body.find("wsse:Security") != std::string::npos) ++wsse_seen;
    auto authz = req.get_header_value("Authorization");
    std::map<std::string, std::string> f;
    std::regex kv(R"re((\w+)=(?:"([^"]*)"|([^,\s]*)))re");
    for (std::sregex_iterator it(authz.begin(), authz.end(), kv), end; it != end; ++it)
      f[(*it)[1]] = (*it)[2].matched ? (*it)[2].str() : (*it)[3].str();
    std::string ha1 = nvr::md5Hex(user + ":" + realm + ":" + pass), ha2 = nvr::md5Hex("POST:" + f["uri"]);
    std::string expect = nvr::md5Hex(ha1 + ":" + nonce + ":" + f["nc"] + ":" + f["cnonce"] + ":" + f["qop"] + ":" + ha2);
    if (authz.rfind("Digest ", 0) != 0 || f["username"] != user || f["response"] != expect) {
      res.status = 401;
      res.set_header("WWW-Authenticate", "Basic realm=\"" + realm + "\"");
      res.set_header("WWW-Authenticate", "Digest realm=\"" + realm + "\", nonce=\"" + nonce + "\", qop=\"auth\", algorithm=\"MD5\"");
      return;
    }
    res.set_content(onvif_test::sample("hikvision/tds_GetDeviceInformation.xml"), "application/soap+xml");
  });
  uint16_t port = nvr::test::allocatePort();
  std::thread th([&] { svr.listen("127.0.0.1", port); });
  svr.wait_until_ready();

  SoapClient soap(user, pass);
  auto r = soap.call("http://127.0.0.1:" + std::to_string(port) + "/onvif/device_service", "<tds:GetDeviceInformation/>");
  svr.stop();
  th.join();

  EXPECT_TRUE(r.ok) << r.error;
  EXPECT_EQ(r.http_status, 200);
  EXPECT_NE(r.body.find("HIKVISION"), std::string::npos);
  EXPECT_EQ(requests.load(), 2);   // WS-Security 1번(401 도전) → Digest 1번
  EXPECT_EQ(wsse_seen.load(), 1);  // Digest 로 다시 보낼 때는 보안 헤더를 뺀다
}

// 실 카메라(Dahua IPC-HFW1230S · TRUEN TX-P5236N20R)는 100 Continue 를 보내지 않는다 — httplib 가 1 KiB 넘는 본문(WS-Security 가
// 붙으면 늘 넘는다)에 Expect: 100-continue 를 붙이면 본문을 1초 늦게 보내 조사 한 번이 24~35초 걸렸다(2026-10-26 현장 시험).
TEST(OnvifSoap, LargeBodyIsNotSentWithExpectContinue) {
  ASSERT_EQ(kc_init(), KC_OK);
  std::atomic<int> requests{0}, continue_seen{0};
  std::atomic<size_t> body_size{0};
  httplib::Server svr;
  svr.Post("/onvif/device_service", [&](const httplib::Request& req, httplib::Response& res) {
    ++requests;
    body_size = req.body.size();
    if (req.get_header_value("Expect").find("100-continue") != std::string::npos) ++continue_seen;
    res.set_content(onvif_test::sample("dahua/tds_GetDeviceInformation.xml"), "application/soap+xml");
  });
  uint16_t port = nvr::test::allocatePort();
  std::thread th([&] { svr.listen("127.0.0.1", port); });
  svr.wait_until_ready();

  SoapClient soap("admin", "Adm1n!pass");
  auto r = soap.call("http://127.0.0.1:" + std::to_string(port) + "/onvif/device_service", "<tds:GetDeviceInformation/>");
  svr.stop();
  th.join();

  EXPECT_TRUE(r.ok) << r.error;
  EXPECT_EQ(requests.load(), 1);
  EXPECT_GT(body_size.load(), 1024u);  // httplib 가 Expect 를 스스로 붙이는 크기(CPPHTTPLIB_EXPECT_100_THRESHOLD)
  EXPECT_EQ(continue_seen.load(), 0);
}

// 카메라 스냅샷 GET(R6 이벤트 스냅샷): 401 Digest 도전 → 한 번 더 GET 으로 JPEG 바이트 · content-type 을 받는다. 본문이 상한을
// 넘으면 받는 중에 끊고 실패, 404 는 실패(본문 없음), 인증 구성은 평문 http 에 연결하지 않는다.
TEST(OnvifSoap, GetBytesFetchesSnapshotWithHttpDigest) {
  ASSERT_EQ(kc_init(), KC_OK);
  const std::string user = "admin", pass = "Sn4p!pw", realm = "IP Camera(1)", nonce = "6e6f6e63652d32";
  const std::string jpeg = std::string("\xFF\xD8\xFF\xE0", 4) + std::string(2000, 'j') + std::string("\xFF\xD9", 2);
  std::atomic<int> requests{0};
  httplib::Server svr;
  svr.Get("/onvif/snapshot", [&](const httplib::Request& req, httplib::Response& res) {
    ++requests;
    auto authz = req.get_header_value("Authorization");
    std::map<std::string, std::string> f;
    std::regex kv(R"re((\w+)=(?:"([^"]*)"|([^,\s]*)))re");
    for (std::sregex_iterator it(authz.begin(), authz.end(), kv), end; it != end; ++it)
      f[(*it)[1]] = (*it)[2].matched ? (*it)[2].str() : (*it)[3].str();
    std::string ha1 = nvr::md5Hex(user + ":" + realm + ":" + pass), ha2 = nvr::md5Hex("GET:" + f["uri"]);
    std::string expect = nvr::md5Hex(ha1 + ":" + nonce + ":" + f["nc"] + ":" + f["cnonce"] + ":" + f["qop"] + ":" + ha2);
    if (authz.rfind("Digest ", 0) != 0 || f["username"] != user || f["response"] != expect) {
      res.status = 401;
      res.set_header("WWW-Authenticate", "Digest realm=\"" + realm + "\", nonce=\"" + nonce + "\", qop=\"auth\", algorithm=\"MD5\"");
      return;
    }
    res.set_content(jpeg, "image/jpeg");
  });
  svr.Get("/big", [&](const httplib::Request&, httplib::Response& res) { res.set_content(std::string(5000, 'x'), "image/jpeg"); });
  uint16_t port = nvr::test::allocatePort();
  std::thread th([&] { svr.listen("127.0.0.1", port); });
  svr.wait_until_ready();
  const std::string base = "http://127.0.0.1:" + std::to_string(port);

  SoapClient cam(user, pass);
  auto r = cam.getBytes(base + "/onvif/snapshot", 1 << 20);
  EXPECT_TRUE(r.ok) << r.error;
  EXPECT_EQ(r.http_status, 200);
  EXPECT_EQ(r.body, jpeg);
  EXPECT_EQ(r.content_type, "image/jpeg");
  EXPECT_EQ(requests.load(), 2);  // 도전 1번 → Digest 1번

  SoapClient wrong(user, "틀림");
  auto w = wrong.getBytes(base + "/onvif/snapshot", 1 << 20);
  EXPECT_FALSE(w.ok);
  EXPECT_EQ(w.http_status, 401);
  EXPECT_TRUE(w.body.empty());

  auto big = cam.getBytes(base + "/big", 4096);  // 상한 넘음
  EXPECT_FALSE(big.ok);
  EXPECT_TRUE(big.body.empty());
  auto missing = cam.getBytes(base + "/none", 1 << 20);
  EXPECT_FALSE(missing.ok);
  EXPECT_EQ(missing.http_status, 404);

  SoapClient certified(user, pass);
  SoapSecurity sec;
  sec.certified = true;
  certified.setSecurity(sec);
  const int before = requests.load();
  auto c = certified.getBytes(base + "/onvif/snapshot", 1 << 20);
  EXPECT_FALSE(c.ok);
  EXPECT_EQ(c.http_status, 0);
  EXPECT_EQ(requests.load(), before);  // 평문에는 연결하지 않는다
  svr.stop();
  th.join();
}

TEST(OnvifSoap, ConnectionFailureReportsStatusZero) {
  ASSERT_EQ(kc_init(), KC_OK);
  SoapClient soap("u", "p", 0, 1000);
  auto r = soap.call("http://127.0.0.1:" + std::to_string(nvr::test::allocatePort()) + "/onvif/device_service",
                     "<tds:GetDeviceInformation/>");
  EXPECT_FALSE(r.ok);
  EXPECT_EQ(r.http_status, 0);
  EXPECT_FALSE(r.error.empty());
}

namespace {

std::string nested(size_t depth) {
  std::string s;
  for (size_t i = 0; i < depth; ++i) s += "<a>";
  for (size_t i = 0; i < depth; ++i) s += "</a>";
  return s;
}

// 루트 하나 + 빈 요소 (count − 1)개
std::string flat(size_t count) {
  std::string s = "<r>";
  for (size_t i = 1; i < count; ++i) s += "<e/>";
  return s + "</r>";
}

// 정확히 n 바이트인 SOAP 응답 봉투
std::string envelopeOfSize(size_t n) {
  const std::string head = "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\">"
                           "<s:Body><x>",
                    tail = "</x></s:Body></s:Envelope>";
  return head + std::string(n - head.size() - tail.size(), 'a') + tail;
}

}  // namespace

// PRD R23: XML 깊이 64(루트 요소가 1) · 요소 100,000개 — 상한 통과, 상한 + 1 거절
TEST(OnvifSoap, XmlDepthAndElementLimitBoundary) {
  EXPECT_TRUE(withinXmlLimits(nested(kMaxXmlDepth)));
  EXPECT_FALSE(withinXmlLimits(nested(kMaxXmlDepth + 1)));
  EXPECT_TRUE(withinXmlLimits(flat(kMaxXmlElements)));
  EXPECT_FALSE(withinXmlLimits(flat(kMaxXmlElements + 1)));
  // 닫히지 않은 문서도 읽은 데까지 센다(재귀 파서로 넘어가기 전에 막는다).
  const std::string deep = nested(100000);
  EXPECT_FALSE(withinXmlLimits(std::string_view(deep).substr(0, deep.size() / 2)));
}

// PRD R23: SOAP 응답 1 MiB 통과, 1 MiB + 1 은 받는 중에 끊고 실패. 깊이를 넘는 응답도 실패(본문을 넘기지 않는다).
TEST(OnvifSoap, ResponseLimitBoundary) {
  httplib::Server svr;
  const std::string ok = envelopeOfSize(kMaxSoapBytes), big = envelopeOfSize(kMaxSoapBytes + 1),
                    deep = "<?xml version=\"1.0\"?>" + nested(kMaxXmlDepth + 1);
  svr.Post("/ok", [&](const httplib::Request&, httplib::Response& res) { res.set_content(ok, "application/soap+xml"); });
  svr.Post("/big", [&](const httplib::Request&, httplib::Response& res) { res.set_content(big, "application/soap+xml"); });
  svr.Post("/deep", [&](const httplib::Request&, httplib::Response& res) { res.set_content(deep, "application/soap+xml"); });
  uint16_t port = nvr::test::allocatePort();
  std::thread th([&] { svr.listen("127.0.0.1", port); });
  svr.wait_until_ready();

  SoapClient soap("", "", 0, 30000);
  const std::string base = "http://127.0.0.1:" + std::to_string(port);
  auto r_ok = soap.call(base + "/ok", "<tds:GetDeviceInformation/>", false);
  auto r_big = soap.call(base + "/big", "<tds:GetDeviceInformation/>", false);
  auto r_deep = soap.call(base + "/deep", "<tds:GetDeviceInformation/>", false);
  svr.stop();
  th.join();

  EXPECT_TRUE(r_ok.ok) << r_ok.error;
  EXPECT_EQ(r_ok.body.size(), kMaxSoapBytes);
  EXPECT_FALSE(r_big.ok);
  EXPECT_EQ(r_big.http_status, 0);
  EXPECT_TRUE(r_big.body.empty());
  EXPECT_NE(r_big.error.find("1 MiB"), std::string::npos) << r_big.error;
  EXPECT_FALSE(r_deep.ok);
  EXPECT_EQ(r_deep.http_status, 200);
  EXPECT_TRUE(r_deep.body.empty());
}
