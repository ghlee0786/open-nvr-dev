#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>

#include "api/core_routes.h"
#include "auth/grant.h"
#include "db/repos.h"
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

// 복원이 R8.4 를 어겼다 — 트랜잭션을 되돌리고 status · code 로 거절한다.
struct PolicyViolation : std::runtime_error {
  PolicyViolation(int s, std::string c, std::string t, const std::string& m)
      : std::runtime_error(m), status(s), code(std::move(c)), target(std::move(t)) {}
  int status;
  std::string code, target;
};

// 계정 · 프로파일의 한 시점(복원 전 · 뒤). password_hash 는 자기 비밀번호를 바꾸지 못하게 보는 데만 쓴다.
struct Accounts {
  std::map<std::string, nvr::dto::User> users;
  std::map<std::string, nvr::dto::RoleProfile> roles;
  std::map<std::string, std::string> password_hash;
};

Accounts snapshot(db::Database& db) {
  Accounts a;
  for (auto& u : db::UserRepo(db).list()) a.users[u.id] = u;
  for (auto& r : db::RoleRepo(db).list()) a.roles[r.id] = r;
  for (const auto& row : db.query("SELECT id, password_hash FROM users"))
    a.password_hash[row["id"].get<std::string>()] = row["password_hash"].is_string() ? row["password_hash"].get<std::string>() : "";
  return a;
}

std::vector<nvr::dto::RoleProfile> profilesOf(const Accounts& a, const std::vector<std::string>& ids) {
  std::vector<nvr::dto::RoleProfile> out;
  for (const auto& id : ids)
    if (auto it = a.roles.find(id); it != a.roles.end()) out.push_back(it->second);
  return out;
}

int holders(const Accounts& a, const char* role) {
  int n = 0;
  for (const auto& [id, u] : a.users)
    if (u.enabled && std::find(u.roles.begin(), u.roles.end(), role) != u.roles.end()) ++n;
  return n;
}

// 계정 행이 복원으로 바뀌었나(추가 · 삭제 · 할당 · 활성 · 이름 · 비밀번호 해시)
bool accountChanged(const Accounts& before, const Accounts& after, const std::string& id) {
  const auto b = before.users.find(id), a = after.users.find(id);
  if (b == before.users.end() || a == after.users.end()) return true;  // 추가 · 삭제
  return b->second.roles != a->second.roles || b->second.enabled != a->second.enabled ||
         b->second.username != a->second.username || before.password_hash.at(id) != after.password_hash.at(id);
}

// 비밀번호 해시가 옛 값으로 돌아간 다른 계정 — 바뀐 계정과, 지워졌다가 복원으로 다시 생긴 계정(옛 해시를 그대로 가져온다).
// 다음 로그인 때 바꾸게 하고 세션을 끊는다(password-reset 과 같게).
std::vector<std::string> passwordReverted(const auth::Principal& p, const Accounts& before, const Accounts& after) {
  std::vector<std::string> out;
  for (const auto& [id, h] : after.password_hash) {
    if (id == p.user_id || h.empty()) continue;
    const auto was = before.password_hash.find(id);
    if (was == before.password_hash.end() || was->second != h) out.push_back(id);
  }
  return out;
}

// 복원 뒤 상태가 R8.4 를 지키는가(행위자 p 의 복원 전 권한 기준): 감사 단독 · 부여 상한(바뀐 프로파일 내용과 바뀐 할당) ·
// 계정 관리(다른 계정의 추가 · 삭제 · 활성 · 이름 · 비밀번호가 바뀌면 user.manage 와 그 계정의 현재 할당을 줄 수 있는 권한 —
// 결정 E 리뷰 E1) · 자기 변경 금지(자기 계정의 프로파일 · 활성 · 비밀번호 · 삭제) · 마지막 시스템관리자 · 감사자 보호.
void checkRestored(const auth::Principal& p, const Accounts& before, const Accounts& after) {
  for (const auto& [id, u] : after.users)
    if (auth::sodConflict(profilesOf(after, u.roles)))
      throw PolicyViolation(409, "sod_conflict", id, "감사 조회 권한은 다른 권한과 함께 가질 수 없다");
  for (const auto& [id, r] : after.roles) {
    const auto old = before.roles.find(id);
    if (old != before.roles.end() && nlohmann::json(old->second) == nlohmann::json(r)) continue;
    if (!auth::canGrant(p, r))
      throw PolicyViolation(403, "grant_exceeds_actor", id, "자기가 가진 권한을 넘는 프로파일을 복원할 수 없다");
  }
  for (const auto& [id, u] : after.users) {
    const auto old = before.users.find(id);
    const std::vector<std::string> was = old == before.users.end() ? std::vector<std::string>{} : old->second.roles;
    if (was == u.roles) continue;
    if (!auth::canAssign(p, was, profilesOf(after, u.roles)))
      throw PolicyViolation(403, "grant_exceeds_actor", id, "자기가 가진 권한을 넘는 프로파일 할당을 복원할 수 없다");
  }
  const bool user_manage = std::find(p.global.begin(), p.global.end(), "user.manage") != p.global.end();
  std::set<std::string> ids;
  for (const auto& [id, u] : before.users) ids.insert(id);
  for (const auto& [id, u] : after.users) ids.insert(id);
  for (const auto& id : ids) {
    if (id == p.user_id || !accountChanged(before, after, id)) continue;
    if (!user_manage)
      throw PolicyViolation(403, "grant_exceeds_actor", id, "다른 계정을 바꾸는 복원에는 계정 관리(user.manage) 권한이 필요하다");
    // 지금 있는 계정을 켜거나 · 지우거나 · 이름 · 비밀번호를 바꾸려면 그 계정의 지금 할당을 줄 수 있어야 한다.
    if (const auto old = before.users.find(id);
        old != before.users.end() && !auth::canAssign(p, {}, profilesOf(before, old->second.roles)))
      throw PolicyViolation(403, "grant_exceeds_actor", id, "자기가 가진 권한을 넘는 계정을 바꾸는 복원은 할 수 없다");
  }
  const auto me = before.users.find(p.user_id);
  if (me != before.users.end()) {
    const auto now = after.users.find(p.user_id);
    if (now == after.users.end() || now->second.roles != me->second.roles || now->second.enabled != me->second.enabled ||
        after.password_hash.at(p.user_id) != before.password_hash.at(p.user_id))
      throw PolicyViolation(403, "self_change", p.user_id, "자기 계정의 프로파일 · 활성 · 비밀번호를 바꾸는 복원은 할 수 없다");
  }
  for (const char* role : {auth::kSysadminRole, auth::kAuditorRole})
    if (holders(before, role) > 0 && holders(after, role) == 0)
      throw PolicyViolation(409, "last_holder", role, std::string("복원 뒤 활성 ") + role + " 보유자가 없다");
}

// 바뀐 계정 · 프로파일(감사 · 응답용)
nlohmann::json accountChanges(const Accounts& before, const Accounts& after) {
  nlohmann::json users = nlohmann::json::array(), roles = nlohmann::json::array();
  for (const auto& [id, u] : after.users) {
    const auto old = before.users.find(id);
    if (old == before.users.end()) {
      users.push_back({{"id", id}, {"username", u.username}, {"change", "added"}, {"roles", u.roles}, {"enabled", u.enabled}});
      continue;
    }
    nlohmann::json c = {{"id", id}, {"username", u.username}, {"change", "updated"}};
    bool changed = false;
    if (old->second.roles != u.roles) changed = true, c["roles"] = {old->second.roles, u.roles};
    if (old->second.enabled != u.enabled) changed = true, c["enabled"] = {old->second.enabled, u.enabled};
    if (old->second.username != u.username) changed = true, c["username"] = {old->second.username, u.username};
    if (before.password_hash.at(id) != after.password_hash.at(id)) changed = true, c["password"] = true;
    if (changed) users.push_back(c);
  }
  for (const auto& [id, u] : before.users)
    if (!after.users.count(id)) users.push_back({{"id", id}, {"username", u.username}, {"change", "removed"}});
  for (const auto& [id, r] : after.roles) {
    const auto old = before.roles.find(id);
    if (old == before.roles.end())
      roles.push_back({{"id", id}, {"name", r.name}, {"change", "added"}, {"global", r.global}});
    else if (nlohmann::json(old->second) != nlohmann::json(r))
      roles.push_back({{"id", id}, {"name", r.name}, {"change", "updated"}, {"global", {old->second.global, r.global}}});
  }
  for (const auto& [id, r] : before.roles)
    if (!after.roles.count(id)) roles.push_back({{"id", id}, {"name", r.name}, {"change", "removed"}});
  return {{"users", users}, {"roles", roles}};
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
              // dry_run: 같은 재인증 · 파일 확인 · R8.4 검사를 거쳐 바뀔 것(changes · counts)만 돌려주고 아무것도 바꾸지 않는다.
              // 실패 · 거부(시도)는 실제 복원과 같이 감사에 남기고(detail dry_run), 성공은 적용이 아니므로 config.restore 가 아닌
              // config.restore.preview(ok, counts 만)로 남긴다 — 재인증 뒤 백업을 풀어 계정 · 프로파일 변경을 본 행위의 책임 추적.
              const std::string dry = formValue(req, "dry_run");
              if (!dry.empty() && dry != "true" && dry != "false")
                return sendError(res, 400, "bad_request", "dry_run 은 true · false 다", {{"field", "dry_run"}});
              const bool dry_run = dry == "true";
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
                json detail = {{"sha256", sha}, {"mode", mode}};
                if (dry_run) detail["dry_run"] = true;
                auditConfig(d, req, p, "config.restore", "failed", reason, detail);
              };
              // 계정 · 프로파일 검사(R8.4)는 복원 트랜잭션 안에서 — 어기면 되돌린다.
              Accounts before, after;
              config_backup::RestoreChecks checks;
              checks.dry_run = dry_run;
              checks.before = [&](db::Database& db) { before = snapshot(db); };
              std::vector<std::string> reverted;  // 비밀번호 해시가 옛 값으로 돌아간 다른 계정
              checks.after = [&](db::Database& db) {
                after = snapshot(db);
                checkRestored(p, before, after);
                reverted = passwordReverted(p, before, after);
                for (const auto& id : reverted) db.exec("UPDATE users SET must_change_password=1 WHERE id=?", {id});
              };
              try {
                r = d.config_backup->restore(file, formValue(req, "password"), mode, checks);
              } catch (const PolicyViolation& v) {
                uint8_t h[32];
                const std::string sha = kc_sha256(file.data(), file.size(), h) == KC_OK ? nvr::hexEncode(h) : "";
                json detail = {{"sha256", sha}, {"mode", mode}, {"target", v.target}, {"changes", accountChanges(before, after)}};
                if (dry_run) detail["dry_run"] = true;
                auditConfig(d, req, p, "config.restore", "denied", v.code, detail);
                auditConfig(d, req, p, "perm.denied", "denied", v.code, {{"request", req.method + " " + req.path}, {"target", v.target}});
                json details = {{"target", v.target}};
                if (dry_run) details["changes"] = detail["changes"];  // 미리보기는 무엇 때문에 막히는지도 보인다
                return sendError(res, v.status, v.code, v.what(), details);
              } catch (const config_backup::BackupError& e) {
                auditFailed(e.reason());
                json details = {{"reason", e.reason()}};
                // 노드 키 MAC 은 필수다(결정 E) — 막힌 사람이 갈 길을 알린다.
                if (e.reason() == "unsupported_version")
                  details["hint"] = "이전 판(노드 키 MAC 없음)의 백업이다 — 이 판에서 설정 백업을 새로 만든 뒤 그 파일로 복원한다";
                else if (e.reason() == "node_mac")
                  details["hint"] =
                      "이 노드 키로 만든 백업이 아니다 — 다른 노드의 백업은 그 노드에서 복원하고, 교체한 PC 는 키 복원(nvr-server keys "
                      "restore) 뒤 복원한다";
                return sendError(res, 400, "bad_request", "백업 파일을 열 수 없다", details);
              } catch (const db::ReplicationPending&) {
                throw;  // 커밋됐다 — 504 replication_pending(삼키면 실패로 보인다)
              } catch (const std::exception& e) {
                // 트랜잭션은 되돌려졌고 설정 파일도 그대로다.
                nvr::log::json({{"level", "error"}, {"event", "config.restore_failed"}, {"error", e.what()}});
                auditFailed("internal");
                return sendError(res, 500, "internal", "설정 복원이 실패했다");
              }
              if (dry_run) {
                // 트랜잭션을 되돌린 뒤(restore 가 돌아온 뒤)에 쓴다 — 비밀값 · 계정 목록 없이 sha256 · mode · counts 만.
                auditConfig(d, req, p, "config.restore.preview", "ok", {},
                            {{"sha256", r.sha256}, {"mode", r.mode}, {"counts", r.counts}});
                return sendJson(res, 200, {{"ok", true},
                                           {"dry_run", true},
                                           {"sha256", r.sha256},
                                           {"mode", r.mode},
                                           {"source_node", r.source_node},
                                           {"created_us", r.created_us},
                                           {"counts", r.counts},
                                           {"config_file_restored", r.config_file_restored},
                                           {"changes", accountChanges(before, after)},
                                           {"password_reset", reverted},
                                           {"config_local_kept", r.config_local_kept}});
              }
              d.auth->bumpPermEpoch();
              // 비밀번호가 돌아간 계정 · 꺼진 계정의 세션을 끊는다(password-reset · 계정 비활성과 같게).
              for (const auto& id : reverted) {
                d.auth->dropSessions(id);
                auditConfig(d, req, p, "auth.password_reset", "ok", "config_restore", {{"user", id}});
              }
              for (const auto& [id, u] : after.users)
                if (const auto old = before.users.find(id); !u.enabled && old != before.users.end() && old->second.enabled)
                  d.auth->dropSessions(id);
              for (const auto& [id, u] : before.users)
                if (!after.users.count(id)) d.auth->dropSessions(id);
              d.auth->notifyPrincipalChanged(d.auth->activeUsers());
              const json out = {{"ok", true},
                                {"sha256", r.sha256},
                                {"mode", r.mode},
                                {"source_node", r.source_node},
                                {"created_us", r.created_us},
                                {"counts", r.counts},
                                {"config_file_restored", r.config_file_restored},
                                {"changes", accountChanges(before, after)},
                                {"config_local_kept", r.config_local_kept}};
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
