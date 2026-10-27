#pragma once
// 카메라 구간 TLS 의 신뢰 규칙(PRD V10 · R15) — RTSPS 와 HTTPS ONVIF 가 함께 쓴다.
//   pinned: 관리자가 넣은 인증서 지문(SHA-256)과 같아야 한다.
//   ca:     CA 체인(tls_ca_pem, 비면 OS 기본 저장소)과 호스트 이름을 TLS 층이 검증한다.
//   tofu:   첫 연결의 지문을 저장하고(on_learn), 그 뒤로는 pinned 처럼 본다 — 바뀌면 거부(camera.identity_mismatch).
// 판정은 핸드셰이크 직후, 요청(자격 증명)을 보내기 전에 한다.
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "nvrtls/tls_provider.h"

namespace nvr::server::rtsp {

struct CameraTls {
  std::string trust = "tofu";  // pinned | ca | tofu
  std::string fingerprint;     // 소문자 hex SHA-256(끝 인증서 DER). pinned 는 관리자 값, tofu 는 첫 연결에서 배운 값
  std::string ca_pem;          // ca 의 신뢰 CA. 비면 OS 기본 저장소
  // tofu 이고 저장된 지문이 없을 때 첫 연결의 지문을 넘긴다(호출자가 cameras.tls_fingerprint 에 저장).
  std::function<void(const std::string& fingerprint)> on_learn;
};

bool validTrust(std::string_view trust);
// "AB:CD:…" · 대문자 · 공백을 소문자 hex 64자로 맞춘다. 형식이 틀리면 빈 문자열.
std::string normalizeFingerprint(std::string_view s);

// 핸드셰이크를 마친 서버의 지문을 판정한다. 받으면 nullopt, 거부면 사유 문구. ca 는 TLS 층이 이미 검증했으므로 받는다.
// tofu 이고 저장값이 없으면 on_learn 을 부르고 받는다.
std::optional<std::string> judgePeer(const CameraTls& t, const std::string& peer_fingerprint);

// 카메라 쪽 TLS 클라이언트 문맥(TLS 1.2 이상 · nvrtls 정책). ca 만 체인을 검증하고, pinned · tofu 는 judgePeer 가 판정한다.
// CA PEM 이 잘못됐으면 std::runtime_error.
std::shared_ptr<nvr::tls::TlsProvider> cameraTlsProvider(const CameraTls& t);

// 호스트가 IP 리터럴인가(SNI 를 싣지 않는다 — RFC 6066).
bool isIpLiteral(const std::string& host);

}  // namespace nvr::server::rtsp
