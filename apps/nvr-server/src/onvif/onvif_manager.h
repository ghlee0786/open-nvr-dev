#pragma once
// 카메라 기능 조사를 돌리고 결과를 cameras 에 저장한다(PRD R5.2). 재시작 때는 조사하지 않은 카메라만 조사한다.
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

#include "api/api_server.h"
#include "common/common/interfaces.h"
#include "db/database.h"
#include "onvif/discovery.h"

namespace nvr::server::onvif {

class OnvifManager {
 public:
  // secrets 가 없거나 비밀번호를 풀지 못하면 빈 비밀번호로 조사한다. discovery 는 discover 가 Probe 를 보낼 곳(설정 onvif.discovery).
  OnvifManager(db::Database& db, ISecretBox* secrets, DiscoveryOptions discovery = {});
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
  // onvif_url 이 있고 probe_state 가 빈 카메라만 probeAsync 한다. 처음 부를 때 1시간 주기 시각 측정(refreshTimeOffsets)도 띄운다.
  void startupCheck();

  // 카메라 시각 오차를 인증 없는 GetSystemDateAndTime 으로 재어(왕복 시간의 절반을 반영) cameras.time_offset_ms 에 둔다.
  // WS-Security Created 용이고 녹화 시각에는 쓰지 않는다(R5.2 · R2.4). 등록(조사) 때 · 1시간마다 · SOAP 인증이 거절됐을 때 부른다.
  // 응답이 없으면 nullopt(값은 그대로). 카메라가 없으면 std::out_of_range.
  std::optional<int64_t> measureTimeOffset(const std::string& id);
  // onvif_url 이 있는 카메라 중 1시간 넘게 재지 않은 것을 잰다.
  void refreshTimeOffsets();
  // cameras.rtsp_cache 의 채널마다 sdp 를 지운다 — 다음 RTSP 연결은 DESCRIBE 부터(R3.4-1 캐시 무효화). 재조사 뒤에 스스로
  // 부르고, 인코더 · 프로파일 설정(Set*Configuration)을 바꾼 뒤에도 부른다. 수집 쪽은 다음 reconcile 때 메모리 캐시에서도 지운다.
  void invalidateSdp(const std::string& id);

  // 계약 밖 — WS-Discovery 결과(DiscoveredDevice JSON)에 같은 EPR 또는 host 로 등록된 카메라 id 를 "camera_id" 로 붙인다.
  nlohmann::json discover(int timeout_ms);

 private:
  db::Database& db_;
  ISecretBox* secrets_;
  const DiscoveryOptions discovery_;
  std::mutex mu_;
  std::map<std::string, nlohmann::json> progress_;
  std::map<std::string, std::jthread> workers_;
  std::map<std::string, std::chrono::steady_clock::time_point> offset_checked_;  // 마지막 시각 측정
  std::jthread refresher_;  // 마지막에 선언 — 먼저 멈춘다
};

// POST /api/v1/discovery/scan · GET /api/v1/discovery/:scan_id · POST /api/v1/discovery/probe(camera.discover),
// POST · GET /api/v1/cameras/:id/probe(camera.manage)
void registerRoutes(api::ApiServer& api, OnvifManager& mgr);

}  // namespace nvr::server::onvif
