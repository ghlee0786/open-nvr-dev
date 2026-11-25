#include <kcrypto/kcrypto.h>

#include <stdexcept>

#include "api/core_routes.h"
#include "cluster/cluster_service.h"
#include "config_backup/config_backup.h"
#include "nvrcore/encoding.h"
#include "nvrcore/log.h"
#include "record/paths.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

void auditConfig(const RouteContext& d, const Request& req, const auth::Principal& p, const std::string& action,
                 const std::string& result, const std::string& reason, const json& detail) {
  if (!d.audit) return;
  auth::AuditEvent e;
  e.action = action;
  e.user_id = p.user_id;
  e.username = p.username;
  e.ip = req.remote_addr;
  e.target = "config";
  e.result = result;
  e.reason = reason;
  e.detail = detail;
  d.audit->write(e);
}

std::string formValue(const Request& req, const std::string& key) {
  if (req.form.has_field(key)) return req.form.get_field(key);
  if (req.form.has_file(key)) return req.form.get_file(key).content;
  return {};
}

}  // namespace

// 설정 백업 · 복원(V7). 백업 파일 형식 · 내용은 config_backup/config_backup.h.
void registerConfigBackupRoutes(ApiServer& api, RouteContext& d) {
  // {password} → 파일(application/octet-stream, Content-Disposition 의 filename). 비밀번호는 R8.5 조합 규칙.
  api.route("POST", "/api/v1/system/config-backup", "system.config",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              if (!d.config_backup) return sendError(res, 404, "not_found", "설정 백업을 쓸 수 없는 구성이다");
              const auto pw = body(req).value("password", "");
              if (const auto v = auth::passwordPolicy(pw, ""); !v.empty()) {
                auditConfig(d, req, p, "config.backup", "denied", "weak_password", nullptr);
                return sendError(res, 400, "weak_password", "백업 비밀번호가 조합 규칙을 어겼다", {{"violations", v}});
              }
              const auto c = d.config_backup->create(pw);
              auditConfig(d, req, p, "config.backup", "ok", {}, {{"sha256", c.sha256}, {"file", c.filename}});
              res.status = 200;
              res.set_header("Content-Disposition", "attachment; filename=\"" + c.filename + "\"");
              res.set_content(std::string(c.bytes.begin(), c.bytes.end()), "application/octet-stream");
            });

  // multipart: file(.ncb) · password(백업 비밀번호) · mode(merge · replace, 기본 merge) · current_password(재인증 —
  // 요청한 계정의 비밀번호). Active 에서만. 성공하면 perm_epoch +1 · 세션 재평가(설정 MAC 은 자기 쓰기로 다시 계산된다).
  api.route("POST", "/api/v1/system/config-restore", "system.config",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              if (!d.config_backup) return sendError(res, 404, "not_found", "설정 복원을 쓸 수 없는 구성이다");
              if (d.cluster && !d.cluster->isActive())
                return sendError(res, 503, "not_active", "설정 복원은 활성(active) 노드에서만 한다");
              if (!req.is_multipart_form_data() || !req.form.has_file("file"))
                return sendError(res, 400, "bad_request", "multipart 의 file 이 없다", {{"field", "file"}});
              const std::string mode = formValue(req, "mode").empty() ? "merge" : formValue(req, "mode");
              if (mode != "merge" && mode != "replace")
                return sendError(res, 400, "bad_request", "mode 는 merge · replace 다", {{"field", "mode"}});
              // 재인증 — 잠금 해제와 같은 비밀번호 확인이라 실패가 로그인과 같은 계수에 센다(routes_integrity.cpp 와 같다).
              const auto check = d.auth->unlock(ApiServer::bearerToken(req), formValue(req, "current_password"));
              if (!check) {
                auditConfig(d, req, p, "config.restore", "denied", check.error, nullptr);
                if (check.error == "account_locked")
                  return sendError(res, 423, "account_locked", "계정이 잠겼다", check.details);
                if (check.error == "rate_limited")
                  return sendError(res, 429, "rate_limited", "잠시 뒤 다시 시도한다", check.details);
                return sendError(res, 401, "reauth_required", "비밀번호가 틀렸다", {{"reason", "password"}});
              }
              const auto upload = req.form.get_file("file");
              const std::string& content = upload.content;
              const std::span<const uint8_t> file(reinterpret_cast<const uint8_t*>(content.data()), content.size());
              config_backup::Restored r;
              // 실패도 받은 파일의 sha256 으로 남긴다.
              auto auditFailed = [&](const std::string& reason) {
                uint8_t h[32];
                const std::string sha = kc_sha256(file.data(), file.size(), h) == KC_OK ? nvr::hexEncode(h) : "";
                auditConfig(d, req, p, "config.restore", "failed", reason, {{"sha256", sha}, {"mode", mode}});
              };
              try {
                r = d.config_backup->restore(file, formValue(req, "password"), mode);
              } catch (const config_backup::BackupError& e) {
                auditFailed(e.reason());
                return sendError(res, 400, "bad_request", "백업 파일을 열 수 없다", {{"reason", e.reason()}});
              } catch (const std::exception& e) {
                // 트랜잭션은 되돌려졌고 설정 파일도 그대로다.
                nvr::log::json({{"level", "error"}, {"event", "config.restore_failed"}, {"error", e.what()}});
                auditFailed("internal");
                return sendError(res, 500, "internal", "설정 복원이 실패했다");
              }
              d.auth->bumpPermEpoch();
              d.auth->notifyPrincipalChanged(d.auth->activeUsers());
              const json out = {{"ok", true},
                                {"sha256", r.sha256},
                                {"mode", r.mode},
                                {"source_node", r.source_node},
                                {"created_us", r.created_us},
                                {"counts", r.counts},
                                {"config_file_restored", r.config_file_restored}};
              if (!r.config_file_error.empty()) {
                // 바뀐 파일이 봉인되지 않은 채 남았으면 다음 시동이 거부된다.
                nvr::log::json({{"level", r.config_file_restored ? "critical" : "error"},
                                {"event", "config.restore_file_failed"},
                                {"reason", r.config_file_reason},
                                {"error", r.config_file_error},
                                {"kept", r.config_file_kept.empty() ? "" : record::utf8Path(r.config_file_kept)},
                                {"hint", r.config_file_restored
                                             ? "kept 의 옛 설정 파일로 되돌리거나, 바뀐 설정이 맞으면 로컬 콘솔에서 관리자로 nvr-server --reseal-config"
                                             : ""}});
                auditConfig(d, req, p, "config.restore", "failed", r.config_file_reason, out);
                return sendError(res, 500, "internal",
                                 r.config_file_restored ? "설정은 되돌렸으나 바뀐 설정 파일을 다시 봉인하지 못했다 — 다음 시동이 거부될 수 있다"
                                                        : "설정은 되돌렸으나 설정 파일을 바꾸지 못했다",
                                 {{"reason", r.config_file_reason},
                                  {"tables_restored", true},
                                  {"config_file_restored", r.config_file_restored}});
              }
              auditConfig(d, req, p, "config.restore", "ok", {}, out);
              sendJson(res, 200, out);
            });
}

}  // namespace nvr::server::api
