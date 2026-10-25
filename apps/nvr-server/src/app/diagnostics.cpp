#include "app/diagnostics.h"

#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <stdexcept>

#include "app/config.h"
#include "app/diag_package.h"
#include "app/doctor.h"
#include "clock/clock_monitor.h"
#include "cluster/cluster_service.h"
#include "db/repos.h"
#include "ingest/camera_session_manager.h"
#include "nvrcore/log.h"
#include "nvrcore/time.h"

namespace nvr::server::app {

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

// GET /system/health(api/routes_system.cpp)와 같은 필드. 그 라우트는 본문을 람다 안에 두어 부를 수 없으므로 같은 계산을
// 여기서 한다 — 그쪽 필드를 바꾸면 여기도 고친다.
json healthJson(const api::RouteContext& d) {
  const auto cams = db::CameraRepo(*d.db).list();
  int recording = 0;
  if (d.sessions)
    for (const auto& c : cams) {
      const json diag = d.sessions->diagnostics(c.id);
      if (diag.is_object() && diag["channels"]["record"].value("state", "") == "streaming") ++recording;
    }
  return {{"kcrypto_state", kcStateName(kc_get_state())},
          {"crypto", {{"state", kcStateName(kc_get_state())}, {"module_info", kc_module_info()}}},
          {"clock", d.clock ? d.clock->status() : json(nullptr)},
          {"test_mode", d.config != nullptr && d.config->test_mode},
          {"cameras", cams.size()},
          {"recording", recording},
          {"role", !d.cluster || d.cluster->isActive() ? "active" : "standby"},
          {"epoch", d.cluster ? d.cluster->epoch() : int64_t{0}}};
}

// 내려받을 파일 이름의 시각 — "20261025T231727Z"
std::string stamp(int64_t us) {
  std::string s = nvr::isoUtc(us).substr(0, 19);
  s.erase(std::remove_if(s.begin(), s.end(), [](char c) { return c == '-' || c == ':'; }), s.end());
  return s + "Z";
}

}  // namespace

void registerDiagnosticsRoutes(api::ApiServer& api, api::RouteContext& d) {
  api.route("POST", "/api/v1/system/diagnostics", "system.config",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              json b;
              try {
                b = api::body(req);
              } catch (const std::exception&) {
                return api::sendError(res, 400, "bad_request", "본문이 JSON 이 아니다");
              }
              const json reason = b.is_object() ? b.value("reason", json()) : json();
              if (!reason.is_string() || reason.get<std::string>().find_first_not_of(" \t\r\n") == std::string::npos)
                return api::sendError(res, 400, "bad_request", "reason(사유)이 필요하다", {{"field", "reason"}});
              const json password = b.value("password", json());
              if (!password.is_null() && !password.is_string())
                return api::sendError(res, 400, "bad_request", "password 는 문자열이다", {{"field", "password"}});
              const std::string pw = password.is_string() ? password.get<std::string>() : std::string();

              // 방금 쓴 로그 줄까지 패키지에 들어가게 먼저 내보낸다.
              nvr::log::get()->flush();
              diag::Inputs in;
              in.created_us = nvr::nowUs();
              in.health = healthJson(d);
              in.doctor = doctorSnapshot(d);
              in.selftest = diag::selftestJson();
              in.config = d.config ? diag::configJson(*d.config) : json(nullptr);
              in.cameras = diag::camerasJson(db::CameraRepo(*d.db).list());
              if (d.config) in.log_dir = d.config->log_dir;
              if (auto dir = diag::executableDir(); !dir.empty()) in.release_dirs.push_back(dir);
              const auto pkg = diag::build(in);
              // 패키지 비밀번호의 PBKDF2 반복 수는 서버의 비밀번호 해시 정책(password_iterations)을 따른다.
              const uint32_t iterations = d.config ? d.config->password_iterations : 600000;
              const std::string out = pw.empty() ? pkg.zip : diag::encrypt(pkg.zip, pw, iterations);
              const std::string sha256 = diag::sha256Hex(out);

              auth::AuditEvent e;
              e.action = "system.diagnostics";
              e.user_id = p.user_id;
              e.username = p.username;
              e.ip = req.remote_addr;
              e.reason = reason.get<std::string>();
              e.detail = {{"files", pkg.entries.size()}, {"sha256", sha256}, {"encrypted", !pw.empty()}};
              // 감사를 남기지 못하면 패키지를 내주지 않는다.
              if (!d.audit->write(e)) return api::sendError(res, 503, "audit_full", "감사 저장소가 가득 찼다");

              const std::string name = "diagnostics-" + stamp(in.created_us) + (pw.empty() ? ".zip" : ".zip.nvrdiag");
              res.status = 200;
              res.set_header("Content-Disposition", "attachment; filename=\"" + name + "\"");
              res.set_header("X-Package-SHA256", sha256);
              res.set_content(out, pw.empty() ? "application/zip" : "application/octet-stream");
            });
}

}  // namespace nvr::server::app
