#pragma once
// nvr-server [--config f] --reseal-config(PRD R21.8): 지금의 보호 테이블 · nvr-server.json 으로 설정 MAC 기록을 새로 쓴다.
// 서버와 같은 키 저장소(key_store 의 KWK 공급자)로 연 nvr.db · KeyStore 를 받고, OS 관리자 권한(Windows: 토큰 상승 · Linux: euid 0)과 로컬 콘솔(Windows:
// SM_REMOTESESSION 아님 · Linux: SSH_CONNECTION · SSH_TTY 없음)을 확인한다. 성공 · 거부 모두 감사 config.reseal 로 남긴다.
// 시험용 우회는 개발 판에서만 환경 변수 NVR_TEST_ASSUME_LOCAL_ADMIN=1 — 설치판 바이너리는 무시한다.
#include <string>

#include "app/config.h"

namespace nvr::store {
class KeyStore;
}
namespace nvr::server::db {
class Database;
}

namespace nvr::server::integrity {

// 로컬 관리 CLI(--reseal-config · --set-profile)가 함께 쓰는 확인.
struct LocalAdmin {
  bool ok = false;
  std::string how;  // ok 면 확인 방법(elevated · root · test_assume), 아니면 거부 사유(not_admin · remote_session)
};
LocalAdmin checkLocalAdmin();

// nvr::log::init · kc_init 이 끝난 뒤, 1판 감사 키 이전(app::migrateAuditKeyFile)을 마친 keys 로 부른다.
// 성공 0 · 거부 또는 실패 1.
int runResealConfig(const app::Config& cfg, db::Database& db, nvr::store::KeyStore& keys);

}  // namespace nvr::server::integrity
