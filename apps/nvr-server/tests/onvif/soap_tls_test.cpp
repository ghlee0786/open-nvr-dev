// HTTPS ONVIF · HTTP Digest SHA-256(V10): https 서버 신뢰 규칙(tofu 학습 · 지문 바뀜 거부)과 인증 구성의 인증 방식
// (WS-Security 는 TLS 위에서만, HTTP Digest 는 SHA-256 만)을 본다.
#include <gtest/gtest.h>
#include <httplib.h>
#include <kcrypto/kcrypto.h>

#include <atomic>
#include <map>
#include <memory>
#include <regex>
#include <thread>
#include <vector>

#include <nvrtls/test_pki.h>

#include "nvrcore/encoding.h"
#include "nvrcore/legacy_hash.h"
#include "onvif/soap.h"
#include "samples.h"
#include "support/test_support.h"

using namespace nvr::server::onvif;
namespace tpki = nvr::tls::testing;

namespace {

const std::string kUser = "admin", kPass = "Dig3st!pw", kRealm = "cam", kNonce = "6e6f6e6365";

std::string sha256Hex(const std::string& s) {
  uint8_t d[32];
  kc_sha256(reinterpret_cast<const uint8_t*>(s.data()), s.size(), d);
  return nvr::hexEncode(d);
}

// WS-Security 는 거절하고(401), algorithms 의 Digest 만 받는 장치. https 면 시험 PKI 서버 인증서를 쓴다.
class DigestDevice {
 public:
  DigestDevice(std::vector<std::string> algorithms, const tpki::PemPair* tls) : algorithms_(std::move(algorithms)) {
    if (tls)
      svr_ = std::make_unique<httplib::SSLServer>(tls->cert.string().c_str(), tls->key.string().c_str());
    else
      svr_ = std::make_unique<httplib::Server>();
    svr_->Post("/onvif/device_service", [this](const httplib::Request& req, httplib::Response& res) {
      ++requests;
      if (req.body.find("wsse:Security") != std::string::npos) ++wsse;
      auto authz = req.get_header_value("Authorization");
      std::map<std::string, std::string> f;
      std::regex kv(R"re((\w+)=(?:"([^"]*)"|([^,\s]*)))re");
      for (std::sregex_iterator it(authz.begin(), authz.end(), kv), end; it != end; ++it)
        f[(*it)[1]] = (*it)[2].matched ? (*it)[2].str() : (*it)[3].str();
      const std::string alg = f.count("algorithm") ? f["algorithm"] : "MD5";
      auto h = [&](const std::string& s) { return alg == "SHA-256" ? sha256Hex(s) : nvr::md5Hex(s); };
      const bool offered = std::find(algorithms_.begin(), algorithms_.end(), alg) != algorithms_.end();
      std::string ha1 = h(kUser + ":" + kRealm + ":" + kPass), ha2 = h("POST:" + f["uri"]);
      std::string expect = h(ha1 + ":" + kNonce + ":" + f["nc"] + ":" + f["cnonce"] + ":" + f["qop"] + ":" + ha2);
      if (authz.rfind("Digest ", 0) != 0 || !offered || f["response"] != expect) {
        res.status = 401;
        for (const auto& a : algorithms_)
          res.set_header("WWW-Authenticate",
                         "Digest realm=\"" + kRealm + "\", nonce=\"" + kNonce + "\", qop=\"auth\", algorithm=" + a);
        return;
      }
      used = alg;
      res.set_content(onvif_test::sample("hikvision/tds_GetDeviceInformation.xml"), "application/soap+xml");
    });
    port_ = nvr::test::allocatePort();
    th_ = std::thread([this] { svr_->listen("127.0.0.1", port_); });
    svr_->wait_until_ready();
    url = std::string(tls ? "https" : "http") + "://127.0.0.1:" + std::to_string(port_) + "/onvif/device_service";
  }
  ~DigestDevice() {
    svr_->stop();
    th_.join();
  }

  std::string url;
  std::atomic<int> requests{0}, wsse{0};
  std::string used;

 private:
  std::vector<std::string> algorithms_;
  std::unique_ptr<httplib::Server> svr_;
  uint16_t port_ = 0;
  std::thread th_;
};

class OnvifSoapTls : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    ASSERT_EQ(kc_init(), KC_OK);
    dir_ = new nvr::test::TempDir();
    pki_ = new tpki::Pki(tpki::makePki(dir_->path() / "pki"));
  }
  static void TearDownTestSuite() {
    delete pki_;
    delete dir_;
  }
  static nvr::test::TempDir* dir_;
  static tpki::Pki* pki_;
};
nvr::test::TempDir* OnvifSoapTls::dir_ = nullptr;
tpki::Pki* OnvifSoapTls::pki_ = nullptr;

}  // namespace

// https + tofu: 첫 호출에서 지문을 배우고, 저장 지문이 다르면 요청을 보내지 않고 실패한다(identity 콜백).
TEST_F(OnvifSoapTls, HttpsTofuLearnsAndRejectsChangedFingerprint) {
  DigestDevice dev({"SHA-256"}, &pki_->server);
  SoapClient soap(kUser, kPass);
  SoapSecurity sec;
  std::string learned, mismatch = "-";
  sec.tls.on_learn = [&](const std::string& fp) { learned = fp; };
  sec.on_identity_mismatch = [&](const std::string& fp) { mismatch = fp; };
  soap.setSecurity(sec);
  auto r = soap.call(dev.url, "<tds:GetDeviceInformation/>");
  EXPECT_TRUE(r.ok) << r.error;
  EXPECT_EQ(dev.used, "SHA-256");
  ASSERT_EQ(learned.size(), 64u);
  EXPECT_EQ(mismatch, "-");

  // 배운 지문으로는 그대로 통한다.
  sec.tls.fingerprint = learned;
  sec.tls.on_learn = nullptr;
  soap.setSecurity(sec);
  EXPECT_TRUE(soap.call(dev.url, "<tds:GetDeviceInformation/>").ok);

  // 바뀐 지문 — 요청이 서버에 닿지 않는다.
  const int before = dev.requests.load();
  sec.tls.fingerprint = std::string(64, 'f');
  soap.setSecurity(sec);
  auto bad = soap.call(dev.url, "<tds:GetDeviceInformation/>");
  EXPECT_FALSE(bad.ok);
  EXPECT_NE(bad.error.find("지문"), std::string::npos) << bad.error;
  EXPECT_EQ(mismatch, learned);
  EXPECT_EQ(dev.requests.load(), before);
}

// 인증 구성은 평문 http 카메라에 아무것도 보내지 않는다(PRD R5.2 · R17.4) — 인증 없는 호출도, https 로 잘 붙던 장치가 알린 http
// 주소(XAddr)도 같다.
TEST_F(OnvifSoapTls, CertifiedNeverCallsPlainHttp) {
  SoapSecurity certified;
  certified.certified = true;
  DigestDevice plain({"SHA-256"}, nullptr), tls({"SHA-256"}, &pki_->server);
  SoapClient soap(kUser, kPass);
  soap.setSecurity(certified);
  EXPECT_TRUE(soap.call(tls.url, "<tds:GetDeviceInformation/>").ok);
  for (bool auth : {true, false}) {
    auto r = soap.call(plain.url, "<tds:GetDeviceInformation/>", auth);
    EXPECT_FALSE(r.ok);
    EXPECT_EQ(r.http_status, 0);
    EXPECT_NE(r.error.find("평문"), std::string::npos) << r.error;
  }
  EXPECT_EQ(plain.requests.load(), 0);
}

// 인증 구성(TLS 위): MD5 만 주는 장치는 거부, SHA-256 이면 성공.
TEST_F(OnvifSoapTls, CertifiedUsesOnlyDigestSha256) {
  SoapSecurity certified;
  certified.certified = true;
  {
    DigestDevice dev({"MD5"}, &pki_->server);
    SoapClient soap(kUser, kPass);
    soap.setSecurity(certified);
    auto r = soap.call(dev.url, "<tds:GetDeviceInformation/>");
    EXPECT_FALSE(r.ok);
    EXPECT_NE(r.error.find("SHA-256"), std::string::npos) << r.error;
  }
  {
    DigestDevice dev({"MD5", "SHA-256"}, &pki_->server);
    SoapClient soap(kUser, kPass);
    soap.setSecurity(certified);
    auto r = soap.call(dev.url, "<tds:GetDeviceInformation/>");
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_EQ(dev.used, "SHA-256");
  }
  // TLS 위에서는 WS-Security 를 먼저 싣는다(거절되면 Digest SHA-256).
  {
    DigestDevice dev({"SHA-256"}, &pki_->server);
    SoapClient soap(kUser, kPass);
    soap.setSecurity(certified);
    auto r = soap.call(dev.url, "<tds:GetDeviceInformation/>");
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_EQ(dev.wsse.load(), 1);
  }
  // 일반 구성은 MD5 Digest 로도 붙는다.
  {
    DigestDevice dev({"MD5"}, nullptr);
    SoapClient soap(kUser, kPass);
    auto r = soap.call(dev.url, "<tds:GetDeviceInformation/>");
    EXPECT_TRUE(r.ok) << r.error;
    EXPECT_EQ(dev.used, "MD5");
  }
}
