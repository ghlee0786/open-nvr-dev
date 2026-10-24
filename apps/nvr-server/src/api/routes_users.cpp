#include "api/core_routes.h"

#include <optional>
#include <string>
#include <vector>

#include "db/repos.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;
namespace dto = nvr::dto;

namespace {

std::optional<std::string> checkRole(const dto::RoleProfile& r) {
  if (r.name.empty()) return "name 이 필요하다";
  for (const auto& g : r.global)
    if (!contains(nvr::perm::kGlobalAll, g)) return "모르는 전역 권한: " + g;
  for (const auto& rule : r.camera_rules)
    if (!contains({"all", "region", "group", "camera"}, rule.scope)) return "모르는 scope: " + rule.scope;
  return std::nullopt;
}

// 그룹 구성원 가운데 볼 수 있는 카메라만 남긴다(PRD R8.3 — 트리도 권한으로 거른다).
dto::Group visibleGroup(const RouteContext& d, const auth::Principal& p, dto::Group g) {
  std::erase_if(g.members, [&](const std::string& cam) { return d.perms->cameraPerms(p, cam) == 0; });
  return g;
}

std::vector<std::string> membersFrom(const json& j) {
  return (j.is_array() ? j : j.at("members")).get<std::vector<std::string>>();
}

}  // namespace

void registerUserRoutes(ApiServer& api, RouteContext& d) {
  // ---- regions ----

  api.route("GET", "/api/v1/regions", "", [&d](const Request&, Response& res, const auth::Principal&) {
    sendJson(res, 200, db::RegionRepo(*d.db).list());
  });

  api.route("GET", "/api/v1/regions/:id", "", [&d](const Request& req, Response& res, const auth::Principal&) {
    auto r = db::RegionRepo(*d.db).get(req.path_params.at("id"));
    if (!r) return sendError(res, 404, "not_found", "지역이 없다");
    sendJson(res, 200, *r);
  });

  // 부모가 있어야 하고, 자기 하위를 부모로 삼아 순환을 만들면 안 된다.
  auto checkRegion = [&d](const dto::Region& r) -> std::optional<std::string> {
    if (r.name.empty()) return "name 이 필요하다";
    if (r.parent_id.empty()) return std::nullopt;
    db::RegionRepo repo(*d.db);
    if (!repo.get(r.parent_id)) return "parent_id 지역이 없다";
    if (contains(repo.descendants(r.id), r.parent_id)) return "자기 하위 지역을 부모로 둘 수 없다";
    return std::nullopt;
  };

  api.route("POST", "/api/v1/regions", "region.manage",
            [&d, checkRegion](const Request& req, Response& res, const auth::Principal& p) {
              auto r = body(req).get<dto::Region>();
              if (r.id.empty()) r.id = newId();
              if (auto e = checkRegion(r)) return sendError(res, 400, "bad_request", *e);
              db::RegionRepo repo(*d.db);
              if (repo.get(r.id)) return sendError(res, 409, "conflict", "이미 있는 지역 id 다");
              repo.put(r);
              auditWrite(d, p, req, "region.create", r.id, r.name);
              sendJson(res, 201, r);
            });

  api.route("PUT", "/api/v1/regions/:id", "region.manage",
            [&d, checkRegion](const Request& req, Response& res, const auth::Principal& p) {
              db::RegionRepo repo(*d.db);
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
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::RegionRepo repo(*d.db);
              auto id = req.path_params.at("id");
              if (!repo.get(id)) return sendError(res, 404, "not_found", "지역이 없다");
              // 하위 지역 · 카메라가 고아가 되지 않도록 비어 있을 때만 지운다.
              if (repo.descendants(id).size() > 1 ||
                  !d.db->query("SELECT 1 AS x FROM cameras WHERE region_id=? LIMIT 1", {id}).empty())
                return sendError(res, 409, "conflict", "하위 지역이나 카메라가 있는 지역은 지울 수 없다");
              repo.remove(id);
              auditWrite(d, p, req, "region.delete", id);
              ok(res);
            });

  // ---- groups ----

  api.route("GET", "/api/v1/groups", "", [&d](const Request&, Response& res, const auth::Principal& p) {
    json out = json::array();
    for (auto& g : db::GroupRepo(*d.db).list()) out.push_back(json(visibleGroup(d, p, std::move(g))));
    sendJson(res, 200, out);
  });

  api.route("GET", "/api/v1/groups/:id", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    auto g = db::GroupRepo(*d.db).get(req.path_params.at("id"));
    if (!g) return sendError(res, 404, "not_found", "그룹이 없다");
    sendJson(res, 200, visibleGroup(d, p, std::move(*g)));
  });

  api.route("POST", "/api/v1/groups", "group.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              auto j = body(req);
              auto g = j.get<dto::Group>();
              if (g.id.empty()) g.id = newId();
              if (g.name.empty()) return sendError(res, 400, "bad_request", "name 이 필요하다");
              db::GroupRepo repo(*d.db);
              if (repo.get(g.id)) return sendError(res, 409, "conflict", "이미 있는 그룹 id 다");
              d.db->transaction([&](db::Database&) {
                repo.put(g);
                repo.setMembers(g.id, g.members);
              });
              auditWrite(d, p, req, "group.create", g.id, g.name);
              sendJson(res, 201, *repo.get(g.id));
            });

  api.route("PUT", "/api/v1/groups/:id", "group.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::GroupRepo repo(*d.db);
              auto old = repo.get(req.path_params.at("id"));
              if (!old) return sendError(res, 404, "not_found", "그룹이 없다");
              auto j = body(req);
              auto g = merged(*old, j);
              g.id = old->id;
              if (g.name.empty()) return sendError(res, 400, "bad_request", "name 이 필요하다");
              d.db->transaction([&](db::Database&) {
                repo.put(g);
                if (j.contains("members")) repo.setMembers(g.id, g.members);
              });
              auditWrite(d, p, req, "group.update", g.id, g.name);
              sendJson(res, 200, *repo.get(g.id));
            });

  api.route("DELETE", "/api/v1/groups/:id", "group.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::GroupRepo repo(*d.db);
              auto id = req.path_params.at("id");
              if (!repo.get(id)) return sendError(res, 404, "not_found", "그룹이 없다");
              repo.remove(id);
              auditWrite(d, p, req, "group.delete", id);
              ok(res);
            });

  // 본문은 카메라 id 배열 또는 {"members":[…]}
  api.route("PUT", "/api/v1/groups/:id/members", "group.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::GroupRepo repo(*d.db);
              auto id = req.path_params.at("id");
              if (!repo.get(id)) return sendError(res, 404, "not_found", "그룹이 없다");
              auto members = membersFrom(body(req));
              repo.setMembers(id, members);
              auditWrite(d, p, req, "group.members", id, json(members).dump());
              sendJson(res, 200, *repo.get(id));
            });

  // ---- users ----

  api.route("GET", "/api/v1/users", "user.manage", [&d](const Request&, Response& res, const auth::Principal&) {
    sendJson(res, 200, db::UserRepo(*d.db).list());
  });

  api.route("GET", "/api/v1/users/:id", "user.manage",
            [&d](const Request& req, Response& res, const auth::Principal&) {
              auto u = db::UserRepo(*d.db).get(req.path_params.at("id"));
              if (!u) return sendError(res, 404, "not_found", "사용자가 없다");
              sendJson(res, 200, *u);
            });

  auto checkUser = [&d](const dto::User& u) -> std::optional<std::string> {
    if (u.username.empty()) return "username 이 필요하다";
    if (!u.password.empty() && !auth::passwordPolicyOk(u.password))
      return "비밀번호는 9자 이상이고 영문 · 숫자 · 특수 문자를 모두 담아야 한다";
    db::RoleRepo roles(*d.db);
    for (const auto& r : u.roles)
      if (!roles.get(r)) return "없는 프로파일: " + r;
    return std::nullopt;
  };
  auto usernameTaken = [&d](const dto::User& u) {
    auto other = db::UserRepo(*d.db).findByUsername(u.username);
    return other && other->id != u.id;
  };

  api.route("POST", "/api/v1/users", "user.manage",
            [&d, checkUser, usernameTaken](const Request& req, Response& res, const auth::Principal& p) {
              auto u = body(req).get<dto::User>();
              u.id = newId();
              if (u.password.empty()) return sendError(res, 400, "bad_request", "password 가 필요하다");
              if (auto e = checkUser(u)) return sendError(res, 400, "bad_request", *e);
              if (usernameTaken(u)) return sendError(res, 409, "conflict", "이미 있는 username 이다");
              db::UserRepo repo(*d.db);
              repo.put(u, d.auth->hashPassword(u.password));
              auditWrite(d, p, req, "user.create", u.id, json{{"username", u.username}, {"roles", u.roles}}.dump());
              sendJson(res, 201, *repo.get(u.id));
            });

  api.route("PUT", "/api/v1/users/:id", "user.manage",
            [&d, checkUser, usernameTaken](const Request& req, Response& res, const auth::Principal& p) {
              db::UserRepo repo(*d.db);
              auto old = repo.get(req.path_params.at("id"));
              if (!old) return sendError(res, 404, "not_found", "사용자가 없다");
              auto u = merged(*old, body(req));
              u.id = old->id;
              if (auto e = checkUser(u)) return sendError(res, 400, "bad_request", *e);
              if (usernameTaken(u)) return sendError(res, 409, "conflict", "이미 있는 username 이다");
              repo.put(u, u.password.empty() ? std::nullopt : std::optional(d.auth->hashPassword(u.password)));
              if (!u.enabled) d.auth->dropSessions(u.id);
              auditWrite(d, p, req, "user.update", u.id,
                         json{{"username", u.username},
                              {"roles", u.roles},
                              {"enabled", u.enabled},
                              {"password", !u.password.empty()}}
                             .dump());
              sendJson(res, 200, *repo.get(u.id));
            });

  api.route("DELETE", "/api/v1/users/:id", "user.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::UserRepo repo(*d.db);
              auto id = req.path_params.at("id");
              if (!repo.get(id)) return sendError(res, 404, "not_found", "사용자가 없다");
              if (id == p.user_id) return sendError(res, 400, "bad_request", "자기 계정은 지울 수 없다");
              repo.remove(id);
              d.auth->dropSessions(id);
              d.db->exec("DELETE FROM user_lockout WHERE user_id=?", {id});
              auditWrite(d, p, req, "user.delete", id);
              ok(res);
            });

  // ---- roles ----

  api.route("GET", "/api/v1/roles", "role.manage", [&d](const Request&, Response& res, const auth::Principal&) {
    sendJson(res, 200, db::RoleRepo(*d.db).list());
  });

  api.route("GET", "/api/v1/roles/:id", "role.manage",
            [&d](const Request& req, Response& res, const auth::Principal&) {
              auto r = db::RoleRepo(*d.db).get(req.path_params.at("id"));
              if (!r) return sendError(res, 404, "not_found", "프로파일이 없다");
              sendJson(res, 200, *r);
            });

  api.route("POST", "/api/v1/roles", "role.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              auto r = body(req).get<dto::RoleProfile>();
              if (r.id.empty()) r.id = newId();
              r.builtin = false;
              if (auto e = checkRole(r)) return sendError(res, 400, "bad_request", *e);
              db::RoleRepo repo(*d.db);
              if (repo.get(r.id)) return sendError(res, 409, "conflict", "이미 있는 프로파일 id 다");
              repo.put(r);
              auditWrite(d, p, req, "role.create", r.id, json(r).dump());
              sendJson(res, 201, r);
            });

  api.route("PUT", "/api/v1/roles/:id", "role.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::RoleRepo repo(*d.db);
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
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::RoleRepo repo(*d.db);
              auto r = repo.get(req.path_params.at("id"));
              if (!r) return sendError(res, 404, "not_found", "프로파일이 없다");
              if (r->builtin) return sendError(res, 409, "conflict", "기본 프로파일은 지울 수 없다");
              repo.remove(r->id);
              auditWrite(d, p, req, "role.delete", r->id);
              ok(res);
            });
}

}  // namespace nvr::server::api
