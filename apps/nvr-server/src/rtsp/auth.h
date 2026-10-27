#pragma once
// RTSP Basic · Digest(RFC 2617 / RFC 7616) 인증. MD5 는 nvrcore md5(프로토콜 호환 전용),
// SHA-256 은 호출자가 준 함수(kcrypto)로 계산한다 — 이 모듈은 암호 구현을 갖지 않는다.
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nvr::server::rtsp {

// 소문자 hex 를 돌려주는 해시 함수
using HashHex = std::function<std::string(std::string_view)>;

struct Challenge {
  std::string scheme;     // "basic" | "digest"
  std::string realm, nonce, opaque;
  std::string algorithm;  // digest: "MD5" | "SHA-256"(대문자로 맞춘다), 없으면 MD5 로 본다
  std::string qop;        // 서버가 준 목록 그대로(예 "auth,auth-int")
  bool stale = false;
};

// WWW-Authenticate 헤더 값들. 모르는 방식은 버린다.
std::vector<Challenge> parseChallenges(const std::vector<std::string>& values);

// 받을 인증 방식(PRD V10). 인증 구성(product.profile=certified)은 Digest SHA-256 만 — Basic · MD5 를 끈다.
struct AuthPolicy {
  bool basic = true;
  bool md5 = true;
};
bool allowedChallenge(const Challenge& c, const AuthPolicy& policy);

// policy 가 허용하는 것 가운데 Basic 이 있으면 Basic, 없으면 Digest SHA-256(sha256 이 있을 때) → Digest MD5.
// Basic 을 먼저 고르는 까닭: 빠른 재연결의 선제 Authorization 은 서버 상태(nonce)가 없는 Basic 만 확실히 통한다
// (mediamtx 등은 연결마다 nonce 를 새로 만든다). DECISIONS.md 참고.
std::optional<Challenge> chooseChallenge(const std::vector<Challenge>& offered, bool sha256_available,
                                         const AuthPolicy& policy = {});

// Digest response 값. qop 가 비면 RFC 2069 형식(H(HA1:nonce:HA2)).
std::string digestResponse(const HashHex& h, std::string_view user, std::string_view realm, std::string_view password,
                           std::string_view method, std::string_view uri, std::string_view nonce, std::string_view qop,
                           std::string_view nc, std::string_view cnonce);

class Authenticator {
 public:
  Authenticator(std::string user, std::string password, HashHex sha256_hex);

  // 새 challenge 를 쓴다. nc 는 1 부터 다시 센다. 고를 수 없는 방식(SHA-256 인데 함수가 없음 등)이면 false.
  bool setChallenge(Challenge c);
  void clear() { challenge_.reset(); }
  bool active() const { return challenge_.has_value(); }
  const Challenge& challenge() const { return *challenge_; }
  bool hasCredentials() const { return !user_.empty(); }
  // Authorization 헤더 값. active() 일 때만 부른다. Digest qop=auth 면 nc 를 하나 올린다.
  std::string header(std::string_view method, std::string_view uri);
  // 시험용: cnonce 를 고정한다.
  void setCnonce(std::string c) { cnonce_ = std::move(c); }

 private:
  std::string user_, password_;
  HashHex sha256_;
  std::optional<Challenge> challenge_;
  uint32_t nc_ = 0;
  std::string cnonce_;
};

}  // namespace nvr::server::rtsp
