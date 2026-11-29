#include "api/core_routes.h"
#include "api/host_memory.h"
#include "api/volume_space.h"

#include <kcrypto/kcrypto.h>

#include "app/config.h"
#include "clock/clock_monitor.h"
#include "cluster/cluster_service.h"
#include "db/repos.h"
#include "ingest/camera_session_manager.h"
#include "integrity/identity.h"
#include "integrity/integrity_monitor.h"
#include "nvrstore/recindex.h"
#include "record/paths.h"
#include "selftest/registry.h"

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

// 볼륨 요약(S18 저장 카드): {id, role, state, total_bytes, free_bytes, measured_us} — 경로는 내지 않는다(GET /storage/volumes 는
// storage.manage). 아직 못 쟀거나 못 읽으면 바이트 값은 null, measured_us 는 마지막으로 잰 시각(잰 적 없으면 null).
json healthVolumes(nvr::store::RecIndex* index, const VolumeSpace* space) {
  json out = json::array();
  if (!index) return out;
  for (const auto& v : index->volumes()) {
    json j = {{"id", v.id}, {"role", v.role}, {"state", v.state}, {"total_bytes", nullptr}, {"free_bytes", nullptr},
              {"measured_us", nullptr}};
    // 공간은 작업 스레드가 잰 캐시만 읽는다 — 끊긴 네트워크 볼륨에서 fs::space 가 막혀도 health 가 늦지 않게
    if (const auto e = space ? space->get(record::fromUtf8(v.path)) : std::nullopt) {
      j["measured_us"] = e->measured_us;
      if (e->space) {
        j["total_bytes"] = e->space->total;
        j["free_bytes"] = e->space->free;
      }
    }
    out.push_back(std::move(j));
  }
  return out;
}

}  // namespace

void registerSystemRoutes(ApiServer& api, RouteContext& d) {
  // 수집 관리자가 없으면(시험 구성) 녹화 중 수는 0, 클러스터가 없으면 단일 노드라 언제나 active 다.
  // crypto.module_info 는 암호 모듈 형상 식별(R17.1), clock 은 시계 감시 상태(R2.4 — 감시가 없으면 null),
  // test_mode 는 시험 모드로 뜬 서버인지(운영 빌드는 언제나 false, R1.5)다.
  api.route("GET", "/api/v1/system/health", "", [&d](const Request&, Response& res, const auth::Principal&) {
    const auto cams = db::CameraRepo(*d.db).list();
    int recording = 0;
    // 카메라 상태 수 — 합이 cameras. 끈 카메라는 disabled, 수집 관리자가 없으면 켜진 카메라는 idle(연결을 열지 않음).
    json states = {{"online", 0}, {"offline", 0}, {"auth_failed", 0}, {"unsupported", 0}, {"idle", 0}, {"disabled", 0}};
    for (const auto& c : cams) {
      const std::string s = !c.enabled ? "disabled" : d.sessions ? d.sessions->cameraState(c.id) : "idle";
      states[s] = states[s].get<int>() + 1;
      if (!d.sessions) continue;
      const json diag = d.sessions->diagnostics(c.id);
      if (diag.is_object() && diag["channels"]["record"].value("state", "") == "streaming") ++recording;
    }
    // CPU · 메모리(U-054 K3 ⑨) — cpu 는 노드 부하 표본(첫 표본 · 측정기 없음이면 null), memory 는 이 기계 물리 메모리.
    json cpu = nullptr, memory = nullptr;
    if (d.node_load)
      if (const json l = d.node_load(); l.is_object() && l.contains("cpu_pct") && l["cpu_pct"].is_number())
        cpu = {{"percent", l["cpu_pct"]}};
    if (const auto m = hostMemory(); m.total > 0 && m.available <= m.total) {
      const uint64_t used = m.total - m.available;
      memory = {{"total_bytes", m.total}, {"used_bytes", used}, {"percent", 100.0 * static_cast<double>(used) / static_cast<double>(m.total)}};
    }
    sendJson(res, 200,
             {{"kcrypto_state", kcStateName(kc_get_state())},
              {"crypto", {{"state", kcStateName(kc_get_state())}, {"module_info", kc_module_info()}}},
              {"clock", d.clock ? d.clock->status() : json(nullptr)},
              {"test_mode", d.config != nullptr && d.config->test_mode},
              {"cpu", cpu},
              {"memory", memory},
              {"cameras", cams.size()},
              {"camera_states", states},
              {"recording", recording},
              {"volumes", healthVolumes(d.recindex, d.volume_space)},
              {"role", !d.cluster || d.cluster->isActive() ? "active" : "standby"},
              {"epoch", d.cluster ? d.cluster->epoch() : int64_t{0}}});
  });

  // 형상(V5 · PRD R21.3) — 로그인 전에는 제품명 · 제품 버전만, 로그인 뒤에는 실행 파일 · kcrypto 해시 · 매니페스트 해시 ·
  // OpenSSL 버전과 무결성 구성(configuration — 무결성 감시가 없으면 빠진다)까지. 값은 읽기 전용이다.
  api.publicRoute("GET", "/api/v1/system/version", [&d](const Request& req, Response& res) {
    const auto token = ApiServer::bearerToken(req);
    if (token.empty() || !d.auth || !d.auth->validate(token)) return sendJson(res, 200, integrity::publicIdentity());
    json out = integrity::productIdentity();
    if (d.integrity_monitor) out["configuration"] = d.integrity_monitor->status().configuration;
    sendJson(res, 200, out);
  });

  // 자체시험(V8 · PRD R21.7) — 등록된 항목을 지금 돌린다. 감사 system.selftest 는 SelfTestRegistry 가 남긴다.
  api.route("POST", "/api/v1/system/selftest", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    const bool allowed = contains(p.global, "system.config") || contains(p.global, "audit.view");
    if (!allowed) return sendError(res, 403, "forbidden", "권한이 없다: system.config 또는 audit.view", {{"need", "system.config"}});
    if (!d.selftest) return sendError(res, 404, "not_found", "자체시험을 쓸 수 없는 구성이다");
    sendJson(res, 200, d.selftest->run("manual", {p.user_id, p.username, req.remote_addr}));
  });
  // 마지막 결과 읽기(시동 · 일간 · 수동) — 화면을 열 때. 항목을 돌리지 않으므로 감사도 없다(실행만 감사).
  api.route("GET", "/api/v1/system/selftest", "", [&d](const Request&, Response& res, const auth::Principal& p) {
    const bool allowed = contains(p.global, "system.config") || contains(p.global, "audit.view");
    if (!allowed) return sendError(res, 403, "forbidden", "권한이 없다: system.config 또는 audit.view", {{"need", "system.config"}});
    if (!d.selftest) return sendError(res, 404, "not_found", "자체시험을 쓸 수 없는 구성이다");
    sendJson(res, 200, d.selftest->results());
  });
}

}  // namespace nvr::server::api
