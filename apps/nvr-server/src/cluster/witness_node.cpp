#include "cluster/witness_node.h"

#include <chrono>
#include <thread>

#include "nvrcore/log.h"

namespace nvr::server::cluster {

int runWitness(api::ApiServer& api, WitnessConfig cfg, const std::string& bind, uint16_t port,
               const std::atomic<bool>& stop, const std::function<void(const api::ApiServer&)>& print_routes) {
  const std::vector<std::string> members = cfg.members;
  WitnessService witness(api, std::move(cfg));
  // 증인에는 사용자 · 로그인이 없다 — 상태 조회도 members 의 노드 인증서로만 연다.
  api.publicRoute("GET", "/api/v1/system/health", [members](const httplib::Request& req, httplib::Response& res) {
    if (requirePeer(req, res, members)) api::sendJson(res, 200, {{"status", "ok"}, {"role", "witness"}});
  });
  if (print_routes) {
    print_routes(api);
    return 0;
  }
  if (!api.start(bind, port)) {
    nvr::log::json({{"level", "error"}, {"event", "server.peer_listen_failed"}, {"bind", bind}, {"port", port}});
    return 1;
  }
  nvr::log::json({{"event", "server.start"}, {"role", "witness"}, {"port", port}});
  // 시그널 처리기는 대기를 깨울 수 없으므로 짧게 깨어 stop 을 본다(runServer 의 주 루프와 같은 방식).
  while (!stop) {
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    nvr::log::get()->flush();
  }
  nvr::log::json({{"event", "server.stop"}, {"role", "witness"}});
  api.stop();  // 라우트가 witness 를 쓰므로 먼저 멈춘다
  return 0;
}

}  // namespace nvr::server::cluster
