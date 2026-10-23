#pragma once
// ONVIF SOAP 1.2 클라이언트(PRD R5.2 인증): WS-Security UsernameToken PasswordDigest 로 보내고,
// 인증이 거절되면 HTTP Digest 로 다시 보낸다. SHA-1 · MD5 는 프로토콜 호환용으로 nvrcore 것을 쓴다.
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace nvr::server::onvif {

// & < > " ' 를 엔티티로
std::string xmlEscape(std::string_view s);

// 봉투에 미리 선언하는 접두사: s(SOAP 1.2) · wsse · wsu · tds · trt · tr2 · tt · tptz · timg · tev · tmd · wsnt
std::string buildEnvelope(std::string_view body_xml, std::string_view header_xml = {});

// Base64(SHA1(nonce ‖ created ‖ password))
std::string passwordDigest(std::span<const uint8_t> nonce, std::string_view created, std::string_view password);
// <wsse:Security> 헤더. nonce · created 를 주입할 수 있어 시험에서 고정값으로 만든다.
std::string usernameTokenHeader(std::string_view username, std::string_view password, std::span<const uint8_t> nonce,
                                std::string_view created);
// 카메라 시각(지금 + time_offset_ms)을 "yyyy-mm-ddThh:mm:ss.mmmZ" 로
std::string createdNow(int64_t time_offset_ms);

struct SoapFault {
  std::string code, subcode, reason;
};
// 봉투에 Fault 가 없으면 nullopt
std::optional<SoapFault> parseFault(std::string_view xml);

struct Url {
  std::string scheme, host;
  int port = 0;
  std::string path;  // "/" 로 시작(질의 포함)
};
// "http://host[:port][/path]" 만 받는다. 포트가 없으면 http 80 · https 443 · rtsp 554.
std::optional<Url> parseUrl(std::string_view url);
std::string urlString(const Url& u);

struct SoapResult {
  bool ok = false;  // HTTP 200 이고 Fault 가 없다
  int http_status = 0;  // 연결 실패면 0
  std::string body;
  std::optional<SoapFault> fault;
  std::string error;  // 실패 이유(사람이 읽는 문구)
};

class SoapClient {
 public:
  SoapClient(std::string username, std::string password, int64_t time_offset_ms = 0, int timeout_ms = 5000);
  void setTimeOffsetMs(int64_t ms) { time_offset_ms_ = ms; }
  // body_xml 은 Body 안 요소(봉투의 접두사를 쓴다). auth=false 면 인증 없이 한 번만 보낸다.
  SoapResult call(const std::string& url, const std::string& body_xml, bool auth = true);

 private:
  std::string username_, password_;
  int64_t time_offset_ms_ = 0;
  int timeout_ms_ = 5000;
};

}  // namespace nvr::server::onvif
