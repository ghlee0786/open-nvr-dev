#pragma once
// 이중화 일회용 조인 토큰(PRD R17.4 「노드 간은 mTLS 만」 의 예외 · Q51 「가」 · R22.13 창 7). 첫 노드가 발급하고(nvr-server
// cluster join-token), 합류 노드 · 증인이 설치 마법사에 붙여 넣는다. 7444 의 인증서 없는 등록 경로는 살아 있는 토큰이 있을
// 때만 열리고(anyLive — nvrtls TlsConfig::enroll_open), 토큰 비밀이 맞을 때 한 번만 받는다(consume).
// 형식: "nvrj1." + base64(JSON {url: 첫 노드 7444 주소, ca_fp: 클러스터 CA 인증서 DER 의 SHA-256 hex, secret, exp_us}).
// 첫 노드는 비밀의 해시만 nvr.db 로컬 값(cluster_state — 복제 · oplog 없음)에 둔다. 토큰 값은 로그 · 감사 · 설치 기록에 넣지 않는다.
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "db/database.h"

namespace nvr::server::cluster {

inline constexpr char kJoinTokensKey[] = "cluster.join_tokens";
inline constexpr auto kJoinTokenTtl = std::chrono::minutes(60);

struct JoinToken {
  std::string url;     // 첫 노드의 노드 간 주소(https://host:7444)
  std::string ca_fp;   // 클러스터 CA 지문(SHA-256 hex) — 합류 쪽이 서버 인증서를 이것으로 고정 확인한다
  std::string secret;  // 32바이트 난수(base64)
  int64_t exp_us = 0;
};

std::string encodeJoinToken(const JoinToken& t);
std::optional<JoinToken> decodeJoinToken(std::string_view s);

enum class JoinCheck { Ok, Missing, Unknown, Used, Expired };
const char* joinCheckName(JoinCheck c);

class JoinTokenStore {
 public:
  explicit JoinTokenStore(db::Database& db, std::function<int64_t()> now_us = {});
  // 새 토큰(만료 kJoinTokenTtl). 저장은 비밀의 SHA-256 만. 쓴 · 만료된 지 하루 지난 기록은 이때 지운다.
  JoinToken issue(const std::string& url, const std::string& ca_fp);
  // 비밀이 살아 있는 토큰이면 used 로 바꾸고 Ok(한 번만). 빈 값 Missing · 모르는 값 Unknown · 쓴 것 Used · 지난 것 Expired.
  JoinCheck consume(std::string_view secret);
  // 쓰지 않았고 만료되지 않은 토큰이 있는가(등록 경로를 열지)
  bool anyLive();

 private:
  int64_t now() const;
  db::Database& db_;
  std::function<int64_t()> now_;
};

// 클러스터 CA 인증서 PEM 의 지문(SHA-256 hex). PEM 이 아니면 "".
std::string caFingerprint(std::string_view ca_pem);
bool caFingerprintMatches(std::string_view ca_pem, std::string_view ca_fp);

}  // namespace nvr::server::cluster
