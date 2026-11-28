#pragma once
// SSE config_changed · storage 판정(PRD R12.4). 서버(app/server.cpp)가 Database::subscribe · 주기 작업에서 불러 SseHub 로 낸다.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "api/sse_hub.h"
#include "db/database.h"
#include "nvrstore/recindex.h"

namespace nvr::server::api {

struct SseEventOut {
  nlohmann::json data;
  SseScope scope;
};

// 설정 표(Database::configTables)의 행이 바뀌었다 → config_changed{table, id}(id 는 한 열 PK 면 그 값, 여러 열이면 PK 객체).
// 범위: cameras · group_members 는 그 카메라 권한, users · roles · user_roles 는 user.manage · system.config, layouts 는 그 사용자,
// 그 밖은 로그인한 연결 모두. 설정 표가 아니면 nullopt.
std::optional<SseEventOut> configChangedEvent(const db::Change& ch);

// storage{volume, role, state, free_pct}: 볼륨 행의 state · role 이 바뀌거나 free_pct(남은 공간 정수 %)가 바뀌면. 처음 본 행은
// 기준으로만 삼고, 그 뒤 새로 생긴 볼륨은 낸다. free_pct 를 모르면 null.
class StorageNotifier {
 public:
  using FreePct = std::function<std::optional<int>(const std::filesystem::path& volume)>;
  explicit StorageNotifier(FreePct free_pct = diskFreePct);
  std::vector<nlohmann::json> poll(const std::vector<nvr::store::VolumeRow>& rows);
  // fs::space 로 잰 남은 공간 %(경로 utf8 · 못 읽으면 nullopt)
  static std::optional<int> diskFreePct(const std::filesystem::path& volume);

 private:
  FreePct free_pct_;
  bool primed_ = false;
  std::map<int64_t, nlohmann::json> last_;
};

}  // namespace nvr::server::api
