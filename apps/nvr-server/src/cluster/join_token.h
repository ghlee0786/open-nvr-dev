#pragma once
// 이중화 일회용 조인 토큰(PRD R17.4 「노드 간은 mTLS 만」 의 예외 · Q51 「가」 · R22.13 창 7). 첫 노드가 발급하고(nvr-server
// cluster join-token), 합류 노드 · 증인이 설치 마법사에 붙여 넣는다. 7444 의 인증서 없는 등록 경로는 살아 있는 토큰이 있을
// 때만 열리고(anyLive — nvrtls TlsConfig::enroll_open), 토큰 비밀이 맞을 때 한 번만 받는다(consume).
// 형식: "nvrj1." + base64(JSON {url: 첫 노드 7444 주소, ca_fp: 클러스터 CA 인증서 DER 의 SHA-256 hex, node_fp: 첫 노드 노드
// 인증서(끝 인증서) DER 의 SHA-256 hex, secret, exp_us}).
// 첫 노드는 비밀의 해시만 nvr.db 로컬 값(cluster_state — 복제 · oplog 없음)에 둔다. 토큰 값은 로그 · 감사 · 설치 기록에 넣지 않는다.
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

#include "db/database.h"

namespace nvr::tls {
class CertStore;
}
namespace nvr::server::api {
class ApiServer;
}
namespace nvr::server::auth {
struct AuditEvent;
}

namespace nvr::server::cluster {

inline constexpr char kJoinTokensKey[] = "cluster.join_tokens";
// 기본 유효 기간 — 시험용 1년(사용자 U-051). 운영 전에는 설정 cluster.join_token_ttl_s 를 3600 이하로 줄인다(PRD R17.4 예외).
inline constexpr auto kJoinTokenTtl = std::chrono::seconds(365LL * 86'400);

struct JoinToken {
  std::string url;     // 첫 노드의 노드 간 주소(https://host:7444)
  std::string ca_fp;   // 클러스터 CA 지문(SHA-256 hex) — 합류 쪽이 서버 인증서를 이것으로 고정 확인한다
  std::string secret;  // 32바이트 난수(base64)
  int64_t exp_us = 0;
  std::string node_fp;  // 첫 노드 7444 노드 인증서 지문 — 합류 쪽이 비밀을 보내기 전에 핸드셰이크에서 고정 확인한다
};

std::string encodeJoinToken(const JoinToken& t);
std::optional<JoinToken> decodeJoinToken(std::string_view s);

enum class JoinCheck { Ok, Missing, Unknown, Used, Expired };
const char* joinCheckName(JoinCheck c);

class JoinTokenStore {
 public:
  explicit JoinTokenStore(db::Database& db, std::function<int64_t()> now_us = {});
  // 새 토큰(만료 ttl 뒤). 저장은 비밀의 SHA-256 만. 쓴 · 만료된 지 하루 지난 기록은 이때 지운다.
  JoinToken issue(const std::string& url, const std::string& ca_fp, std::chrono::seconds ttl = kJoinTokenTtl);
  // 비밀이 살아 있는 토큰이면 used 로 바꾸고 Ok(한 번만). 빈 값 Missing · 모르는 값 Unknown · 쓴 것 Used · 지난 것 Expired.
  JoinCheck consume(std::string_view secret);
  // 쓰지 않았고 만료되지 않은 토큰이 있는가(등록 경로를 열지)
  bool anyLive();

 private:
  int64_t now() const;
  db::Database& db_;
  std::function<int64_t()> now_;
};

// 7444 등록 처리기 POST /api/v1/cluster/join(인증서 없는 연결 — 피어 문 ApiServer::requirePeerCert 가 이 경로만 통과시킨다).
// 요청 {secret, node_id, url, role: member · witness, csr} → 토큰을 consume 하고(한 번만) 클러스터 CA 로 CSR 에 노드 인증서를
// 발급, 200 {chain_pem, ca_pem, cluster: cluster_info()}. 토큰 거부는 403 join_refused{reason: token_*}, 형식 오류는 400.
// 성공하면 on_joined(node_id, url, role) — 서버는 ClusterService::allowPeer 와 설정 기록 · MAC 다시 봉인을 한다.
// 감사 cluster.join(ok · failed + 사유, 대상 node_id) — 토큰 비밀은 감사 · 응답 · 로그에 넣지 않는다.
struct JoinRouteDeps {
  JoinTokenStore* store = nullptr;
  nvr::tls::CertStore* certs = nullptr;  // 클러스터 CA 키를 가진 이 노드의 노드 인증서 저장소
  std::function<nlohmann::json()> cluster_info;
  std::function<void(const std::string& node_id, const std::string& url, const std::string& role)> on_joined;
  std::function<void(const auth::AuditEvent&)> audit;
};
void registerJoinRoute(api::ApiServer& peer_api, JoinRouteDeps deps);

// 등록된 노드를 nvr-server.json 에 남긴다: member 는 cluster.peers(설치 때 주소만 적은 자리 — url 이 같은 항목 — 에 node_id 를
// 채우고, 없으면 더함), witness 는 cluster.witness. 다른 키는 그대로. 부른 쪽이 설정 MAC 을 다시 봉인한다.
bool rememberJoinedPeer(const std::filesystem::path& config_file, const std::string& node_id, const std::string& url,
                        const std::string& role);

// 합류 쪽(J3). 둘 다 체인 검증 대신 토큰 지문으로 고정한다 — TLS 핸드셰이크 직후 서버 끝 인증서 SHA-256 이 node_fp 와 다르면
// 요청(토큰 비밀 포함)을 한 바이트도 보내지 않고 끊는다(reason node_fp_mismatch).
struct JoinOutcome {
  bool ok = false;
  std::string reason;      // ok · bad_url · token_expired · unreachable · node_fp_mismatch · join_refused:<사유> · ca_fp_mismatch · ...
  nlohmann::json cluster;  // 첫 노드가 돌려준 클러스터 정보
};
// 키 · CSR 을 만들어 POST /api/v1/cluster/join. 응답의 클러스터 CA 지문이 ca_fp 와 같을 때만 노드 인증서를 활성으로, CA 를 신뢰로
// 저장한다(다르면 아무 인증서도 저장하지 않는다).
JoinOutcome joinCluster(const JoinToken& t, const std::string& node_id, const std::string& self_url, const std::string& role,
                        nvr::tls::CertStore& certs, int timeout_ms = 10000);
// --probe-peer(설치 마법사 창 7 [연결 시험]): 고정 확인만 하고 요청은 보내지 않는다(토큰을 쓰지 않는다 · 감사 없음).
JoinOutcome probePeer(const JoinToken& t, int timeout_ms = 5000);

// 클러스터 CA 인증서 PEM 의 지문(SHA-256 hex). PEM 이 아니면 "".
std::string caFingerprint(std::string_view ca_pem);
bool caFingerprintMatches(std::string_view ca_pem, std::string_view ca_fp);

}  // namespace nvr::server::cluster
