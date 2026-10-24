#pragma once
// 직무 분리 · 부여 상한(PRD R8.1 · R8.4). 판정만 하고 DB 는 읽지 않는다 — 호출자가 프로파일을 모아 넘긴다.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "auth/auth_service.h"
#include "nvrcore/dto.h"

namespace nvr::server::auth {

inline constexpr const char* kSysadminRole = "role-sysadmin";
inline constexpr const char* kAuditorRole = "role-auditor";

// 관리 권한(전역 권한 표의 "관리 권한" 열이 예인 것). 하나라도 가진 세션이 관리 세션이다.
bool isMgmtPerm(std::string_view perm);
bool hasMgmtPerm(const std::vector<std::string>& global);
// 관리 권한이 audit.view 하나뿐이다(감사자 — readonly 관리 단말도 인정한다).
bool auditOnly(const std::vector<std::string>& global);

std::vector<std::string> globalUnion(const std::vector<nvr::dto::RoleProfile>& profiles);
// scope:all 규칙으로 가진 카메라 비트(allow 의 OR 에서 deny 의 OR 을 뺀다)
uint32_t allScopeBits(const std::vector<nvr::dto::RoleProfile>& profiles);

// 감사 단독 규칙 위반 — 프로파일 합집합에 audit.view 가 있는데 다른 전역 권한이나 카메라 allow 비트도 있다.
bool sodConflict(const std::vector<nvr::dto::RoleProfile>& profiles);

// 부여 상한 — target 의 global 이 행위자 global 의 부분집합이고, camera_rules 의 allow 비트가 행위자가 scope:all 로
// 가진 비트의 부분집합이다.
bool canGrant(const Principal& actor, const nvr::dto::RoleProfile& target);

// 사용자에게 roles 를 할당해도 되는가. 새로 더하는 프로파일마다 canGrant 를 보되, 유일한 예외로 user.manage 를 가진
// 행위자는 기본 감사자 프로파일을 다른 프로파일이 없는 계정(할당 뒤 roles 가 감사자 하나)에 줄 수 있다.
// before 는 지금 할당(새 계정이면 빈 목록), after 는 바꾼 뒤 할당의 프로파일이다.
bool canAssign(const Principal& actor, const std::vector<std::string>& before,
               const std::vector<nvr::dto::RoleProfile>& after);

}  // namespace nvr::server::auth
