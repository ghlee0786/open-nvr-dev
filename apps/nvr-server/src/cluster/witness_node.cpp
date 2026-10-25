#include "cluster/witness_node.h"

#include <chrono>
#include <thread>

#include "nvrcore/log.h"

namespace nvr::server::cluster {

int runWitness(api::ApiServer& api, WitnessConfig cfg, const std::string& bind, uint16_t port,
               const std::atomic<bool>& stop) {
  const std::string secret = cfg.secret;
  WitnessService witness(api, std::move(cfg));
  // 증인에는 사용자 · 로그인이 없다 — 상태 조회는 노드 사이 비밀로만 연다(없으면 다른 서버처럼 401).
  api.publicRoute("GET", "/api/v1/system/health", [secret](const httplib::Request& req, httplib::Response& res) {
    // 길이가 같으면 끝까지 비교한다(비밀 값을 시간 차로 알아내지 못하게).
    const std::string got = req.get_header_value("X-NVR-Cluster-Secret");
    unsigned char diff = got.size() == secret.size() ? 0 : 1;
    for (size_t i = 0; i < got.size() && i < secret.size(); ++i)
      diff |= static_cast<unsigned char>(got[i] ^ secret[i]);
    if (secret.empty() || diff != 0)
      return api::sendError(res, 401, "unauthorized", "클러스터 비밀(X-NVR-Cluster-Secret)이 맞지 않다");
    api::sendJson(res, 200, {{"status", "ok"}, {"role", "witness"}});
  });
  if (!api.start(bind, port)) {
    nvr::log::json({{"level", "error"}, {"event", "server.api_listen_failed"}, {"bind", bind}, {"port", port}});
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
