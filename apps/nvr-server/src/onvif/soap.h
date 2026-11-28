#pragma once
// ONVIF SOAP 1.2 클라이언트(PRD R5.2 인증): WS-Security UsernameToken PasswordDigest 로 보내고,
// 인증이 거절되면 HTTP Digest(RFC 7616 SHA-256 먼저, 그다음 MD5)로 다시 보낸다. SHA-1 · MD5 는 프로토콜 호환용으로
// nvrcore 것을, SHA-256 은 kcrypto 를 쓴다. https:// 는 카메라 구간 TLS 신뢰 규칙(rtsp/camera_tls.h, V10)을 따른다.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "rtsp/camera_tls.h"

namespace httplib {
class Result;
}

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

// SOAP 응답 상한(PRD R23): 본문 1 MiB · XML 깊이 64(루트 요소가 1) · 요소 100,000개. 넘으면 그 호출은 실패다
// (그 조사 단계 실패 → probe_state=partial). WS-Discovery 메시지도 같은 XML 상한을 쓴다.
inline constexpr size_t kMaxSoapBytes = 1u << 20;
inline constexpr size_t kMaxXmlDepth = 64;
inline constexpr size_t kMaxXmlElements = 100000;
// xml 의 요소 깊이 · 개수가 위 상한 안인지(크기는 보지 않는다). 형식이 틀린 XML 은 읽은 데까지만 센다.
bool withinXmlLimits(std::string_view xml);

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
// "scheme://host[:port][/path]". 포트가 없으면 http 80 · https 443 · rtsp 554.
std::optional<Url> parseUrl(std::string_view url);
std::string urlString(const Url& u);

struct SoapResult {
  bool ok = false;  // HTTP 200 이고 Fault 가 없고 상한 안이다
  int http_status = 0;  // 연결 실패 · 본문 1 MiB 초과면 0
  std::string body;
  std::optional<SoapFault> fault;
  std::string error;  // 실패 이유(사람이 읽는 문구)
};

// 카메라 구간 보안(V10).
struct SoapSecurity {
  // 인증 구성(product.profile=certified): https 로만 부르고(http 는 연결하지 않고 실패), HTTP Digest 는
  // SHA-256 만 쓴다(MD5 challenge 만 오면 실패). 일반 구성은 MD5 를 쓰되 경고 로그를 남긴다.
  bool certified = false;
  rtsp::CameraTls tls;  // https:// 서버 신뢰 규칙(pinned · ca · tofu)
  // https 서버 인증서가 규칙에 맞지 않아 끊었을 때(받은 지문, ca 검증 실패는 빈 문자열)
  std::function<void(const std::string& peer_fingerprint)> on_identity_mismatch;
  // host 가 이름이면 미리 풀어 주소마다 부르고(까닭이면 연결하지 않음), 그 연결을 검사한 주소에 고정한다
  // (DNS 재바인딩 방지 — PRD R15 카메라 검색 범위).
  std::function<std::optional<std::string>(const std::string& ip)> check_address;
};

// HTTP GET 결과(카메라 스냅샷 등 바이너리)
struct HttpBytes {
  bool ok = false;      // HTTP 200 이고 상한 안
  int http_status = 0;  // 연결 실패 · 상한 초과면 0
  std::string body, content_type, error;
};

class SoapClient {
 public:
  SoapClient(std::string username, std::string password, int64_t time_offset_ms = 0, int timeout_ms = 5000);
  void setTimeOffsetMs(int64_t ms) { time_offset_ms_ = ms; }
  void setSecurity(SoapSecurity s) { security_ = std::move(s); }
  // body_xml 은 Body 안 요소(봉투의 접두사를 쓴다). auth=false 면 인증 없이 한 번만 보낸다.
  // header_xml 은 보안 헤더 뒤에 덧붙이는 헤더 요소(PullPoint 의 WS-Addressing Action · To · 참조 매개변수).
  SoapResult call(const std::string& url, const std::string& body_xml, bool auth = true, const std::string& header_xml = {});
  // GET(카메라 snapshot_uri 등) — 연결 규칙은 call 과 같다(TLS 신뢰 규칙 · 주소 검사 · 인증 구성의 평문 거부). 401 이면 HTTP
  // Digest 로 한 번 더 보낸다(인증 구성은 SHA-256 만). 본문이 max_bytes 를 넘으면 받는 중에 끊고 실패.
  HttpBytes getBytes(const std::string& url, size_t max_bytes);

 private:
  struct Conn;
  std::unique_ptr<Conn> open(const std::string& url, size_t max_payload);
  std::optional<std::string> identityError(Conn& c, const httplib::Result& r);

  std::string username_, password_;
  int64_t time_offset_ms_ = 0;
  int timeout_ms_ = 5000;
  SoapSecurity security_;
};

// 카메라가 자격 증명을 거절했다고 보는 응답(401 · 403 · NotAuthorized 류 Fault) — 조사는 이것을 받으면 그 카메라에서 멈춘다.
bool authRejected(const SoapResult& r);

}  // namespace nvr::server::onvif
