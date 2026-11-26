#pragma once
// nvr-server [--config f] --reseal-config(PRD R21.8): 지금의 보호 테이블 · nvr-server.json 으로 설정 MAC 기록을 새로 쓴다.
// 서버와 같은 키 저장소(key_store 의 KWK 공급자)로 연 nvr.db · KeyStore 를 받고, OS 관리자 권한(Windows: 토큰 상승 · Linux: euid 0)과 로컬 콘솔(Windows:
// SM_REMOTESESSION 아님 · Linux: SSH_CONNECTION · SSH_TTY 없음)을 확인한다. 성공 · 거부 모두 감사 config.reseal 로 남긴다.
// 시험용 우회는 개발 판에서만 환경 변수 NVR_TEST_ASSUME_LOCAL_ADMIN=1 — 설치판 바이너리는 무시한다.
#include <cstdint>
#include <string>

#include "app/config.h"

namespace nvr::store {
class KeyStore;
}
namespace nvr::server::db {
class Database;
}
namespace nvr::server::auth {
class AuditLog;
}

namespace nvr::server::integrity {

// 로컬 관리 CLI(--reseal-config · --set-profile)가 함께 쓰는 확인.
struct LocalAdmin {
  bool ok = false;
  std::string how;  // ok 면 확인 방법(elevated · root · test_assume), 아니면 거부 사유(not_admin · remote_session · not_console)
};
// 시험용 우회(개발 판의 NVR_TEST_ASSUME_LOCAL_ADMIN)를 보고 osLocalAdmin 을 부른다.
LocalAdmin checkLocalAdmin();
// OS 관리자가 서버의 로컬 콘솔에서 돌리는가 — Windows 는 승격된 Administrators 토큰 + 활성 콘솔 세션(PRD R1.5), Linux 는 root + SSH
// 세션 아님. keys 명령(app::localAdminConsole)도 이것을 쓴다.
LocalAdmin osLocalAdmin();
// 설치 관리자가 부르는 제거 · 재설치 감사(--audit-event)만 쓴다: 무인 배포(세션 0)에서도 기록이 남게 활성 콘솔 세션은 보지 않는다.
LocalAdmin checkInstallerAdmin();

// Windows 로컬 콘솔 판정(값만 보는 함수 — 시험이 부른다). admin 은 승격된 Administrators 토큰인가, session 은 이 프로세스의 세션,
// console 은 활성 콘솔 세션(없으면 0xFFFFFFFF), remote_desktop 은 SM_REMOTESESSION.
LocalAdmin judgeConsole(bool admin, uint32_t session, uint32_t console, bool remote_desktop);

// nvr::log::init · kc_init 이 끝난 뒤, 1판 감사 키 이전(app::migrateAuditKeyFile)을 마친 keys 로 부른다.
// 성공 0 · 거부 또는 실패 1.
// audit 는 서버와 같은 audit.db 의 감사 로그(main 이 app::openCommandAudit 로 연다 — U-015 ⓐ2).
int runResealConfig(const app::Config& cfg, db::Database& db, nvr::store::KeyStore& keys, auth::AuditLog& audit);

}  // namespace nvr::server::integrity
