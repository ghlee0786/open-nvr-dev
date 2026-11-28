#include "api/core_routes.h"

#include <kcrypto/kcrypto.h>

#include <filesystem>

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

// 볼륨 요약(S18 저장 카드): {id, role, state, total_bytes, free_bytes} — 경로는 내지 않는다(GET /storage/volumes 는 storage.manage).
// 공간을 읽지 못하면 두 바이트 값은 null.
json healthVolumes(nvr::store::RecIndex* index) {
  json out = json::array();
  if (!index) return out;
  for (const auto& v : index->volumes()) {
    json j = {{"id", v.id}, {"role", v.role}, {"state", v.state}, {"total_bytes", nullptr}, {"free_bytes", nullptr}};
    std::error_code ec;
    const auto sp = std::filesystem::space(record::fromUtf8(v.path), ec);
    if (!ec && sp.capacity > 0) {
      j["total_bytes"] = sp.capacity;
      j["free_bytes"] = sp.available;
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
              {"volumes", healthVolumes(d.recindex)},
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
