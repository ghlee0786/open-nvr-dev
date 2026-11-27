#include "api/core_routes.h"

#include <optional>
#include <set>
#include <string>
#include <vector>

#include "auth/grant.h"
#include "db/repos.h"
#include "nvrcore/time.h"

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
  // 업무 프로파일만 2~4. 관리 권한이 든 프로파일은 1 고정(0 은 정하지 않음)
  if (r.session_limit < 0 || r.session_limit > (auth::hasMgmtPerm(r.global) ? 1 : 4))
    return "session_limit 은 업무 프로파일 0~4, 관리 프로파일 0~1 이다";
  if (r.event_media_hours < 0) return "event_media_hours 는 0(무제한) 이상이다";
  return std::nullopt;
}

// 사용자 목록 · 한 건(S12): 계정 + 잠금(failed_count · locked_until_us · locked_at_us, 잠기지 않았으면 0) · 마지막 로그인 ·
// 마지막 실패(시각 · IP) · 열린 세션 수. 비밀번호 해시는 UserRepo 가 싣지 않는다.
json userOut(const RouteContext& d, const dto::User& u) {
  json j = u;
  const int64_t now = nvr::nowUs();
  j["failed_count"] = 0;
  j["locked_until_us"] = 0;
  j["locked_at_us"] = 0;
  for (const auto& r : d.db->query("SELECT failed_count, locked_until_us, locked_at_us FROM user_lockout WHERE user_id=?", {u.id})) {
    const int64_t until = r.value("locked_until_us", json()).is_number() ? r["locked_until_us"].get<int64_t>() : 0;
    j["failed_count"] = r.value("failed_count", json()).is_number() ? r["failed_count"].get<int>() : 0;
    if (until > now) {
      j["locked_until_us"] = until;
      j["locked_at_us"] = r.value("locked_at_us", json()).is_number() ? r["locked_at_us"].get<int64_t>() : 0;
    }
  }
  for (const char* k : {"last_login_us", "last_login_ip", "last_failed_us", "last_failed_ip"}) j[k] = nullptr;
  for (const auto& r : d.db->query(
           "SELECT last_login_us, last_login_ip, last_failed_us, last_failed_ip FROM user_login WHERE user_id=?", {u.id}))
    for (const char* k : {"last_login_us", "last_login_ip", "last_failed_us", "last_failed_ip"}) j[k] = r.value(k, json());
  const auto n = d.db->query("SELECT COUNT(*) AS n FROM sessions WHERE user_id=? AND revoked_us IS NULL AND absolute_until_us>?",
                             {u.id, now});
  j["open_sessions"] = n.empty() ? 0 : n[0].value("n", 0);
  return j;
}

// 그룹 구성원 가운데 볼 수 있는 카메라만 남긴다(PRD R8.3 — 트리도 권한으로 거른다).
// 볼 수 있는 사람 변화(S11-04 · S11-05 access-preview): 사용 중인 사용자마다 지금과 가정한 배치에서 카메라를 볼 수 있는가(실효 권한 ≠ 0).
// 카메라 가운데 하나라도 못 보게 되면 lose, 하나라도 새로 보게 되면 gain, 지금 볼 수 있고 바뀐 것이 없으면 same.
// 수(lose_count · gain_count · same)는 언제나, 이름 · id 목록은 부르는 사람이 user.manage 또는 role.manage 일 때만 싣는다 —
// 같은 정보를 내는 GET /users/{id}/effective 와 같은 권한(R8.4 직무 분리 · 사용자 열거 방지). 아니면 빈 목록 · names_hidden.
json accessPreview(const RouteContext& d, const auth::Principal& caller, const std::vector<std::string>& cameras,
                   const auth::PermissionEvaluator::Placement& w) {
  json lose = json::array(), gain = json::array();
  int same = 0;
  for (const auto& u : db::UserRepo(*d.db).list()) {
    const auto p = d.auth->principalFor(u.id);
    if (!p) continue;  // 비활성 · 없는 사용자는 볼 수 없다
    bool lost = false, gained = false, sees = false;
    for (const auto& cam : cameras) {
      const bool before = d.perms->cameraPerms(*p, cam) != 0, after = d.perms->cameraPermsIf(*p, cam, w) != 0;
      lost |= before && !after;
      gained |= !before && after;
      sees |= before;
    }
    const json who = {{"user", u.display_name.empty() ? u.username : u.display_name}, {"user_id", u.id}};
    if (lost) lose.push_back(who);
    if (gained) gain.push_back(who);
    if (!lost && !gained && sees) ++same;
  }
  const bool names = d.perms->hasGlobal(caller, "user.manage") || d.perms->hasGlobal(caller, "role.manage");
  json out = {{"lose_count", lose.size()}, {"gain_count", gain.size()}, {"same", same}, {"names_hidden", !names}};
  out["lose"] = names ? lose : json::array();
  out["gain"] = names ? gain : json::array();
  return out;
}

dto::Group visibleGroup(const RouteContext& d, const auth::Principal& p, dto::Group g) {
  std::erase_if(g.members, [&](const std::string& cam) { return d.perms->cameraPerms(p, cam) == 0; });
  return g;
}

std::vector<std::string> membersFrom(const json& j) {
  return (j.is_array() ? j : j.at("members")).get<std::vector<std::string>>();
}

void record(const RouteContext& d, const Request& req, const auth::Principal& p, const std::string& action,
            const std::string& target, const std::string& reason = {}, const json& detail = nullptr) {
  auth::AuditEvent e;
  e.action = action;
  e.user_id = p.user_id;
  e.username = p.username;
  e.ip = req.remote_addr;
  e.target = target;
  e.reason = reason;
  e.detail = detail;
  d.audit->write(e);
}

// 직무 분리 · 부여 상한 · 자기 변경 · 기본 프로파일 · 마지막 보유자 위반 — perm.denied 로 남기고 거절한다.
void deny(const RouteContext& d, const Request& req, Response& res, const auth::Principal& p, int status,
          const std::string& code, const std::string& target, const std::string& message) {
  auth::AuditEvent e;
  e.action = "perm.denied";
  e.user_id = p.user_id;
  e.username = p.username;
  e.ip = req.remote_addr;
  e.target = target;
  e.result = "denied";
  e.reason = code;
  e.detail = {{"request", req.method + " " + req.path}};
  d.audit->write(e);
  sendError(res, status, code, message);
}

// 비밀번호가 든 요청 본문 — routes_auth.cpp 의 secretBody 와 같다(34장 2.5.1 ③).
auth::BodySecrets secretBody(const Request& req) {
  return auth::takeSecrets(const_cast<std::string&>(req.body), {"password"});
}

std::vector<dto::RoleProfile> profilesOf(db::Database& db, const std::vector<std::string>& ids) {
  std::vector<dto::RoleProfile> out;
  db::RoleRepo roles(db);
  for (const auto& id : ids)
    if (auto r = roles.get(id)) out.push_back(std::move(*r));
  return out;
}

std::vector<std::string> usersWithRole(db::Database& db, const std::string& role) {
  std::vector<std::string> out;
  for (const auto& r : db.query("SELECT user_id FROM user_roles WHERE role_id=?", {role}))
    out.push_back(r["user_id"].get<std::string>());
  return out;
}

// 실효 권한에 영향을 주는 쓰기 — 같은 트랜잭션에서 perm_epoch 를 올리고, 커밋 뒤 영향받는 사용자를 알린다.
template <class Fn>
void permWrite(const RouteContext& d, const std::vector<std::string>& users, Fn&& fn) {
  d.db->transaction([&](db::Database&) {
    fn();
    d.auth->bumpPermEpoch();
  });
  d.auth->notifyPrincipalChanged(users);
}

// 활성 시스템관리자 · 감사자가 이 사용자 하나뿐인데 after(삭제면 nullptr)가 그 프로파일을 잃게 하면 그 프로파일 id
std::optional<std::string> lastHolderLost(db::Database& db, const dto::User& before, const dto::User* after) {
  for (const char* role : {auth::kSysadminRole, auth::kAuditorRole}) {
    if (!before.enabled || !contains(before.roles, role)) continue;
    if (after && after->enabled && contains(after->roles, role)) continue;
    auto others = db.query(
        "SELECT COUNT(*) AS n FROM user_roles ur JOIN users u ON u.id = ur.user_id "
        "WHERE ur.role_id=? AND u.enabled=1 AND u.id<>?",
        {role, before.id});
    if (others[0]["n"].get<int64_t>() == 0) return std::string(role);
  }
  return std::nullopt;
}

// 설치된 DB 의 기본 프로파일을 직무 분리에 맞춘 마이그레이션을 감사에 옮긴다 — 마이그레이션은 audit.db 에 쓰지 못한다.
void recordBuiltinRoleFix(const RouteContext& d) {
  constexpr const char* kKey = "pending_audit.builtin_roles";
  if (!d.db || !d.audit) return;
  const auto pending = d.db->localGet(kKey);
  if (pending.empty()) return;
  const auto ids = json::parse(pending, nullptr, false);
  if (ids.is_array())
    for (const auto& id : ids) {
      if (!id.is_string()) continue;
      auth::AuditEvent e;
      e.action = "role.update";
      e.target = id.get<std::string>();
      e.reason = "builtin_sod";
      if (auto r = db::RoleRepo(*d.db).get(e.target)) e.detail = {{"global", r->global}, {"camera_rules", r->camera_rules}};
      d.audit->write(e);
    }
  d.db->localSet(kKey, "");
}

}  // namespace

void registerUserRoutes(ApiServer& api, RouteContext& d) {
  recordBuiltinRoleFix(d);

  // ---- maps(E-map 지도 메타데이터, PRD R12.2 · S17) — 지도 id = 지역 id ----

  // 부채꼴은 볼 수 있는 카메라만(있는지도 드러내지 않는다), 핫스팟은 아직 있는 지역만.
  api.route("GET", "/api/v1/maps", "", [&d](const Request&, Response& res, const auth::Principal& p) {
    std::set<std::string> regions;
    for (const auto& r : db::RegionRepo(*d.db).list()) regions.insert(r.id);
    json out = json::array();
    for (const auto& row : d.db->query("SELECT * FROM maps ORDER BY id")) {
      const std::string id = row["id"].get<std::string>();
      if (!regions.count(id)) continue;
      json cams = json::array(), spots = json::array();
      for (auto& c : json::parse(row["cameras"].get<std::string>(), nullptr, false))
        if (c.is_object() && d.perms->cameraPerms(p, c.value("camera", ""))) cams.push_back(c);
      for (auto& h : json::parse(row["hotspots"].get<std::string>(), nullptr, false))
        if (h.is_object() && regions.count(h.value("region_id", ""))) spots.push_back(h);
      out.push_back({{"id", id}, {"cameras", cams}, {"hotspots", spots}, {"updated_us", row["updated_us"]}});
    }
    sendJson(res, 200, out);
  });

  // 준 키(cameras · hotspots)만 통째로 바꾼다 — cameras 는 요청자가 볼 수 있는 카메라 몫만(못 보는 카메라의 부채꼴은
  // 그대로 두고, 못 보는 카메라를 주면 없는 카메라와 같은 400 · 응답도 요청자 몫만). 하나라도 틀리면 저장하지 않고 400.
  api.route("PUT", "/api/v1/maps/:id", "camera.manage", [&d](const Request& req, Response& res, const auth::Principal& p) {
    const std::string id = req.path_params.at("id");
    db::RegionRepo regions(*d.db);
    if (!regions.get(id)) return sendError(res, 404, "not_found", "지역이 없다");
    const json in = body(req);
    if (!in.is_object()) return sendError(res, 400, "bad_request", "본문은 객체여야 한다");
    auto num = [](const json& o, const char* k, double def) {
      auto it = o.find(k);
      return it == o.end() ? std::optional<double>(def) : it->is_number() ? std::optional<double>(it->get<double>()) : std::nullopt;
    };
    auto old = d.db->query("SELECT cameras, hotspots FROM maps WHERE id=?", {id});
    json cams = old.empty() ? json::array() : json::parse(old[0]["cameras"].get<std::string>(), nullptr, false);
    json spots = old.empty() ? json::array() : json::parse(old[0]["hotspots"].get<std::string>(), nullptr, false);
    auto visible = [&](const std::string& cam) { return d.perms->cameraPerms(p, cam) != 0; };
    if (auto it = in.find("cameras"); it != in.end()) {
      if (!it->is_array() || it->size() > 1000) return sendError(res, 400, "bad_request", "cameras 는 1000개까지의 배열이다");
      std::set<std::string> seen;
      json kept = json::array();
      for (const auto& c : cams)
        if (c.is_object() && !visible(c.value("camera", ""))) kept.push_back(c);
      cams = std::move(kept);
      for (const auto& c : *it) {
        const std::string cam = c.is_object() ? c.value("camera", "") : "";
        if (cam.empty() || !db::CameraRepo(*d.db).get(cam) || !visible(cam) || !seen.insert(cam).second)
          return sendError(res, 400, "bad_request", "cameras[].camera 는 있는 카메라 id 이고 한 번씩이다");
        const auto dir = num(c, "dir_deg", 0), fov = num(c, "fov_deg", 60), range = num(c, "range", 0.12);
        if (!dir || !fov || !range || *dir < -360 || *dir > 360 || *fov < 1 || *fov > 360 || *range < 0.01 || *range > 1)
          return sendError(res, 400, "bad_request", "dir_deg −360~360 · fov_deg 1~360 · range 0.01~1");
        cams.push_back({{"camera", cam}, {"dir_deg", *dir}, {"fov_deg", *fov}, {"range", *range}});
      }
    }
    if (auto it = in.find("hotspots"); it != in.end()) {
      if (!it->is_array() || it->size() > 256) return sendError(res, 400, "bad_request", "hotspots 는 256개까지의 배열이다");
      const auto below = regions.descendants(id);
      spots = json::array();
      for (const auto& h : *it) {
        const std::string r = h.is_object() ? h.value("region_id", "") : "";
        if (r.empty() || r == id || !contains(below, r))
          return sendError(res, 400, "bad_request", "hotspots[].region_id 는 이 지역의 하위 지역이다");
        const auto x = num(h, "x", -1), y = num(h, "y", -1), w = num(h, "w", 0), hh = num(h, "h", 0);
        if (!x || !y || !w || !hh || *x < 0 || *y < 0 || *w <= 0 || *hh <= 0 || *x + *w > 1 || *y + *hh > 1)
          return sendError(res, 400, "bad_request", "hotspots[] 영역은 0~1 판 안이고 넓이가 있어야 한다");
        spots.push_back({{"region_id", r}, {"x", *x}, {"y", *y}, {"w", *w}, {"h", *hh}});
      }
    }
    const int64_t now = nvr::nowUs();
    d.db->upsert("maps", {{"id", id}, {"cameras", cams.dump()}, {"hotspots", spots.dump()}, {"updated_us", now}});
    json mine = json::array();
    for (const auto& c : cams)
      if (c.is_object() && visible(c.value("camera", ""))) mine.push_back(c);
    record(d, req, p, "map.update", id, {}, {{"cameras", mine.size()}, {"hotspots", spots.size()}});
    sendJson(res, 200, {{"id", id}, {"cameras", mine}, {"hotspots", spots}, {"updated_us", now}});
  });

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
    static const std::vector<std::string> kTypes = {"site", "building", "floor", "zone", "room"};
    if (!r.type.empty() && !contains(kTypes, r.type)) return "type 은 site · building · floor · zone · room 중 하나다";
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
              // 부모를 바꾸면 하위 카메라의 실효 권한이 바뀐다.
              const bool moved = r.parent_id != old->parent_id;
              if (moved)
                permWrite(d, d.auth->activeUsers(), [&] { repo.put(r); });
              else
                repo.put(r);
              record(d, req, p, moved ? "region.move" : "region.update", r.id, {},
                     {{"name", r.name}, {"type", r.type}, {"parent_id", {old->parent_id, r.parent_id}}});
              sendJson(res, 200, r);
            });

  // 지역을 지우면(안의 지역 · 카메라는 상위로) 볼 수 있는 사람이 어떻게 바뀌나(S11-05) — 하위 전체의 카메라.
  api.route("GET", "/api/v1/regions/:id/access-preview", "region.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::RegionRepo repo(*d.db);
              const auto id = req.path_params.at("id");
              if (!repo.get(id)) return sendError(res, 404, "not_found", "지역이 없다");
              std::vector<std::string> cams;
              for (const auto& r : repo.descendants(id))
                for (const auto& c : d.db->query("SELECT id FROM cameras WHERE region_id=?", {r}))
                  cams.push_back(c["id"].get<std::string>());
              auto out = accessPreview(d, p, cams, {std::nullopt, id});
              out["region_id"] = id;
              out["cameras"] = cams.size();
              sendJson(res, 200, out);
            });

  // 카메라를 다른 지역(region_id, 빈 값 = 지역 없음)으로 옮기면 볼 수 있는 사람이 어떻게 바뀌나(S11-04).
  api.route("GET", "/api/v1/cameras/:id/access-preview", "camera.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              const auto id = req.path_params.at("id");
              if (d.db->query("SELECT 1 AS x FROM cameras WHERE id=?", {id}).empty())
                return sendError(res, 404, "not_found", "카메라가 없다");
              if (!req.has_param("region_id"))
                return sendError(res, 400, "bad_request", "region_id 가 필요하다", {{"field", "region_id"}});
              const auto dest = req.get_param_value("region_id");
              if (!dest.empty() && !db::RegionRepo(*d.db).get(dest))
                return sendError(res, 400, "bad_request", "region_id 지역이 없다", {{"field", "region_id"}});
              auto out = accessPreview(d, p, {id}, {dest, {}});
              out["camera_id"] = id;
              out["region_id"] = dest;
              sendJson(res, 200, out);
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
              d.db->transaction([&](db::Database& db) {
                repo.remove(id);
                db.remove("maps", {{"id", id}});  // 그 지역의 지도도 함께(S17)
              });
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

  // 중첩은 1단계(S11-02 · R8.3): 상위는 있는 최상위 그룹이어야 하고, 하위 그룹이 있는 그룹은 남의 하위가 될 수 없다(자기 자신도 안 됨).
  auto checkGroup = [&d](const dto::Group& g) -> std::optional<std::string> {
    if (g.name.empty()) return "name 이 필요하다";
    if (g.parent_id.empty()) return std::nullopt;
    if (g.parent_id == g.id) return "자기 자신을 상위 그룹으로 둘 수 없다";
    db::GroupRepo repo(*d.db);
    const auto parent = repo.get(g.parent_id);
    if (!parent) return "parent_id 그룹이 없다";
    if (!parent->parent_id.empty()) return "그룹 중첩은 1단계까지다(상위 그룹이 이미 하위 그룹이다)";
    if (!d.db->query("SELECT 1 AS x FROM \"groups\" WHERE parent_id=? LIMIT 1", {g.id}).empty())
      return "그룹 중첩은 1단계까지다(하위 그룹이 있는 그룹)";
    return std::nullopt;
  };

  api.route("POST", "/api/v1/groups", "group.manage",
            [&d, checkGroup](const Request& req, Response& res, const auth::Principal& p) {
              auto j = body(req);
              auto g = j.get<dto::Group>();
              if (g.id.empty()) g.id = newId();
              db::GroupRepo repo(*d.db);
              if (repo.get(g.id)) return sendError(res, 409, "conflict", "이미 있는 그룹 id 다");
              if (auto e = checkGroup(g)) return sendError(res, 400, "bad_request", *e);
              // 하위 그룹으로 만들면 상위 그룹 규칙이 이 구성원에도 닿는다.
              permWrite(d, d.auth->activeUsers(), [&] {
                repo.put(g);
                repo.setMembers(g.id, g.members);
              });
              auditWrite(d, p, req, "group.create", g.id, g.name);
              sendJson(res, 201, *repo.get(g.id));
            });

  api.route("PUT", "/api/v1/groups/:id", "group.manage",
            [&d, checkGroup](const Request& req, Response& res, const auth::Principal& p) {
              db::GroupRepo repo(*d.db);
              auto old = repo.get(req.path_params.at("id"));
              if (!old) return sendError(res, 404, "not_found", "그룹이 없다");
              auto j = body(req);
              auto g = merged(*old, j);
              g.id = old->id;
              if (auto e = checkGroup(g)) return sendError(res, 400, "bad_request", *e);
              permWrite(d, d.auth->activeUsers(), [&] {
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
              // 하위 그룹이 고아가 되지 않도록 — 먼저 하위 그룹을 최상위로 옮긴다(클라이언트 S11 이 그렇게 보낸다).
              if (!d.db->query("SELECT 1 AS x FROM \"groups\" WHERE parent_id=? LIMIT 1", {id}).empty())
                return sendError(res, 409, "conflict", "하위 그룹이 있는 그룹은 지울 수 없다");
              permWrite(d, d.auth->activeUsers(), [&] { repo.remove(id); });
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
              permWrite(d, d.auth->activeUsers(), [&] { repo.setMembers(id, members); });
              auditWrite(d, p, req, "group.members", id, json(members).dump());
              sendJson(res, 200, *repo.get(id));
            });

  // ---- users ----

  api.route("GET", "/api/v1/users", "user.manage", [&d](const Request&, Response& res, const auth::Principal&) {
    json out = json::array();
    for (const auto& u : db::UserRepo(*d.db).list()) out.push_back(userOut(d, u));
    sendJson(res, 200, out);
  });

  api.route("GET", "/api/v1/users/:id", "user.manage",
            [&d](const Request& req, Response& res, const auth::Principal&) {
              auto u = db::UserRepo(*d.db).get(req.path_params.at("id"));
              if (!u) return sendError(res, 404, "not_found", "사용자가 없다");
              sendJson(res, 200, userOut(d, *u));
            });

  // 그 사용자의 열린 세션(S12 — 폐기 · 만료 안 된 것). 토큰 · 재개 해시는 싣지 않는다.
  api.route("GET", "/api/v1/users/:id/sessions", "user.manage",
            [&d](const Request& req, Response& res, const auth::Principal&) {
              const std::string id = req.path_params.at("id");
              if (!db::UserRepo(*d.db).get(id)) return sendError(res, 404, "not_found", "사용자가 없다");
              json out = json::array();
              for (const auto& r : d.db->query(
                       "SELECT s.session_id, s.kind, s.created_us, s.absolute_until_us, s.ip, s.origin_node, s.locked_us, "
                       "a.state, a.last_activity_us, a.last_seen_us FROM sessions s LEFT JOIN session_activity a "
                       "ON a.session_id = s.session_id WHERE s.user_id=? AND s.revoked_us IS NULL AND s.absolute_until_us>? "
                       "ORDER BY s.created_us",
                       {id, nvr::nowUs()}))
                out.push_back(r);
              sendJson(res, 200, {{"user_id", id}, {"sessions", out}});
            });

  // 그 사용자의 열린 영상 스트림(S12-07) — {user_id, streams:[{session_id, stream_id, kind, cameras}]}. 세션 키는 내보내지 않는다.
  api.route("GET", "/api/v1/users/:id/media-streams", "user.manage",
            [&d](const Request& req, Response& res, const auth::Principal&) {
              const std::string id = req.path_params.at("id");
              if (!db::UserRepo(*d.db).get(id)) return sendError(res, 404, "not_found", "사용자가 없다");
              json out = json::array();
              if (d.user_streams)
                for (auto s : d.user_streams(id)) {
                  const auto sid = d.db->query("SELECT session_id FROM sessions WHERE token_hash=?", {s["token_hash"]});
                  s.erase("token_hash");
                  s["session_id"] = sid.empty() ? json() : sid[0]["session_id"];
                  out.push_back(std::move(s));
                }
              sendJson(res, 200, {{"user_id", id}, {"streams", out}});
            });

  // 세션 강제 종료(S12) — 사유 필수. 그 세션의 REST · SSE · Media 가 끊긴다(Media 는 ERROR{revoked}). 감사 session.revoke.
  api.route("POST", "/api/v1/users/:id/sessions/:sid/end", "user.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              const std::string id = req.path_params.at("id"), sid = req.path_params.at("sid");
              const auto reason = body(req).value("reason", "");
              if (reason.empty()) return sendError(res, 400, "bad_request", "reason 이 필요하다", {{"field", "reason"}});
              if (d.db->query("SELECT 1 FROM sessions WHERE session_id=? AND user_id=? AND revoked_us IS NULL", {sid, id}).empty())
                return sendError(res, 404, "not_found", "그 사용자의 열린 세션이 없다");
              d.auth->endSession(sid, "revoked");
              record(d, req, p, "session.revoke", sid, reason, {{"user_id", id}});
              ok(res);
            });

  auto checkUser = [&d](const dto::User& u) -> std::optional<std::string> {
    if (u.username.empty()) return "username 이 필요하다";
    db::RoleRepo roles(*d.db);
    for (const auto& r : u.roles)
      if (!roles.get(r)) return "없는 프로파일: " + r;
    return std::nullopt;
  };
  // 계정 이름 규칙(34장 3.4.1 ④) — 만들 때와 이름을 바꿀 때만 본다.
  auto badUsername = [&d](const std::string& name, Response& res) {
    const auto why = d.auth->usernameViolation(name);
    if (why.empty()) return false;
    if (why == "reserved_username")
      sendError(res, 400, why, "쓸 수 없는 계정 이름이다(금지 이름)");
    else
      sendError(res, 400, why, "계정 이름은 3~32자의 영문 · 숫자 · . _ - 만 쓴다", {{"field", "username"}});
    return true;
  };
  auto usernameTaken = [&d](const dto::User& u) {
    auto other = db::UserRepo(*d.db).findByUsername(u.username);
    return other && other->id != u.id;
  };
  // 관리자가 정한 비밀번호의 조합 규칙. 임시 비밀번호 정책이면 ID 포함 금지까지 본다.
  auto weakAdminPassword = [&d](const dto::User& u, std::string_view pw, Response& res) {
    const auto v = auth::passwordPolicy(pw, d.auth->policy().admin_password_temporary ? u.username : "");
    if (v.empty()) return false;
    sendError(res, 400, "weak_password", "비밀번호가 조합 규칙을 어긴다", {{"violations", v}});
    return true;
  };
  // 할당할 프로파일의 직무 분리 · 부여 상한
  auto checkAssign = [&d](const Request& req, Response& res, const auth::Principal& p, const std::string& target,
                          const std::vector<std::string>& before, const std::vector<std::string>& after) {
    const auto profiles = profilesOf(*d.db, after);
    if (auth::sodConflict(profiles)) {
      deny(d, req, res, p, 409, "sod_conflict", target, "감사 조회 권한은 다른 권한과 함께 가질 수 없다");
      return false;
    }
    if (!auth::canAssign(p, before, profiles)) {
      deny(d, req, res, p, 403, "grant_exceeds_actor", target, "자기가 가진 권한을 넘는 프로파일은 할당할 수 없다");
      return false;
    }
    return true;
  };

  api.route("POST", "/api/v1/users", "user.manage",
            [&d, checkUser, badUsername, usernameTaken, weakAdminPassword, checkAssign](
                const Request& req, Response& res, const auth::Principal& p) {
              auto secret = secretBody(req);
              const auto pw = secret.view("password");
              auto u = secret.rest.get<dto::User>();
              u.id = newId();
              if (pw.empty()) return sendError(res, 400, "bad_request", "password 가 필요하다");
              if (auto e = checkUser(u)) return sendError(res, 400, "bad_request", *e);
              if (badUsername(u.username, res)) return;
              if (weakAdminPassword(u, pw, res)) return;
              if (usernameTaken(u)) return sendError(res, 409, "conflict", "이미 있는 username 이다");
              if (!checkAssign(req, res, p, u.username, {}, u.roles)) return;
              // 강제 변경 여부는 서버가 정한다(요청 본문 값을 믿지 않는다).
              const bool temporary = d.auth->policy().admin_password_temporary;
              u.must_change_password = temporary;
              db::UserRepo repo(*d.db);
              repo.put(u, std::nullopt);
              d.auth->setPassword(u.id, pw, temporary);
              record(d, req, p, "user.create", u.id, {}, {{"username", u.username}, {"roles", u.roles}});
              sendJson(res, 201, *repo.get(u.id));
            });

  api.route("PUT", "/api/v1/users/:id", "user.manage",
            [&d, checkUser, badUsername, usernameTaken, weakAdminPassword, checkAssign](
                const Request& req, Response& res, const auth::Principal& p) {
              db::UserRepo repo(*d.db);
              auto old = repo.get(req.path_params.at("id"));
              if (!old) return sendError(res, 404, "not_found", "사용자가 없다");
              auto secret = secretBody(req);
              const auto pw = secret.view("password");
              auto u = merged(*old, secret.rest);
              u.id = old->id;
              u.must_change_password = old->must_change_password;
              const bool roles_changed = u.roles != old->roles;
              if (u.id == p.user_id && (roles_changed || u.enabled != old->enabled || !pw.empty()))
                return deny(d, req, res, p, 403, "self_change", u.id,
                            "자기 계정의 프로파일 · 활성 · 비밀번호는 바꿀 수 없다(비밀번호는 /auth/password)");
              if (auto e = checkUser(u)) return sendError(res, 400, "bad_request", *e);
              if (u.username != old->username && badUsername(u.username, res)) return;
              if (!pw.empty() && weakAdminPassword(u, pw, res)) return;
              if (usernameTaken(u)) return sendError(res, 409, "conflict", "이미 있는 username 이다");
              if (!checkAssign(req, res, p, u.id, old->roles, u.roles)) return;
              if (auto role = lastHolderLost(*d.db, *old, &u))
                return deny(d, req, res, p, 409, "last_holder", u.id,
                            "마지막 " + *role + " 보유자는 비활성 · 해제할 수 없다");
              permWrite(d, {u.id}, [&] { repo.put(u, std::nullopt); });
              if (!pw.empty()) d.auth->setPassword(u.id, pw, d.auth->policy().admin_password_temporary);
              if (!u.enabled) d.auth->dropSessions(u.id);
              json detail = {{"username", u.username}, {"enabled", {old->enabled, u.enabled}}, {"password", !pw.empty()}};
              if (u.username != old->username) detail["username"] = {old->username, u.username};
              record(d, req, p, "user.update", u.id, {}, detail);
              if (roles_changed) record(d, req, p, "user.roles", u.id, {}, {{"roles", {old->roles, u.roles}}});
              sendJson(res, 200, *repo.get(u.id));
            });

  api.route("DELETE", "/api/v1/users/:id", "user.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::UserRepo repo(*d.db);
              auto id = req.path_params.at("id");
              auto old = repo.get(id);
              if (!old) return sendError(res, 404, "not_found", "사용자가 없다");
              if (id == p.user_id) return deny(d, req, res, p, 403, "self_change", id, "자기 계정은 지울 수 없다");
              if (auto role = lastHolderLost(*d.db, *old, nullptr))
                return deny(d, req, res, p, 409, "last_holder", id, "마지막 " + *role + " 보유자는 지울 수 없다");
              permWrite(d, {id}, [&] { repo.remove(id); });
              d.auth->dropSessions(id);
              d.db->exec("DELETE FROM user_lockout WHERE user_id=?", {id});
              // 지운 사용자의 로그인 시각 · IP(개인정보)를 남기지 않는다(노드 로컬 표 — 이 노드 것)
              d.db->exec("DELETE FROM user_login WHERE user_id=?", {id});
              record(d, req, p, "user.delete", id, {}, {{"username", old->username}});
              ok(res);
            });

  // 계정 잠금(인증 실패) 해제 — 사유 필수
  api.route("POST", "/api/v1/users/:id/unlock", "user.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              auto id = req.path_params.at("id");
              if (!db::UserRepo(*d.db).get(id)) return sendError(res, 404, "not_found", "사용자가 없다");
              if (id == p.user_id) return deny(d, req, res, p, 403, "self_change", id, "자기 계정의 잠금은 풀 수 없다");
              const auto reason = body(req).value("reason", "");
              if (reason.empty()) return sendError(res, 400, "bad_request", "reason 이 필요하다", {{"field", "reason"}});
              d.auth->unlockAccount(id);
              record(d, req, p, "auth.unlock_account", id, reason);
              ok(res);
            });

  // 비밀번호 초기화 — 다음 로그인 때 바꾸게 하고 그 계정의 세션을 끊는다. 사유 필수
  api.route("POST", "/api/v1/users/:id/password-reset", "user.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              auto id = req.path_params.at("id");
              auto u = db::UserRepo(*d.db).get(id);
              if (!u) return sendError(res, 404, "not_found", "사용자가 없다");
              if (id == p.user_id)
                return deny(d, req, res, p, 403, "self_change", id, "자기 비밀번호는 /auth/password 로 바꾼다");
              auto secret = secretBody(req);
              const auto reason = secret.rest.value("reason", "");
              if (reason.empty()) return sendError(res, 400, "bad_request", "reason 이 필요하다", {{"field", "reason"}});
              const auto pw = secret.view("password");
              if (auto v = d.auth->passwordViolations(id, u->username, pw); !v.empty())
                return sendError(res, 400, "weak_password", "비밀번호가 조합 규칙을 어긴다", {{"violations", v}});
              d.auth->setPassword(id, pw, true);
              d.auth->unlockAccount(id);
              d.auth->dropSessions(id);
              record(d, req, p, "auth.password_reset", id, reason);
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

  // 프로파일 내용의 직무 분리(그 프로파일을 가진 사용자의 합집합까지) · 부여 상한
  auto checkProfile = [&d](const Request& req, Response& res, const auth::Principal& p, const dto::RoleProfile& r) {
    bool sod = auth::sodConflict({r});
    for (const auto& uid : usersWithRole(*d.db, r.id)) {
      if (sod) break;
      auto u = db::UserRepo(*d.db).get(uid);
      if (!u) continue;
      auto profiles = profilesOf(*d.db, u->roles);
      std::erase_if(profiles, [&](const dto::RoleProfile& x) { return x.id == r.id; });
      profiles.push_back(r);
      sod = auth::sodConflict(profiles);
    }
    if (sod) {
      deny(d, req, res, p, 409, "sod_conflict", r.id, "감사 조회 권한은 다른 권한과 함께 가질 수 없다");
      return false;
    }
    if (!auth::canGrant(p, r)) {
      deny(d, req, res, p, 403, "grant_exceeds_actor", r.id, "자기가 가진 권한을 넘는 프로파일은 만들 수 없다");
      return false;
    }
    return true;
  };

  api.route("POST", "/api/v1/roles", "role.manage",
            [&d, checkProfile](const Request& req, Response& res, const auth::Principal& p) {
              auto r = body(req).get<dto::RoleProfile>();
              if (r.id.empty()) r.id = newId();
              r.builtin = false;
              if (auto e = checkRole(r)) return sendError(res, 400, "bad_request", *e);
              db::RoleRepo repo(*d.db);
              if (repo.get(r.id)) return sendError(res, 409, "conflict", "이미 있는 프로파일 id 다");
              if (!checkProfile(req, res, p, r)) return;
              repo.put(r);
              record(d, req, p, "role.create", r.id, {}, r);
              sendJson(res, 201, r);
            });

  api.route("PUT", "/api/v1/roles/:id", "role.manage",
            [&d, checkProfile](const Request& req, Response& res, const auth::Principal& p) {
              db::RoleRepo repo(*d.db);
              auto old = repo.get(req.path_params.at("id"));
              if (!old) return sendError(res, 404, "not_found", "프로파일이 없다");
              if (old->builtin)
                return deny(d, req, res, p, 409, "builtin", old->id, "기본 프로파일은 고칠 수 없다(복제해서 쓴다)");
              auto r = merged(*old, body(req));
              r.id = old->id;
              r.builtin = false;
              if (auto e = checkRole(r)) return sendError(res, 400, "bad_request", *e);
              if (!checkProfile(req, res, p, r)) return;
              permWrite(d, usersWithRole(*d.db, r.id), [&] { repo.put(r); });
              record(d, req, p, "role.update", r.id, {}, {{"before", *old}, {"after", r}});
              sendJson(res, 200, r);
            });

  api.route("DELETE", "/api/v1/roles/:id", "role.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::RoleRepo repo(*d.db);
              auto r = repo.get(req.path_params.at("id"));
              if (!r) return sendError(res, 404, "not_found", "프로파일이 없다");
              if (r->builtin) return deny(d, req, res, p, 409, "builtin", r->id, "기본 프로파일은 지울 수 없다");
              const auto holders = usersWithRole(*d.db, r->id);
              permWrite(d, holders, [&] { repo.remove(r->id); });
              record(d, req, p, "role.delete", r->id);
              ok(res);
            });
}

}  // namespace nvr::server::api
