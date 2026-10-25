#include "api/core_routes.h"

#include <kcrypto/kcrypto.h>

#include "app/config.h"
#include "clock/clock_monitor.h"
#include "cluster/cluster_service.h"
#include "db/repos.h"
#include "ingest/camera_session_manager.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

const char* kcStateName(kc_state s) {
  switch (s) {
    case KC_STATE_POWER_OFF: return "POWER_OFF";
    case KC_STATE_SELF_TEST: return "SELF_TEST";
    case KC_STATE_APPROVED: return "APPROVED";
    case KC_STATE_ERROR: return "ERROR";
  }
  return "UNKNOWN";
}

}  // namespace

void registerSystemRoutes(ApiServer& api, RouteContext& d) {
  // 수집 관리자가 없으면(시험 구성) 녹화 중 수는 0, 클러스터가 없으면 단일 노드라 언제나 active 다.
  // crypto.module_info 는 암호 모듈 형상 식별(R17.1), clock 은 시계 감시 상태(R2.4 — 감시가 없으면 null),
  // test_mode 는 시험 모드로 뜬 서버인지(운영 빌드는 언제나 false, R1.5)다.
  api.route("GET", "/api/v1/system/health", "", [&d](const Request&, Response& res, const auth::Principal&) {
    const auto cams = db::CameraRepo(*d.db).list();
    int recording = 0;
    if (d.sessions)
      for (const auto& c : cams) {
        const json diag = d.sessions->diagnostics(c.id);
        if (diag.is_object() && diag["channels"]["record"].value("state", "") == "streaming") ++recording;
      }
    sendJson(res, 200,
             {{"kcrypto_state", kcStateName(kc_get_state())},
              {"crypto", {{"state", kcStateName(kc_get_state())}, {"module_info", kc_module_info()}}},
              {"clock", d.clock ? d.clock->status() : json(nullptr)},
              {"test_mode", d.config != nullptr && d.config->test_mode},
              {"cameras", cams.size()},
              {"recording", recording},
              {"role", !d.cluster || d.cluster->isActive() ? "active" : "standby"},
              {"epoch", d.cluster ? d.cluster->epoch() : int64_t{0}}});
  });
}

}  // namespace nvr::server::api
