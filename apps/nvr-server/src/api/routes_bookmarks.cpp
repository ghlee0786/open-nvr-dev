// 북마크 REST(PRD R12 「GET/POST/DELETE /bookmarks」 · R7.5 · S21) — nvr.db bookmarks(복제). 권한은 그 카메라의 BOOKMARK.
// 이름은 PRD 열(camera_id · start_us · title · note)이 기준이고, 클라이언트 S4 · S21 이 쓰는 별칭(camera · at_us · name · memo)도
// 받고 같이 낸다. 잠금 · 해제(/lock · /unlock — retention_holds)는 2단계(U7)라 여기 없다. 잠긴 북마크 삭제는 storage.manage + 사유.
#include "api/core_routes.h"
#include "nvrcore/time.h"

namespace nvr::server::api {

using nlohmann::json;

namespace {

json out(json r) {
  r["camera"] = r["camera_id"];
  r["at_us"] = r["start_us"];
  r["name"] = r["title"];
  r["memo"] = r["note"];
  r["locked"] = r["locked"].is_number() && r["locked"].get<int64_t>() != 0;
  return r;
}

// 별칭이 있으면 PRD 이름으로
std::string str(const json& b, const char* key, const char* alias) {
  if (b.contains(key) && b[key].is_string()) return b[key];
  if (b.contains(alias) && b[alias].is_string()) return b[alias];
  return {};
}
std::optional<int64_t> num(const json& b, const char* key, const char* alias) {
  for (const char* k : {key, alias})
    if (k && b.contains(k) && b[k].is_number_integer()) return b[k].get<int64_t>();
  return std::nullopt;
}

bool allowed(const RouteContext& d, const auth::Principal& p, const std::string& camera) {
  return (d.perms->cameraPerms(p, camera) & nvr::perm::BOOKMARK) != 0;
}

std::vector<std::string> split(const std::string& s) {
  std::vector<std::string> v;
  size_t i = 0;
  while (i <= s.size()) {
    const size_t j = std::min(s.find(',', i), s.size());
    if (j > i) v.push_back(s.substr(i, j - i));
    i = j + 1;
  }
  return v;
}

}  // namespace

void registerBookmarkRoutes(ApiServer& api, RouteContext& d) {
  // ?cameras=a,b(또는 camera=) · from=&to=(구간이 겹치는 것) → {bookmarks:[…]} 시각순. 그 카메라에 BOOKMARK 가 있는 것만.
  api.route("GET", "/api/v1/bookmarks", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    auto cams = split(req.get_param_value("cameras"));
    if (req.has_param("camera")) cams.push_back(req.get_param_value("camera"));
    int64_t from = 0, to = 0;
    try {
      if (req.has_param("from")) from = std::stoll(req.get_param_value("from"));
      if (req.has_param("to")) to = std::stoll(req.get_param_value("to"));
    } catch (...) {
      return sendError(res, 400, "bad_request", "from · to 는 μs 정수다");
    }
    std::string sql = "SELECT * FROM bookmarks WHERE 1=1";
    std::vector<json> args;
    if (from > 0) {
      sql += " AND end_us>=?";
      args.push_back(from);
    }
    if (to > 0) {
      sql += " AND start_us<=?";
      args.push_back(to);
    }
    sql += " ORDER BY start_us LIMIT 5000";
    json items = json::array();
    for (auto& r : d.db->query(sql, args)) {
      const std::string cam = r["camera_id"];
      if (!cams.empty() && std::find(cams.begin(), cams.end(), cam) == cams.end()) continue;
      if (allowed(d, p, cam)) items.push_back(out(std::move(r)));
    }
    sendJson(res, 200, {{"bookmarks", items}});
  });

  // {camera_id|camera, start_us|at_us, end_us?, title|name?, note|memo?} → 201 북마크. end_us 가 없으면 start_us(한 시각).
  api.route("POST", "/api/v1/bookmarks", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    const json b = body(req);
    const std::string cam = str(b, "camera_id", "camera");
    const auto start = num(b, "start_us", "at_us");
    if (cam.empty() || !start || *start <= 0)
      return sendError(res, 400, "bad_request", "camera_id · start_us 가 필요하다");
    const int64_t end = num(b, "end_us", nullptr).value_or(*start);
    if (end < *start) return sendError(res, 400, "bad_request", "end_us 는 start_us 보다 앞일 수 없다", {{"field", "end_us"}});
    if (d.db->query("SELECT 1 AS x FROM cameras WHERE id=?", {cam}).empty() || !allowed(d, p, cam))
      return sendError(res, 404, "not_found", "카메라가 없다");
    const json row = {{"id", newId()},         {"camera_id", cam},    {"start_us", *start},
                      {"end_us", end},         {"title", str(b, "title", "name")}, {"note", str(b, "note", "memo")},
                      {"created_by", p.username}, {"created_us", nvr::nowUs()}, {"locked", 0}};
    d.db->upsert("bookmarks", row);
    sendJson(res, 201, out(d.db->query("SELECT * FROM bookmarks WHERE id=?", {row["id"]})[0]));
  });

  // 수정(BOOKMARK — 생성 · 수정): {title|name?, note|memo?}
  api.route("PUT", "/api/v1/bookmarks/:id", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    auto rows = d.db->query("SELECT * FROM bookmarks WHERE id=?", {req.path_params.at("id")});
    if (rows.empty() || !allowed(d, p, rows[0]["camera_id"])) return sendError(res, 404, "not_found", "북마크가 없다");
    const json b = body(req);
    json row = rows[0];
    if (b.contains("title") || b.contains("name")) row["title"] = str(b, "title", "name");
    if (b.contains("note") || b.contains("memo")) row["note"] = str(b, "note", "memo");
    d.db->upsert("bookmarks", row);
    sendJson(res, 200, out(row));
  });

  // 삭제(BOOKMARK). 잠긴 북마크는 storage.manage + 사유(R8.2 · 증거 보존 잠금) — 감사 bookmark.delete.
  api.route("DELETE", "/api/v1/bookmarks/:id", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    auto rows = d.db->query("SELECT * FROM bookmarks WHERE id=?", {req.path_params.at("id")});
    if (rows.empty() || !allowed(d, p, rows[0]["camera_id"])) return sendError(res, 404, "not_found", "북마크가 없다");
    const bool locked = rows[0]["locked"].is_number() && rows[0]["locked"].get<int64_t>() != 0;
    const json b = req.body.empty() ? json::object() : json::parse(req.body, nullptr, false);
    // 사유는 본문 {reason} 또는 ?reason=(DELETE 본문을 못 싣는 클라이언트)
    const std::string reason = b.is_object() && b.contains("reason") ? b.value("reason", "") : req.get_param_value("reason");
    if (locked && !d.perms->hasGlobal(p, "storage.manage"))
      return sendError(res, 403, "forbidden", "잠긴 북마크 삭제는 storage.manage 가 필요하다");
    if (locked && reason.empty()) return sendError(res, 400, "bad_request", "잠긴 북마크 삭제는 사유가 필요하다", {{"field", "reason"}});
    d.db->remove("bookmarks", {{"id", rows[0]["id"]}});
    auth::AuditEvent e;
    e.action = "bookmark.delete";
    e.user_id = p.user_id;
    e.username = p.username;
    e.ip = req.remote_addr;
    e.target = rows[0]["id"];
    e.reason = reason;
    e.detail = {{"camera_id", rows[0]["camera_id"]}, {"start_us", rows[0]["start_us"]}, {"end_us", rows[0]["end_us"]}, {"locked", locked}};
    d.audit->write(e);
    ok(res);
  });
}

}  // namespace nvr::server::api
