#include "api/core_routes.h"

#include <algorithm>
#include <optional>
#include <string>

#include "db/repos.h"
#include "nvrcore/uuid.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;
namespace dto = nvr::dto;

namespace {

json body(const Request& req) { return req.body.empty() ? json::object() : json::parse(req.body); }

// 본문의 키로 저장된 값을 덮는다(PUT 이 일부 필드만 보내도 조사 결과 등 나머지를 지우지 않게).
template <class T>
T merged(const T& existing, const json& patch) {
  json j = existing;
  if (patch.is_object()) j.update(patch);
  return j.get<T>();
}

bool contains(const std::vector<std::string>& v, const std::string& s) {
  return std::find(v.begin(), v.end(), s) != v.end();
}

std::string newId() { return nvr::Uuid::generate().str(); }

void ok(Response& res) { sendJson(res, 200, {{"ok", true}}); }

void auditWrite(const CoreDeps& d, const auth::Principal& p, const Request& req, const std::string& action,
                const std::string& target, const std::string& detail = {}) {
  d.audit.write(p.user_id, p.username, action, target, detail, req.remote_addr);
}

std::optional<std::string> checkRecording(const dto::RecordingSettings& r) {
  if (r.segment_seconds < 1 || r.segment_seconds > 60) return "segment_seconds 는 1~60 이어야 한다";
  if (r.cipher_suite != "ARIA256-GCM" && r.cipher_suite != "LEA256-GCM")
    return "cipher_suite 는 ARIA256-GCM 또는 LEA256-GCM 이어야 한다";
  if (!contains({"continuous", "schedule", "event", "off"}, r.mode))
    return "mode 는 continuous|schedule|event|off 중 하나여야 한다";
  return std::nullopt;
}

std::optional<std::string> checkCamera(const dto::Camera& c) {
  if (c.name.empty() || c.host.empty()) return "name 과 host 가 필요하다";
  if (c.rtsp_transport != "tcp" && c.rtsp_transport != "udp") return "rtsp_transport 는 tcp 또는 udp 여야 한다";
  return checkRecording(c.recording);
}

std::optional<std::string> checkRole(const dto::RoleProfile& r) {
  if (r.name.empty()) return "name 이 필요하다";
  for (const auto& g : r.global)
    if (!contains(nvr::perm::kGlobalAll, g)) return "모르는 전역 권한: " + g;
  for (const auto& rule : r.camera_rules)
    if (!contains({"all", "region", "group", "camera"}, rule.scope)) return "모르는 scope: " + rule.scope;
  return std::nullopt;
}

json cameraOut(const CoreDeps& d, dto::Camera c, uint32_t perms) {
  c.password.clear();
  c.effective_perms = perms;
  c.groups = db::GroupRepo(d.db).groupsOf(c.id);
  return c;
}

// 입력 비밀번호를 감싼다. 비어 있으면 저장된 값을 그대로 둔다(nullopt).
std::optional<std::vector<uint8_t>> sealPassword(const CoreDeps& d, const dto::Camera& c) {
  if (c.password.empty()) return std::nullopt;
  if (!d.secrets) throw std::runtime_error("카메라 비밀번호를 감쌀 ISecretBox 가 없다");
  std::span<const uint8_t> plain(reinterpret_cast<const uint8_t*>(c.password.data()), c.password.size());
  return d.secrets->seal("nvr-cred|" + c.id, plain);
}

// 그룹 구성원 가운데 볼 수 있는 카메라만 남긴다(PRD R8.3 — 트리도 권한으로 거른다).
dto::Group visibleGroup(const CoreDeps& d, const auth::Principal& p, dto::Group g) {
  std::erase_if(g.members, [&](const std::string& cam) { return d.perms.cameraPerms(p, cam) == 0; });
  return g;
}

std::vector<std::string> membersFrom(const json& j) {
  return (j.is_array() ? j : j.at("members")).get<std::vector<std::string>>();
}

const char* loginFailMessage(const std::string& code) {
  if (code == "locked") return "로그인 실패가 많아 계정이 잠겼다. 잠시 뒤 다시 시도한다";
  if (code == "disabled") return "사용할 수 없는 계정이다";
  if (code == "ip_not_allowed") return "이 주소에서는 로그인할 수 없다";
  if (code == "session_limit") return "동시 로그인 수를 넘었다";
  return "로그인할 수 없다";
}

// ---- auth · me ----

void authRoutes(ApiServer& api, const CoreDeps& d) {
  api.publicRoute("POST", "/api/v1/auth/login", [d](const Request& req, Response& res) {
    auto in = body(req).get<dto::LoginRequest>();
    std::string err;
    auto r = d.auth.login(in.user, in.password, req.remote_addr, &err);
    if (!r) {
      d.audit.write("", in.user, "auth.login_failed", in.user, err, req.remote_addr);
      if (err == "invalid_credentials")
        return sendError(res, 401, "unauthorized", "사용자 이름 또는 비밀번호가 틀렸다");
      return sendError(res, 403, "forbidden", loginFailMessage(err));
    }
    auto& [token, p] = *r;
    dto::LoginResponse out;
    out.token = token;
    out.user = db::UserRepo(d.db).get(p.user_id).value_or(dto::User{});
    out.permissions = p.global;
    if (d.cluster_nodes) out.cluster.nodes = d.cluster_nodes();
    if (out.cluster.nodes.empty())
      out.cluster.nodes.push_back({"local", "http://" + req.get_header_value("Host"), "", "active"});
    out.must_change_password = out.user.must_change_password;
    d.audit.write(p.user_id, p.username, "auth.login", p.user_id, "", req.remote_addr);
    sendJson(res, 200, out);
  });

  api.route("POST", "/api/v1/auth/logout", "", [d](const Request& req, Response& res, const auth::Principal& p) {
    d.auth.logout(ApiServer::bearerToken(req));
    auditWrite(d, p, req, "auth.logout", p.user_id);
    ok(res);
  });

  api.route("POST", "/api/v1/auth/password", "", [d](const Request& req, Response& res, const auth::Principal& p) {
    auto j = body(req);
    std::string err;
    if (!d.auth.changePassword(p.user_id, j.value("old_password", ""), j.value("new_password", ""), &err)) {
      auditWrite(d, p, req, "auth.password_failed", p.user_id, err);
      if (err == "weak_password")
        return sendError(res, 400, "bad_request", "비밀번호는 9자 이상이고 영문 · 숫자 · 특수 문자를 모두 담아야 한다");
      return sendError(res, 403, "forbidden", "현재 비밀번호가 틀렸다");
    }
    auditWrite(d, p, req, "auth.password", p.user_id);
    ok(res);
  });

  api.route("GET", "/api/v1/me", "", [d](const Request&, Response& res, const auth::Principal& p) {
    auto u = db::UserRepo(d.db).get(p.user_id).value_or(dto::User{});
    sendJson(res, 200, {{"user", u}, {"permissions", p.global}, {"roles", p.profiles}});
  });

  api.route("GET", "/api/v1/me/layout", "", [d](const Request&, Response& res, const auth::Principal& p) {
    auto l = db::LayoutRepo(d.db).get(p.user_id);
    sendJson(res, 200, l ? l->json : json{{"version", 0}});
  });

  // PRD R11 — If-Match 판이 서버 판과 다르면 409 와 함께 서버 판을 "layout" 으로 돌려준다(클라이언트가 합친다).
  api.route("PUT", "/api/v1/me/layout", "", [d](const Request& req, Response& res, const auth::Principal& p) {
    auto layout = body(req);
    if (!layout.is_object()) return sendError(res, 400, "bad_request", "화면 구성은 JSON 객체여야 한다");
    std::optional<int64_t> expected;
    if (req.has_header("If-Match")) {
      auto v = req.get_header_value("If-Match");
      if (v.rfind("W/", 0) == 0) v = v.substr(2);
      std::erase(v, '"');
      expected = std::stoll(v);
    }
    db::LayoutRepo repo(d.db);
    if (auto saved = repo.put(p.user_id, layout, expected)) return sendJson(res, 200, saved->json);
    auto cur = repo.get(p.user_id);
    json out = dto::errorJson("conflict", "다른 곳에서 먼저 바뀌었다");
    out["layout"] = cur ? cur->json : json{{"version", 0}};
    sendJson(res, 409, out);
  });
}

// ---- cameras ----

void cameraRoutes(ApiServer& api, const CoreDeps& d) {
  api.route("GET", "/api/v1/cameras", "", [d](const Request&, Response& res, const auth::Principal& p) {
    json out = json::array();
    for (auto& c : db::CameraRepo(d.db).list())
      if (uint32_t perms = d.perms.cameraPerms(p, c.id)) out.push_back(cameraOut(d, std::move(c), perms));
    sendJson(res, 200, out);
  });

  api.route("GET", "/api/v1/cameras/:id", "", [d](const Request& req, Response& res, const auth::Principal& p) {
    auto c = db::CameraRepo(d.db).get(req.path_params.at("id"));
    uint32_t perms = c ? d.perms.cameraPerms(p, c->id) : 0;
    // 권한 없는 카메라는 있는지도 드러내지 않는다.
    if (!perms) return sendError(res, 404, "not_found", "카메라가 없다");
    sendJson(res, 200, cameraOut(d, std::move(*c), perms));
  });

  api.route("POST", "/api/v1/cameras", "camera.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              auto c = body(req).get<dto::Camera>();
              if (c.id.empty()) {
                c.id = newId();
              } else if (auto u = nvr::Uuid::parse(c.id)) {
                c.id = u->str();
              } else {
                return sendError(res, 400, "bad_request", "id 는 UUID 여야 한다");
              }
              if (auto e = checkCamera(c)) return sendError(res, 400, "bad_request", *e);
              db::CameraRepo repo(d.db);
              if (repo.get(c.id)) return sendError(res, 409, "conflict", "이미 있는 카메라 id 다");
              repo.put(c, sealPassword(d, c));
              auditWrite(d, p, req, "camera.create", c.id, c.name);
              sendJson(res, 201, cameraOut(d, *repo.get(c.id), d.perms.cameraPerms(p, c.id)));
            });

  api.route("PUT", "/api/v1/cameras/:id", "camera.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              db::CameraRepo repo(d.db);
              auto old = repo.get(req.path_params.at("id"));
              if (!old) return sendError(res, 404, "not_found", "카메라가 없다");
              auto c = merged(*old, body(req));
              c.id = old->id;
              if (auto e = checkCamera(c)) return sendError(res, 400, "bad_request", *e);
              repo.put(c, sealPassword(d, c));
              auditWrite(d, p, req, "camera.update", c.id, c.password.empty() ? "" : "password");
              sendJson(res, 200, cameraOut(d, *repo.get(c.id), d.perms.cameraPerms(p, c.id)));
            });

  api.route("DELETE", "/api/v1/cameras/:id", "camera.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              db::CameraRepo repo(d.db);
              auto id = req.path_params.at("id");
              if (!repo.get(id)) return sendError(res, 404, "not_found", "카메라가 없다");
              repo.remove(id);
              auditWrite(d, p, req, "camera.delete", id);
              ok(res);
            });

  api.route("GET", "/api/v1/cameras/:id/recording", "camera.manage",
            [d](const Request& req, Response& res, const auth::Principal&) {
              auto c = db::CameraRepo(d.db).get(req.path_params.at("id"));
              if (!c) return sendError(res, 404, "not_found", "카메라가 없다");
              sendJson(res, 200, c->recording);
            });

  api.route("PUT", "/api/v1/cameras/:id/recording", "camera.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              db::CameraRepo repo(d.db);
              auto c = repo.get(req.path_params.at("id"));
              if (!c) return sendError(res, 404, "not_found", "카메라가 없다");
              auto rec = merged(c->recording, body(req));
              if (auto e = checkRecording(rec)) return sendError(res, 400, "bad_request", *e);
              repo.updateFields(c->id, {{"recording", rec}});
              auditWrite(d, p, req, "camera.recording", c->id, json(rec).dump());
              sendJson(res, 200, rec);
            });
}

// ---- regions · groups ----

void regionRoutes(ApiServer& api, const CoreDeps& d) {
  api.route("GET", "/api/v1/regions", "", [d](const Request&, Response& res, const auth::Principal&) {
    sendJson(res, 200, db::RegionRepo(d.db).list());
  });

  api.route("GET", "/api/v1/regions/:id", "", [d](const Request& req, Response& res, const auth::Principal&) {
    auto r = db::RegionRepo(d.db).get(req.path_params.at("id"));
    if (!r) return sendError(res, 404, "not_found", "지역이 없다");
    sendJson(res, 200, *r);
  });

  // 부모가 있어야 하고, 자기 하위를 부모로 삼아 순환을 만들면 안 된다.
  auto checkRegion = [d](const dto::Region& r) -> std::optional<std::string> {
    if (r.name.empty()) return "name 이 필요하다";
    if (r.parent_id.empty()) return std::nullopt;
    db::RegionRepo repo(d.db);
    if (!repo.get(r.parent_id)) return "parent_id 지역이 없다";
    if (contains(repo.descendants(r.id), r.parent_id)) return "자기 하위 지역을 부모로 둘 수 없다";
    return std::nullopt;
  };

  api.route("POST", "/api/v1/regions", "region.manage",
            [d, checkRegion](const Request& req, Response& res, const auth::Principal& p) {
              auto r = body(req).get<dto::Region>();
              if (r.id.empty()) r.id = newId();
              if (auto e = checkRegion(r)) return sendError(res, 400, "bad_request", *e);
              db::RegionRepo repo(d.db);
              if (repo.get(r.id)) return sendError(res, 409, "conflict", "이미 있는 지역 id 다");
              repo.put(r);
              auditWrite(d, p, req, "region.create", r.id, r.name);
              sendJson(res, 201, r);
            });

  api.route("PUT", "/api/v1/regions/:id", "region.manage",
            [d, checkRegion](const Request& req, Response& res, const auth::Principal& p) {
              db::RegionRepo repo(d.db);
              auto old = repo.get(req.path_params.at("id"));
              if (!old) return sendError(res, 404, "not_found", "지역이 없다");
              auto r = merged(*old, body(req));
              r.id = old->id;
              if (auto e = checkRegion(r)) return sendError(res, 400, "bad_request", *e);
              repo.put(r);
              auditWrite(d, p, req, "region.update", r.id, r.name);
              sendJson(res, 200, r);
            });

  api.route("DELETE", "/api/v1/regions/:id", "region.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              db::RegionRepo repo(d.db);
              auto id = req.path_params.at("id");
              if (!repo.get(id)) return sendError(res, 404, "not_found", "지역이 없다");
              // 하위 지역 · 카메라가 고아가 되지 않도록 비어 있을 때만 지운다.
              if (repo.descendants(id).size() > 1 ||
                  !d.db.query("SELECT 1 AS x FROM cameras WHERE region_id=? LIMIT 1", {id}).empty())
                return sendError(res, 409, "conflict", "하위 지역이나 카메라가 있는 지역은 지울 수 없다");
              repo.remove(id);
              auditWrite(d, p, req, "region.delete", id);
              ok(res);
            });
}

void groupRoutes(ApiServer& api, const CoreDeps& d) {
  api.route("GET", "/api/v1/groups", "", [d](const Request&, Response& res, const auth::Principal& p) {
    json out = json::array();
    for (auto& g : db::GroupRepo(d.db).list()) out.push_back(json(visibleGroup(d, p, std::move(g))));
    sendJson(res, 200, out);
  });

  api.route("GET", "/api/v1/groups/:id", "", [d](const Request& req, Response& res, const auth::Principal& p) {
    auto g = db::GroupRepo(d.db).get(req.path_params.at("id"));
    if (!g) return sendError(res, 404, "not_found", "그룹이 없다");
    sendJson(res, 200, visibleGroup(d, p, std::move(*g)));
  });

  api.route("POST", "/api/v1/groups", "group.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              auto j = body(req);
              auto g = j.get<dto::Group>();
              if (g.id.empty()) g.id = newId();
              if (g.name.empty()) return sendError(res, 400, "bad_request", "name 이 필요하다");
              db::GroupRepo repo(d.db);
              if (repo.get(g.id)) return sendError(res, 409, "conflict", "이미 있는 그룹 id 다");
              d.db.transaction([&](db::Database&) {
                repo.put(g);
                repo.setMembers(g.id, g.members);
              });
              auditWrite(d, p, req, "group.create", g.id, g.name);
              sendJson(res, 201, *repo.get(g.id));
            });

  api.route("PUT", "/api/v1/groups/:id", "group.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              db::GroupRepo repo(d.db);
              auto old = repo.get(req.path_params.at("id"));
              if (!old) return sendError(res, 404, "not_found", "그룹이 없다");
              auto j = body(req);
              auto g = merged(*old, j);
              g.id = old->id;
              if (g.name.empty()) return sendError(res, 400, "bad_request", "name 이 필요하다");
              d.db.transaction([&](db::Database&) {
                repo.put(g);
                if (j.contains("members")) repo.setMembers(g.id, g.members);
              });
              auditWrite(d, p, req, "group.update", g.id, g.name);
              sendJson(res, 200, *repo.get(g.id));
            });

  api.route("DELETE", "/api/v1/groups/:id", "group.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              db::GroupRepo repo(d.db);
              auto id = req.path_params.at("id");
              if (!repo.get(id)) return sendError(res, 404, "not_found", "그룹이 없다");
              repo.remove(id);
              auditWrite(d, p, req, "group.delete", id);
              ok(res);
            });

  // 본문은 카메라 id 배열 또는 {"members":[…]}
  api.route("PUT", "/api/v1/groups/:id/members", "group.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              db::GroupRepo repo(d.db);
              auto id = req.path_params.at("id");
              if (!repo.get(id)) return sendError(res, 404, "not_found", "그룹이 없다");
              auto members = membersFrom(body(req));
              repo.setMembers(id, members);
              auditWrite(d, p, req, "group.members", id, json(members).dump());
              sendJson(res, 200, *repo.get(id));
            });
}

// ---- users · roles · audit ----

void userRoutes(ApiServer& api, const CoreDeps& d) {
  api.route("GET", "/api/v1/users", "user.manage", [d](const Request&, Response& res, const auth::Principal&) {
    sendJson(res, 200, db::UserRepo(d.db).list());
  });

  api.route("GET", "/api/v1/users/:id", "user.manage",
            [d](const Request& req, Response& res, const auth::Principal&) {
              auto u = db::UserRepo(d.db).get(req.path_params.at("id"));
              if (!u) return sendError(res, 404, "not_found", "사용자가 없다");
              sendJson(res, 200, *u);
            });

  auto checkUser = [d](const dto::User& u) -> std::optional<std::string> {
    if (u.username.empty()) return "username 이 필요하다";
    if (!u.password.empty() && !auth::passwordPolicyOk(u.password))
      return "비밀번호는 9자 이상이고 영문 · 숫자 · 특수 문자를 모두 담아야 한다";
    db::RoleRepo roles(d.db);
    for (const auto& r : u.roles)
      if (!roles.get(r)) return "없는 프로파일: " + r;
    return std::nullopt;
  };
  auto usernameTaken = [d](const dto::User& u) {
    auto other = db::UserRepo(d.db).findByUsername(u.username);
    return other && other->id != u.id;
  };

  api.route("POST", "/api/v1/users", "user.manage",
            [d, checkUser, usernameTaken](const Request& req, Response& res, const auth::Principal& p) {
              auto u = body(req).get<dto::User>();
              u.id = newId();
              if (u.password.empty()) return sendError(res, 400, "bad_request", "password 가 필요하다");
              if (auto e = checkUser(u)) return sendError(res, 400, "bad_request", *e);
              if (usernameTaken(u)) return sendError(res, 409, "conflict", "이미 있는 username 이다");
              db::UserRepo repo(d.db);
              repo.put(u, d.auth.hashPassword(u.password));
              auditWrite(d, p, req, "user.create", u.id, json{{"username", u.username}, {"roles", u.roles}}.dump());
              sendJson(res, 201, *repo.get(u.id));
            });

  api.route("PUT", "/api/v1/users/:id", "user.manage",
            [d, checkUser, usernameTaken](const Request& req, Response& res, const auth::Principal& p) {
              db::UserRepo repo(d.db);
              auto old = repo.get(req.path_params.at("id"));
              if (!old) return sendError(res, 404, "not_found", "사용자가 없다");
              auto u = merged(*old, body(req));
              u.id = old->id;
              if (auto e = checkUser(u)) return sendError(res, 400, "bad_request", *e);
              if (usernameTaken(u)) return sendError(res, 409, "conflict", "이미 있는 username 이다");
              repo.put(u, u.password.empty() ? std::nullopt : std::optional(d.auth.hashPassword(u.password)));
              if (!u.enabled) d.auth.dropSessions(u.id);
              auditWrite(d, p, req, "user.update", u.id,
                         json{{"username", u.username},
                              {"roles", u.roles},
                              {"enabled", u.enabled},
                              {"password", !u.password.empty()}}
                             .dump());
              sendJson(res, 200, *repo.get(u.id));
            });

  api.route("DELETE", "/api/v1/users/:id", "user.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              db::UserRepo repo(d.db);
              auto id = req.path_params.at("id");
              if (!repo.get(id)) return sendError(res, 404, "not_found", "사용자가 없다");
              if (id == p.user_id) return sendError(res, 400, "bad_request", "자기 계정은 지울 수 없다");
              repo.remove(id);
              d.auth.dropSessions(id);
              d.db.exec("DELETE FROM user_lockout WHERE user_id=?", {id});
              auditWrite(d, p, req, "user.delete", id);
              ok(res);
            });
}

void roleRoutes(ApiServer& api, const CoreDeps& d) {
  api.route("GET", "/api/v1/roles", "role.manage", [d](const Request&, Response& res, const auth::Principal&) {
    sendJson(res, 200, db::RoleRepo(d.db).list());
  });

  api.route("GET", "/api/v1/roles/:id", "role.manage",
            [d](const Request& req, Response& res, const auth::Principal&) {
              auto r = db::RoleRepo(d.db).get(req.path_params.at("id"));
              if (!r) return sendError(res, 404, "not_found", "프로파일이 없다");
              sendJson(res, 200, *r);
            });

  api.route("POST", "/api/v1/roles", "role.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              auto r = body(req).get<dto::RoleProfile>();
              if (r.id.empty()) r.id = newId();
              r.builtin = false;
              if (auto e = checkRole(r)) return sendError(res, 400, "bad_request", *e);
              db::RoleRepo repo(d.db);
              if (repo.get(r.id)) return sendError(res, 409, "conflict", "이미 있는 프로파일 id 다");
              repo.put(r);
              auditWrite(d, p, req, "role.create", r.id, json(r).dump());
              sendJson(res, 201, r);
            });

  api.route("PUT", "/api/v1/roles/:id", "role.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              db::RoleRepo repo(d.db);
              auto old = repo.get(req.path_params.at("id"));
              if (!old) return sendError(res, 404, "not_found", "프로파일이 없다");
              auto r = merged(*old, body(req));
              r.id = old->id;
              r.builtin = old->builtin;
              if (auto e = checkRole(r)) return sendError(res, 400, "bad_request", *e);
              repo.put(r);
              auditWrite(d, p, req, "role.update", r.id, json(r).dump());
              sendJson(res, 200, r);
            });

  api.route("DELETE", "/api/v1/roles/:id", "role.manage",
            [d](const Request& req, Response& res, const auth::Principal& p) {
              db::RoleRepo repo(d.db);
              auto r = repo.get(req.path_params.at("id"));
              if (!r) return sendError(res, 404, "not_found", "프로파일이 없다");
              if (r->builtin) return sendError(res, 409, "conflict", "기본 프로파일은 지울 수 없다");
              repo.remove(r->id);
              auditWrite(d, p, req, "role.delete", r->id);
              ok(res);
            });

  api.route("GET", "/api/v1/audit", "audit.view", [d](const Request& req, Response& res, const auth::Principal&) {
    auto num = [&](const char* key, int64_t def) {
      return req.has_param(key) ? std::stoll(req.get_param_value(key)) : def;
    };
    int limit = static_cast<int>(std::clamp<int64_t>(num("limit", 1000), 1, 10000));
    sendJson(res, 200,
             d.audit.list(num("from", 0), num("to", 0), req.get_param_value("user"), req.get_param_value("action"),
                          limit));
  });
}

}  // namespace

void registerCoreRoutes(ApiServer& api, const CoreDeps& deps) {
  authRoutes(api, deps);
  cameraRoutes(api, deps);
  regionRoutes(api, deps);
  groupRoutes(api, deps);
  userRoutes(api, deps);
  roleRoutes(api, deps);
}

}  // namespace nvr::server::api
