#pragma once
// nvr-server [--config f] admin netfilter off(V6 로컬 복구): 접속 목록 때문에 관리 단말이 들어오지 못할 때 로컬 콘솔에서
// netfilter.mode 를 off 로 바꾼다(목록 항목은 남긴다). --reseal-config 와 같은 OS 관리자 · 로컬 콘솔 확인
// (integrity::checkLocalAdmin)을 하고, 성공 · 거부 모두 감사 netfilter.change 로 남긴다. 설정 MAC 이 바꾸기 전에
// 맞았을 때만 다시 봉인한다(서버 밖에서 바뀐 설정을 함께 봉인해 덮지 않게). 서비스를 멈춘 채 부른다.
#include <string>
#include <vector>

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

namespace nvr::server::net {

// nvr::log::init · kc_init · 1판 감사 키 이전이 끝난 뒤에 부른다. args 는 "admin" 뒤의 인자("netfilter off").
// 성공 0 · 거부 또는 실패 1 · 인자가 틀리면 2. audit 는 서버와 같은 audit.db 의 감사 로그(main 이 app::openCommandAudit 로 연다).
int runAdminCommand(const app::Config& cfg, db::Database& db, nvr::store::KeyStore& keys, auth::AuditLog& audit,
                    const std::vector<std::string>& args);

}  // namespace nvr::server::net
