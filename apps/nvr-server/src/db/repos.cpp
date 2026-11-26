#include "db/repos.h"

#include <algorithm>
#include <map>
#include <set>

#include "nvrcore/encoding.h"
#include "nvrcore/time.h"

namespace nvr::server::db {

using nlohmann::json;

namespace {

const std::set<std::string> kCameraJsonCols = {"onvif_profiles", "services",   "capabilities", "media_profiles",
                                               "recording",      "rtsp_cache", "audio_basis",  "credential_hosts",
                                               "ptz_limits",     "privacy_masks"};
// DTO 에만 있는 출력 · 입력 전용 필드
const std::set<std::string> kCameraNotStored = {"effective_perms", "groups", "password"};

json emptyToNull(const json& v) {
  if (v.is_string() && v.get_ref<const std::string&>().empty()) return nullptr;
  return v;
}

json jsonCol(const json& v) { return v.is_null() ? json(nullptr) : json(v.dump()); }

json parseCol(const json& v) {
  if (!v.is_string()) return v;
  auto j = json::parse(v.get<std::string>(), nullptr, false);
  return j.is_discarded() ? json(nullptr) : j;
}

bool boolCol(const json& row, const char* key, bool def) {
  auto it = row.find(key);
  if (it == row.end() || it->is_null()) return def;
  return it->is_boolean() ? it->get<bool>() : it->get<int64_t>() != 0;
}

std::string strCol(const json& row, const char* key) {
  auto it = row.find(key);
  return it == row.end() || !it->is_string() ? std::string{} : it->get<std::string>();
}

json cameraRow(const dto::Camera& c) {
  json row = json::object();
  const json j = c;
  for (const auto& [k, v] : j.items()) {
    if (kCameraNotStored.count(k)) continue;
    row[k] = kCameraJsonCols.count(k) ? jsonCol(v) : emptyToNull(v);
  }
  row["enabled"] = c.enabled ? 1 : 0;
  return row;
}

dto::Camera rowCamera(const json& row) {
  json j = json::object();
  for (const auto& [k, v] : row.items()) {
    if (k == "password_enc") continue;
    j[k] = kCameraJsonCols.count(k) ? parseCol(v) : v;
  }
  j["enabled"] = boolCol(row, "enabled", true);
  j["allow_basic_auth"] = boolCol(row, "allow_basic_auth", false);
  return j.get<dto::Camera>();
}

dto::Region rowRegion(const json& row) {
  dto::Region r;
  r.id = strCol(row, "id");
  r.parent_id = strCol(row, "parent_id");
  r.name = strCol(row, "name");
  r.sort = row["sort"].is_null() ? 0 : row["sort"].get<int>();
  r.type = strCol(row, "type");
  return r;
}

dto::RoleProfile rowRole(const json& row) {
  auto p = parseCol(row["profile"]);
  dto::RoleProfile r = p.is_object() ? p.get<dto::RoleProfile>() : dto::RoleProfile{};
  r.id = strCol(row, "id");
  if (!row["name"].is_null()) r.name = strCol(row, "name");
  r.builtin = boolCol(row, "builtin", false);
  return r;
}

}  // namespace

// ---- CameraRepo ----

std::vector<dto::Camera> CameraRepo::list() {
  std::vector<dto::Camera> out;
  for (const auto& r : db_.query("SELECT * FROM cameras ORDER BY name, id")) out.push_back(rowCamera(r));
  return out;
}

std::optional<dto::Camera> CameraRepo::get(const std::string& id) {
  auto rows = db_.query("SELECT * FROM cameras WHERE id=?", {id});
  if (rows.empty()) return std::nullopt;
  return rowCamera(rows[0]);
}

void CameraRepo::put(const dto::Camera& cam, std::optional<std::vector<uint8_t>> password_enc) {
  db_.transaction([&](Database& d) {
    json row = cameraRow(cam);
    int64_t now = nvr::nowUs();
    auto old = d.query("SELECT created_us FROM cameras WHERE id=?", {cam.id});
    if (!old.empty() && !old[0]["created_us"].is_null())
      row["created_us"] = old[0]["created_us"];
    else
      row["created_us"] = cam.created_us ? cam.created_us : now;
    row["updated_us"] = now;
    if (password_enc) row["password_enc"] = {{"$b64", nvr::base64Encode(*password_enc)}};
    d.upsert("cameras", row);
  });
}

void CameraRepo::remove(const std::string& id) {
  db_.transaction([&](Database& d) {
    for (const auto& m : d.query("SELECT group_id FROM group_members WHERE camera_id=?", {id}))
      d.remove("group_members", {{"group_id", m["group_id"]}, {"camera_id", id}});
    d.remove("cameras", {{"id", id}});
  });
}

std::optional<std::vector<uint8_t>> CameraRepo::passwordEnc(const std::string& id) {
  auto rows = db_.query("SELECT password_enc FROM cameras WHERE id=?", {id});
  if (rows.empty() || !rows[0]["password_enc"].is_object()) return std::nullopt;
  return nvr::base64Decode(rows[0]["password_enc"]["$b64"].get<std::string>());
}

void CameraRepo::updateFields(const std::string& id, const json& cols) {
  json row = json::object();
  for (const auto& [k, v] : cols.items()) {
    if (kCameraNotStored.count(k)) continue;
    if (kCameraJsonCols.count(k))
      row[k] = v.is_string() || v.is_null() ? v : jsonCol(v);
    else
      row[k] = emptyToNull(v);
  }
  row["id"] = id;
  row["updated_us"] = nvr::nowUs();
  db_.upsert("cameras", row);
}

// ---- RegionRepo ----

std::vector<dto::Region> RegionRepo::list() {
  std::vector<dto::Region> out;
  for (const auto& r : db_.query("SELECT * FROM regions ORDER BY sort, name, id")) out.push_back(rowRegion(r));
  return out;
}

std::optional<dto::Region> RegionRepo::get(const std::string& id) {
  auto rows = db_.query("SELECT * FROM regions WHERE id=?", {id});
  if (rows.empty()) return std::nullopt;
  return rowRegion(rows[0]);
}

void RegionRepo::put(const dto::Region& r) {
  db_.upsert("regions", {{"id", r.id}, {"parent_id", emptyToNull(r.parent_id)}, {"name", r.name}, {"sort", r.sort},
                         {"type", emptyToNull(r.type)}});
}

void RegionRepo::remove(const std::string& id) { db_.remove("regions", {{"id", id}}); }

std::vector<std::string> RegionRepo::descendants(const std::string& id) {
  std::multimap<std::string, std::string> children;
  for (const auto& r : db_.query("SELECT id, parent_id FROM regions"))
    if (r["parent_id"].is_string()) children.emplace(r["parent_id"].get<std::string>(), r["id"].get<std::string>());
  std::vector<std::string> out{id};
  std::set<std::string> seen{id};  // 순환이 들어와도 멈춘다
  for (size_t i = 0; i < out.size(); ++i) {
    auto [b, e] = children.equal_range(out[i]);
    for (auto it = b; it != e; ++it)
      if (seen.insert(it->second).second) out.push_back(it->second);
  }
  return out;
}

// ---- GroupRepo ----

std::vector<dto::Group> GroupRepo::list() {
  std::map<std::string, std::vector<std::string>> members;
  for (const auto& m : db_.query("SELECT group_id, camera_id FROM group_members ORDER BY sort, camera_id"))
    members[m["group_id"].get<std::string>()].push_back(m["camera_id"].get<std::string>());
  std::vector<dto::Group> out;
  for (const auto& r : db_.query("SELECT * FROM \"groups\" ORDER BY sort, name, id")) {
    dto::Group g{strCol(r, "id"), strCol(r, "name"), r["sort"].is_null() ? 0 : r["sort"].get<int>(), {}, strCol(r, "parent_id")};
    g.members = members[g.id];
    out.push_back(std::move(g));
  }
  return out;
}

std::optional<dto::Group> GroupRepo::get(const std::string& id) {
  auto rows = db_.query("SELECT * FROM \"groups\" WHERE id=?", {id});
  if (rows.empty()) return std::nullopt;
  dto::Group g{id, strCol(rows[0], "name"), rows[0]["sort"].is_null() ? 0 : rows[0]["sort"].get<int>(), {},
               strCol(rows[0], "parent_id")};
  for (const auto& m : db_.query("SELECT camera_id FROM group_members WHERE group_id=? ORDER BY sort, camera_id", {id}))
    g.members.push_back(m["camera_id"].get<std::string>());
  return g;
}

void GroupRepo::put(const dto::Group& g) {
  db_.upsert("groups", {{"id", g.id}, {"name", g.name}, {"sort", g.sort}, {"parent_id", emptyToNull(g.parent_id)}});
}

void GroupRepo::remove(const std::string& id) {
  db_.transaction([&](Database& d) {
    setMembers(id, {});
    d.remove("groups", {{"id", id}});
  });
}

void GroupRepo::setMembers(const std::string& group_id, const std::vector<std::string>& camera_ids) {
  db_.transaction([&](Database& d) {
    for (const auto& m : d.query("SELECT camera_id FROM group_members WHERE group_id=?", {group_id})) {
      auto cam = m["camera_id"].get<std::string>();
      if (std::find(camera_ids.begin(), camera_ids.end(), cam) == camera_ids.end())
        d.remove("group_members", {{"group_id", group_id}, {"camera_id", cam}});
    }
    for (size_t i = 0; i < camera_ids.size(); ++i)
      d.upsert("group_members", {{"group_id", group_id}, {"camera_id", camera_ids[i]}, {"sort", static_cast<int>(i)}});
  });
}

std::vector<std::string> GroupRepo::groupsOf(const std::string& camera_id) {
  std::vector<std::string> out;
  for (const auto& m : db_.query("SELECT group_id FROM group_members WHERE camera_id=? ORDER BY group_id", {camera_id}))
    out.push_back(m["group_id"].get<std::string>());
  return out;
}

// ---- UserRepo ----

namespace {

dto::User rowUser(Database& db, const json& row) {
  dto::User u;
  u.id = strCol(row, "id");
  u.username = strCol(row, "username");
  u.display_name = strCol(row, "display_name");
  u.enabled = boolCol(row, "enabled", true);
  u.must_change_password = boolCol(row, "must_change_password", false);
  for (const auto& r : db.query("SELECT role_id FROM user_roles WHERE user_id=? ORDER BY role_id", {u.id}))
    u.roles.push_back(r["role_id"].get<std::string>());
  return u;
}

}  // namespace

std::vector<dto::User> UserRepo::list() {
  std::vector<dto::User> out;
  for (const auto& r : db_.query("SELECT * FROM users ORDER BY username")) out.push_back(rowUser(db_, r));
  return out;
}

std::optional<dto::User> UserRepo::get(const std::string& id) {
  auto rows = db_.query("SELECT * FROM users WHERE id=?", {id});
  if (rows.empty()) return std::nullopt;
  return rowUser(db_, rows[0]);
}

std::optional<dto::User> UserRepo::findByUsername(const std::string& username) {
  auto rows = db_.query("SELECT * FROM users WHERE username=?", {username});
  if (rows.empty()) return std::nullopt;
  return rowUser(db_, rows[0]);
}

bool UserRepo::empty() { return db_.query("SELECT 1 AS x FROM users LIMIT 1").empty(); }

std::string UserRepo::passwordHash(const std::string& id) {
  auto rows = db_.query("SELECT password_hash FROM users WHERE id=?", {id});
  return rows.empty() ? std::string{} : strCol(rows[0], "password_hash");
}

void UserRepo::put(const dto::User& user, std::optional<std::string> password_hash) {
  db_.transaction([&](Database& d) {
    int64_t now = nvr::nowUs();
    json row = {{"id", user.id},
                {"username", user.username},
                {"display_name", emptyToNull(user.display_name)},
                {"must_change_password", user.must_change_password ? 1 : 0},
                {"enabled", user.enabled ? 1 : 0},
                {"updated_us", now}};
    if (d.query("SELECT 1 AS x FROM users WHERE id=?", {user.id}).empty()) row["created_us"] = now;
    if (password_hash) {
      row["password_hash"] = *password_hash;
      row["password_changed_us"] = now;
    }
    d.upsert("users", row);
    for (const auto& r : d.query("SELECT role_id FROM user_roles WHERE user_id=?", {user.id})) {
      auto role = r["role_id"].get<std::string>();
      if (std::find(user.roles.begin(), user.roles.end(), role) == user.roles.end())
        d.remove("user_roles", {{"user_id", user.id}, {"role_id", role}});
    }
    for (const auto& role : user.roles) d.upsert("user_roles", {{"user_id", user.id}, {"role_id", role}});
  });
}

void UserRepo::setPassword(const std::string& id, const std::string& password_hash, bool must_change) {
  int64_t now = nvr::nowUs();
  db_.upsert("users", {{"id", id},
                       {"password_hash", password_hash},
                       {"must_change_password", must_change ? 1 : 0},
                       {"password_changed_us", now},
                       {"updated_us", now}});
}

void UserRepo::remove(const std::string& id) {
  db_.transaction([&](Database& d) {
    for (const auto& r : d.query("SELECT role_id FROM user_roles WHERE user_id=?", {id}))
      d.remove("user_roles", {{"user_id", id}, {"role_id", r["role_id"]}});
    d.remove("users", {{"id", id}});
  });
}

// ---- RoleRepo ----

std::vector<dto::RoleProfile> RoleRepo::list() {
  std::vector<dto::RoleProfile> out;
  for (const auto& r : db_.query("SELECT * FROM roles ORDER BY builtin DESC, name, id")) out.push_back(rowRole(r));
  return out;
}

std::optional<dto::RoleProfile> RoleRepo::get(const std::string& id) {
  auto rows = db_.query("SELECT * FROM roles WHERE id=?", {id});
  if (rows.empty()) return std::nullopt;
  return rowRole(rows[0]);
}

void RoleRepo::put(const dto::RoleProfile& role) {
  db_.upsert("roles",
             {{"id", role.id}, {"name", role.name}, {"builtin", role.builtin ? 1 : 0}, {"profile", json(role).dump()}});
}

void RoleRepo::remove(const std::string& id) {
  db_.transaction([&](Database& d) {
    for (const auto& r : d.query("SELECT user_id FROM user_roles WHERE role_id=?", {id}))
      d.remove("user_roles", {{"user_id", r["user_id"]}, {"role_id", id}});
    d.remove("roles", {{"id", id}});
  });
}

// ---- LayoutRepo ----

std::optional<LayoutRepo::Layout> LayoutRepo::get(const std::string& user_id) {
  auto rows = db_.query("SELECT version, json FROM layouts WHERE user_id=?", {user_id});
  if (rows.empty()) return std::nullopt;
  Layout l;
  l.version = rows[0]["version"].is_null() ? 0 : rows[0]["version"].get<int64_t>();
  l.json = parseCol(rows[0]["json"]);
  if (!l.json.is_object()) l.json = json::object();
  l.json["version"] = l.version;
  return l;
}

std::optional<LayoutRepo::Layout> LayoutRepo::put(const std::string& user_id, const json& layout,
                                                  std::optional<int64_t> expected) {
  std::optional<Layout> out;
  // 판 비교와 쓰기 사이에 다른 요청이 끼지 않도록 한 트랜잭션(같은 잠금)에서 한다.
  db_.transaction([&](Database& d) {
    auto cur = get(user_id);
    int64_t version = cur ? cur->version : 0;
    if (expected && *expected != version) return;
    Layout l{version + 1, layout};
    l.json["version"] = l.version;
    d.upsert("layouts",
             {{"user_id", user_id}, {"version", l.version}, {"json", l.json.dump()}, {"updated_us", nvr::nowUs()}});
    out = std::move(l);
  });
  return out;
}

std::optional<json> SettingsRepo::get(const std::string& key) {
  auto rows = db_.query("SELECT value FROM settings WHERE key=?", {key});
  if (rows.empty()) return std::nullopt;
  auto v = parseCol(rows[0]["value"]);
  if (v.is_null()) return std::nullopt;
  return v;
}

void SettingsRepo::put(const std::string& key, const json& value) {
  db_.upsert("settings", {{"key", key}, {"value", value.dump()}});
}

}  // namespace nvr::server::db
