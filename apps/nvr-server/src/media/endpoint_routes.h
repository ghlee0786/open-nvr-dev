#pragma once
// GET /api/v1/cameras/:id/media-endpoint?mode=live|playback&from=&to= (PRD R19.5 · R19.9)
//   → {"endpoints":[{"url","node_id","from_us","to_us","ticket","alternates"}],"ticket"}
// 권한(LIVE/PLAYBACK)과 재생 시간 제한을 반영한 티켓을 발급한다. 라이브는 자기 Media 주소 하나. 재생은 녹화 위치 표로 구간을
// 나눠 노드마다 endpoint 를 주고(PRD R7.5 · H4-4), 다른 노드의 티켓은 그 노드가 자기 키로 낸다(노드마다 aud 가 다르다, R19.6).
// 맨 위 "ticket" 은 첫 endpoint 의 티켓(옛 클라이언트).
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "api/api_server.h"
#include "auth/auth.h"
#include "media/ticket.h"

namespace nvr::server::media {

// 녹화 위치 표의 한 구간(재생 endpoint 를 나눌 때)
struct PlaybackLocation {
  std::string node;
  int64_t from_us = 0, to_us = -1;  // -1 = 녹화 중
  bool closed = false;              // 무결성 검증을 통과한 구간(파일 상태 closed)
  bool active = false;              // 그 시각 그 노드가 Active 였다
};

struct EndpointOptions {
  std::string media_url;  // "tls://<자기 주소>:7081"
  std::string node_id;
  // 있으면 media_url 대신 요청마다 이 주소를 준다(app/media_address.h).
  std::function<std::string(const httplib::Request&)> media_url_for;
  // 지금 perm_epoch — 티켓의 rv(결정 Q). 없으면 rv 를 싣지 않아 받는 쪽이 늘 지금 권한으로 다시 판정한다.
  std::function<int64_t()> perm_epoch;
  // 노드를 넘는 재생(R7.5 · H4-4). locations 가 없거나 빈 목록이면 자기 endpoint 하나.
  // 그 카메라의 [from, to] 와 겹치는 구간(자기 노드 포함)
  std::function<std::vector<PlaybackLocation>(const std::string& camera, int64_t from, int64_t to)> locations;
  std::function<std::string(const std::string& node)> node_media_url;  // 그 노드의 Media 주소
  // 그 노드에 노드 간 POST /cluster/tickets(body = 티켓 요청)로 티켓을 받는다. nullopt = 닿지 않음
  std::function<std::optional<std::string>(const std::string& node, const nlohmann::json& body)> peer_ticket;
};

// 노드 간 POST /api/v1/cluster/tickets — 본문 {u, sid, cam, ops, from, to} 로 이 노드 키의 티켓을 낸다(유효 60초 · rv 는 이 노드의
// perm_epoch). 본문이 틀리면 nullopt. 요청한 노드는 그 사용자의 권한 · 재생 제한을 이미 걸었다.
std::optional<std::string> issuePeerTicket(const nlohmann::json& body, ITicketKeys& keys, int64_t rv);

void registerEndpointRoutes(api::ApiServer& api, auth::PermissionEvaluator& perms, ITicketKeys& keys,
                            EndpointOptions opts);

}  // namespace nvr::server::media
