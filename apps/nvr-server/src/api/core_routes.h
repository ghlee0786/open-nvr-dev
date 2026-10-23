#pragma once
// 핵심 관리 라우트(계약 5, PRD R12): auth · me · me/layout · cameras · cameras/:id/recording · regions · groups · users ·
// roles · audit. 쓰기 라우트는 해당 전역 권한을 검사하고 감사 로그를 남긴다.
#include <functional>
#include <vector>

#include "api/api_server.h"
#include "auth/auth.h"
#include "common/common/interfaces.h"
#include "db/database.h"
#include "nvrcore/dto.h"

namespace nvr::server::api {

struct CoreDeps {
  db::Database& db;
  auth::AuthService& auth;
  auth::PermissionEvaluator& perms;
  auth::AuditLog& audit;
  nvr::server::ISecretBox* secrets;  // 카메라 비밀번호를 "nvr-cred|<id>" 로 감싼다
  // 비면(또는 빈 목록이면) 로그인 응답에 자기 하나만 넣는다.
  std::function<std::vector<nvr::dto::ClusterNode>()> cluster_nodes;
};

void registerCoreRoutes(ApiServer& api, const CoreDeps& deps);

}  // namespace nvr::server::api
