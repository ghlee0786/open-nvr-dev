#pragma once
// 클라이언트에 알리는 Media 주소(GET /cameras/{id}/media-endpoint · POST /media-endpoints 의 url, PRD R12.2).
#include <httplib.h>

#include <string>
#include <vector>

#include "app/config.h"

namespace nvr::server::app {

// cluster.media_url 이 있으면 그대로, 없으면 tls://<호스트>:<media_port>. 호스트는 요청의 Host 가 활성 인증서 SAN(cert_san,
// "DNS:…" 꼴)의 이름이면 그 이름, 아니면 요청이 닿은 서버 주소다 — Host 헤더를 그대로 믿지 않는다.
std::string advertisedMediaUrl(const Config& cfg, const std::vector<std::string>& cert_san, const httplib::Request& req);

}  // namespace nvr::server::app
