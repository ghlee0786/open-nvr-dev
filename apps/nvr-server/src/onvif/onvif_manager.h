#pragma once
// 카메라 기능 조사를 돌리고 결과를 cameras 에 저장한다(PRD R5.2). 재시작 때는 조사하지 않은 카메라만 조사한다.
#include <map>
#include <mutex>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

#include "api/api_server.h"
#include "common/common/interfaces.h"
#include "db/database.h"

namespace nvr::server::onvif {

class OnvifManager {
 public:
  // secrets 가 없거나 비밀번호를 풀지 못하면 빈 비밀번호로 조사한다.
  OnvifManager(db::Database& db, ISecretBox* secrets);
  // 돌고 있는 조사가 끝날 때까지 기다린다.
  ~OnvifManager();
  OnvifManager(const OnvifManager&) = delete;
  OnvifManager& operator=(const OnvifManager&) = delete;

  // 조사하고 CameraRepo::updateFields 로 저장한다. 결과는 probeDevice 와 같다. 카메라가 없으면 std::out_of_range.
  nlohmann::json probeCamera(const std::string& id);
  // 별도 스레드에서 probeCamera. 이미 그 카메라를 조사 중이면 아무것도 하지 않는다.
  void probeAsync(const std::string& id);
  // {"camera_id","state":"idle|running|done","steps"?,"probe_state","probed_us"?,"error"?}
  // 이 프로세스에서 조사한 적이 없으면 DB 의 probe_state 로 답한다(state 는 probe_state 가 있으면 done, 없으면 idle).
  nlohmann::json probeProgress(const std::string& id);
  // onvif_url 이 있고 probe_state 가 빈 카메라만 probeAsync 한다.
  void startupCheck();

  // 계약 밖 — WS-Discovery 결과(DiscoveredDevice JSON)에 같은 EPR 또는 host 로 등록된 카메라 id 를 "camera_id" 로 붙인다.
  nlohmann::json discover(int timeout_ms);

 private:
  db::Database& db_;
  ISecretBox* secrets_;
  std::mutex mu_;
  std::map<std::string, nlohmann::json> progress_;
  std::map<std::string, std::jthread> workers_;
};

// POST /api/v1/discovery/scan · GET /api/v1/discovery/:scan_id · POST /api/v1/discovery/probe(camera.discover),
// POST · GET /api/v1/cameras/:id/probe(camera.manage)
void registerRoutes(api::ApiServer& api, OnvifManager& mgr);

}  // namespace nvr::server::onvif
