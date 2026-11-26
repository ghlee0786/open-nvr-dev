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

// 받을 인증 방식(PRD V10 · R15). Basic 은 카메라별 allow_basic_auth 를 켠 때만(기본 끔 — 비밀번호가 평문으로 오간다).
// 인증 구성(product.profile=certified)은 Digest SHA-256 만 — Basic · MD5 를 끈다.
struct AuthPolicy {
  bool basic = false;
  bool md5 = true;
};
bool allowedChallenge(const Challenge& c, const AuthPolicy& policy);
// 제시한 방식이 Basic 뿐이고 policy 가 Basic 을 막았다 — 자격 증명을 보내지 않고 실패 분류 basic_only 로 알린다.
bool basicOnly(const std::vector<Challenge>& offered, const AuthPolicy& policy);

// policy 가 허용하는 것 가운데 Digest SHA-256(sha256 이 있을 때) → Digest MD5 → Basic 순(R15 카메라 자격 증명 보호).
// 빠른 재연결의 선제 Authorization 은 캐시한 Digest nonce 로 하고, 서버가 거절하면 새 challenge 로 한 번 더 한다.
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
