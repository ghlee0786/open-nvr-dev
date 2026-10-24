#pragma once
// nvr.db 저장소(계약 5). 모든 쓰기는 Database::upsert/remove 를 거쳐 oplog 에 남는다.
// DTO 의 문자열 "" 은 DB NULL 로, JSON 필드(onvif_profiles · services · capabilities · media_profiles · recording ·
// rtsp_cache · roles.profile · layouts.json)는 JSON 문자열 열로 바꾼다.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "db/database.h"
#include "nvrcore/dto.h"

namespace nvr::server::db {

class CameraRepo {
 public:
  explicit CameraRepo(Database& db) : db_(db) {}
  std::vector<dto::Camera> list();
  std::optional<dto::Camera> get(const std::string& id);
  // password_enc 가 nullopt 면 저장된 값을 그대로 둔다. effective_perms · groups · password 는 저장하지 않는다.
  void put(const dto::Camera& cam, std::optional<std::vector<uint8_t>> password_enc);
  // 그룹 소속(group_members)도 함께 지운다.
  void remove(const std::string& id);
  std::optional<std::vector<uint8_t>> passwordEnc(const std::string& id);
  // 준 열만 고친다(JSON 열은 객체 · 배열을 그대로 줘도 된다). updated_us 는 지금으로 바꾼다.
  void updateFields(const std::string& id, const nlohmann::json& cols);

 private:
  Database& db_;
};

class RegionRepo {
 public:
  explicit RegionRepo(Database& db) : db_(db) {}
  std::vector<dto::Region> list();
  std::optional<dto::Region> get(const std::string& id);
  void put(const dto::Region& r);
  void remove(const std::string& id);
  // 자기 포함 하위 전체
  std::vector<std::string> descendants(const std::string& id);

 private:
  Database& db_;
};

class GroupRepo {
 public:
  explicit GroupRepo(Database& db) : db_(db) {}
  std::vector<dto::Group> list();
  std::optional<dto::Group> get(const std::string& id);
  // 그룹 행만 쓴다 — 구성원은 setMembers 로 바꾼다.
  void put(const dto::Group& g);
  void remove(const std::string& id);
  // 준 순서가 sort 가 된다.
  void setMembers(const std::string& group_id, const std::vector<std::string>& camera_ids);
  std::vector<std::string> groupsOf(const std::string& camera_id);

 private:
  Database& db_;
};

class UserRepo {
 public:
  explicit UserRepo(Database& db) : db_(db) {}
  std::vector<dto::User> list();
  std::optional<dto::User> get(const std::string& id);
  std::optional<dto::User> findByUsername(const std::string& username);
  bool empty();
  // 저장 형식 "pbkdf2-sha256$…". 없으면 "".
  std::string passwordHash(const std::string& id);
  // password_hash 가 nullopt 면 저장된 해시를 그대로 둔다. roles 로 user_roles 를 맞춘다.
  void put(const dto::User& user, std::optional<std::string> password_hash);
  void setPassword(const std::string& id, const std::string& password_hash, bool must_change);
  // user_roles 도 함께 지운다.
  void remove(const std::string& id);

 private:
  Database& db_;
};

class RoleRepo {
 public:
  explicit RoleRepo(Database& db) : db_(db) {}
  std::vector<dto::RoleProfile> list();
  std::optional<dto::RoleProfile> get(const std::string& id);
  void put(const dto::RoleProfile& role);
  // user_roles 의 연결도 함께 지운다.
  void remove(const std::string& id);

 private:
  Database& db_;
};

class LayoutRepo {
 public:
  struct Layout {
    int64_t version = 0;
    nlohmann::json json;  // "version" 키도 담는다
  };
  explicit LayoutRepo(Database& db) : db_(db) {}
  std::optional<Layout> get(const std::string& user_id);
  // expected 가 있고 저장된 판(없으면 0)과 다르면 쓰지 않고 nullopt. 쓰면 판을 하나 올려 돌려준다.
  std::optional<Layout> put(const std::string& user_id, const nlohmann::json& layout,
                            std::optional<int64_t> expected);

 private:
  Database& db_;
};

// settings(복제 대상) — 값은 JSON 문자열 열이다.
class SettingsRepo {
 public:
  explicit SettingsRepo(Database& db) : db_(db) {}
  // 없거나 JSON 이 아니면 nullopt
  std::optional<nlohmann::json> get(const std::string& key);
  void put(const std::string& key, const nlohmann::json& value);

 private:
  Database& db_;
};

}  // namespace nvr::server::db
