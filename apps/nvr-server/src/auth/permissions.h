#pragma once
// 권한 평가(PRD R8.3).
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "auth/auth_service.h"
#include "db/database.h"

namespace nvr::server::auth {

// PRD R8.3 — 실효 권한 = (맞는 규칙 allow 의 OR) AND NOT (맞는 규칙 deny 의 OR). region 규칙은 하위 지역 전체에 적용된다.
class PermissionEvaluator {
 public:
  explicit PermissionEvaluator(db::Database& db) : db_(db) {}
  // 없는 카메라는 0
  uint32_t cameraPerms(const Principal& p, const std::string& camera_id);
  bool hasGlobal(const Principal& p, std::string_view perm);
  bool canPlayback(const Principal& p, const std::string& camera_id, int64_t ts_us, int64_t now_us);
  // PLAYBACK 을 허용한 프로파일 가운데 하나라도 제한 0 이면 INT64_MIN(무제한), 아니면 가장 긴 제한.
  // 재생 권한이 아예 없으면 INT64_MAX.
  int64_t playbackFloorUs(const Principal& p, const std::string& camera_id, int64_t now_us);
  // 이벤트 미디어(스냅샷 · 알람 반복 재생)의 하한(R8.9): PLAYBACK 이 있으면 재생 하한, 없으면 EVENT 를 허용한 프로파일의
  // event_media_hours(하나라도 0 이면 무제한, 아니면 가장 긴 값). EVENT 도 없으면 INT64_MAX.
  int64_t eventMediaFloorUs(const Principal& p, const std::string& camera_id, int64_t now_us);
  // 카메라에 맞는 규칙(GET /users/{id}/effective 의 "적용된 규칙") — 프로파일 차례. 없는 카메라는 빈 목록.
  struct AppliedRule {
    std::string role;  // 프로파일 id
    nvr::dto::CameraRule rule;
  };
  std::vector<AppliedRule> matchingRules(const Principal& p, const std::string& camera_id);

 private:
  struct Scope {
    bool exists = false;
    std::vector<std::string> regions;  // 카메라 지역과 그 조상
    std::vector<std::string> groups;
  };
  Scope scopeOf(const std::string& camera_id);

  db::Database& db_;
};

}  // namespace nvr::server::auth
