#pragma once
// Media 프로토콜 서버(계약 8, PRD R13). asio TCP(TLS 공급자가 있으면 TLS)로 자기 스레드에서 돈다.
//   HELLO 토큰 검증 → OPEN_LIVE(LiveHub 구독) · OPEN_PLAYBACK(재생 세션) · CONTROL · CLOSE · PING/PONG.
//   권한은 OPEN 마다 카메라별로 본다: OPEN 에 티켓(ticket · tickets{cam})이 있으면 티켓(서명 · 만료 · 티켓의
//   사용자 = 연결 사용자 · cam · ops · from/to), 없으면 연결 사용자의 지금 권한(LIVE · PLAYBACK · 재생 시간 제한).
//   HELLO 가 티켓이면 티켓의 세션(sid)이 연결 사용자를 정하고, 티켓 없는 OPEN 은 그 HELLO 티켓의 범위와 지금 권한을
//   함께 본다. 세션이 끝났으면 unauthorized, 잠김 등은 아래 상태 가드를 토큰 연결과 같이 탄다.
//   연결 상한: 수락 → 핸드셰이크 → HELLO 5초, 미인증 연결 IP 별 8 · 전체 256, HELLO 실패 IP 별 1분 10회면
//   60초 거절, payload 인증 전 4 KiB · 뒤 64 KiB, C→S 초당 100건(순간 200), 열린 스트림 256(prefetch 64).
//   라이브 FRAME 은 nvrcore encodeFrame 의 시각 확장(rx_us · tx_us, 둘 다 nvr::monotonicUs)을 싣는다
//   (PRD R13.3.1 · R18 측정). tx_us 는 소켓에 넘기기 직전에 채운다. 재생 FRAME 은 확장이 없다.
//   OPEN_LIVE{prefetch:true} 는 채널 · GOP 캐시만 잡고 STREAM_INFO 만 보낸다. 라이브 CONTROL 은 play · pause 다.
//   권한 회수 · 주기 재검증(R8.8 · R13.6)은 media/revocation.h — 연결 · 스트림을 색인에 올리고 회수 명령을 받는다.
//   세션 상태 가드(R8.5 · R8.6): 잠긴 세션 · 비밀번호 변경 대기 · 금지 이름 변경 대기 토큰의 HELLO 는 ERROR{session_locked ·
//   password_change_required · rename_required, fatal:true} 로 닫는다. 열린 연결의 세션이 잠기면 ERROR{session_locked}
//   뒤 FRAME 을 멈추고(조작 잠금은 라이브 유지 · 재생 OPEN · CONTROL 거부) 풀리면 다시 보낸다. 조작 잠금 세션의 새 HELLO 는
//   라이브를 위해 받는다(재생 전용 티켓은 session_locked 로 닫는다, 결정 N).
#include <cstdint>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "auth/auth.h"
#include "live/ladder.h"
#include "live/live_hub.h"
#include "media/ticket.h"
#include "nvrcore/media_protocol.h"
#include "nvrstore/keys.h"
#include "nvrstore/recindex.h"
#include "nvrtls/tls_provider.h"

namespace nvr::server::media {

struct MediaDeps {
  auth::AuthService& auth;
  auth::PermissionEvaluator& perms;
  live::LiveHub& live;
  nvr::store::RecIndex& index;
  nvr::store::KeyRing& keys;
  // 계약 밖 확장 — 없으면 티켓 HELLO 는 unauthorized, tile_px 는 무시(auto=sub)한다.
  ITicketKeys* tickets = nullptr;
  live::ILadderSource* ladder = nullptr;
  // nullptr 이면 평문 TCP 다 — allow_plain(시험 fixture 전용)이 아니면 빌드 종류와 상관없이 start 가 거부한다(결정 H).
  std::shared_ptr<nvr::tls::TlsProvider> tls;
  bool allow_plain = false;
  // HELLO_OK 에 싣는 노드 정보. epoch 가 없으면 0.
  std::string node_id;
  std::function<int64_t()> epoch;
  nlohmann::json versions = nlohmann::json::object();
  // 권한 회수(PRD R8.8 · R13.6, media/revocation.h). revalidate_ms 가 0 이면 AuthService 정책의 revalidate_s 주기다.
  // revalidate_ms · no_revoke_notify(알림 구독을 걸지 않는다) · now_us(재생 하한 시계, 없으면 nvr::nowUs)는 시험용 조절점.
  int revalidate_ms = 0;
  bool no_revoke_notify = false;
  std::function<int64_t()> now_us;
  auth::AuditLog* audit = nullptr;  // perm.revoke · client.* · auth.token_reuse 를 쓸 곳. 없으면 AuthService 에 걸린 감사
  // 접속 허용 · 차단 목록(netfilter, V6) — TCP 를 받은 직후 · TLS 전에 출발지 IP 로 부른다. false 면 바로 닫는다.
  std::function<bool(const std::string& ip)> accept_filter;
  // HELLO 토큰이 받아들여지지 않은 까닭(auth.token_reuse 의 reason: revoked · expired · unknown)을 토큰 해시로 묻는다.
  // 없거나 빈 값을 돌려주면 unknown.
  std::function<std::string(const std::string& token_hash)> token_reject_reason;
};

// 라이브 프레임의 서버 내부 지연(tx_us − rx_us, catch_up 제외) 최근 표본의 분포
struct LatencyStats {
  size_t count = 0;
  int64_t p50_us = 0, p95_us = 0, p99_us = 0, max_us = 0;
};
// 진단 응답의 server_latency(PRD R18.4): {count, p50_us, p95_us, p99_us, max_us}
nlohmann::json latencyJson(const LatencyStats& s);

// 라이브 시작의 서버 구간(OPEN_LIVE 수신 → 첫 표시용 FRAME 을 TLS 에 넘김, 서버 단조 시계, PRD R18.4). 첫 표시 프레임이
// OPEN_LIVE 전에 허브에 와 있었으면(GOP 캐시) warm, 뒤에 왔으면(채널을 새로 열거나 다음 IDR 을 기다림) cold.
struct LiveStartStats {
  LatencyStats warm, cold;
};
// 진단 응답의 server_live_start: {warm:{…}, cold:{…}}(각각 latencyJson 모양)
nlohmann::json liveStartJson(const LiveStartStats& s);

class MediaServer {
 public:
  explicit MediaServer(MediaDeps deps);
  ~MediaServer();
  MediaServer(const MediaServer&) = delete;
  MediaServer& operator=(const MediaServer&) = delete;

  // port 0 이면 OS 가 고른다. 열지 못하거나 평문을 받지 않는 구성에 TLS 공급자가 없으면 false.
  bool start(const std::string& host, uint16_t port);
  void stop();
  uint16_t port() const;
  LatencyStats liveLatency() const;
  // 그 카메라 라이브 프레임만의 분포(진단 화면 S7-06). 보낸 적이 없으면 count 0.
  LatencyStats liveLatency(const std::string& camera) const;
  // 그 카메라의 라이브 시작 표본. prefetch 로 열었다가 play 한 것은 세지 않는다.
  LiveStartStats liveStart(const std::string& camera) const;
  // 자체시험(V8 media 항목): 수신 소켓이 열려 있고 io 스레드가 도는가. detail = 포트 · 연결(세션) 수.
  bool selfTest(std::string* detail) const;
  // 그 사용자의 열린 영상 스트림 [{token_hash, stream_id, kind:"live"|"playback", cameras}](S12) — io 스레드에서 읽어 온다(2초 안에
  // 못 받으면 빈 배열). token_hash 는 부르는 쪽이 session_id 로 바꾸고 내보내지 않는다.
  nlohmann::json userStreams(const std::string& user_id);
  // 노드가 임대를 잃었다(fenced, PRD R7.3): 곧바로 새 HELLO · OPEN 을 ERROR{node_fenced, active_url} 로 거절하고, 열린 연결은
  // grace 뒤 ERROR{node_fenced} 로 닫는다. false 로 부르면(유예 안에 다시 Active) 닫기를 취소하고 다시 받는다. 어느 스레드에서나.
  void setFenced(bool fenced, std::chrono::milliseconds grace, const std::string& active_url);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace nvr::server::media
