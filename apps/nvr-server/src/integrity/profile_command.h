#pragma once
// nvr-server [--config f] --set-profile standard|certified(PRD R21.8): nvr-server.json 의 product.profile 만 바꿔 다시 쓰고
// (다른 키 · 순서는 그대로) 설정 MAC 을 다시 봉인한다. --reseal-config 와 같은 확인(KEK · OS 관리자 · 로컬 콘솔, 개발 판만
// NVR_TEST_ASSUME_LOCAL_ADMIN=1 우회)을 거치고, 성공 · 거부 모두 감사 config.profile 로 남긴다.
#include <string>

#include <nvrintegrity/integrity_service.h>

#include "app/config.h"
#include "integrity/reseal_command.h"

namespace nvr::server::integrity {

// runResealConfig 와 같이 연 db · keys · audit 로 부른다. 성공 0 · 거부 또는 실패 1.
int runSetProfile(const app::Config& cfg, db::Database& db, nvr::store::KeyStore& keys, auth::AuditLog& audit,
                  nvr::integrity::Profile profile);

}  // namespace nvr::server::integrity
