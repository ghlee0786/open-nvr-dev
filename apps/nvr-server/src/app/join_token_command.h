#pragma once
// nvr-server [--config f] cluster join-token(PRD R22.13 창 7 · R17.4 예외 · Q51 「가」) — 첫 노드 설치 끝에 설치판이 부른다.
// 이 노드의 클러스터 CA(<data>/tls/node — 없으면 만든다)로 일회용 · 1시간 조인 토큰을 만들어 표준 출력 한 줄로 낸다.
// 감사 cluster.join_token{url, ca_fp, exp_us} — 토큰 값(비밀)은 감사 · 로그에 넣지 않는다.
#include <ostream>

#include "app/config.h"
#include "auth/audit_log.h"
#include "db/database.h"
#include "nvrstore/keys.h"

namespace nvr::server::app {

int runJoinTokenCommand(const Config& cfg, db::Database& db, nvr::store::KeyStore& keys, auth::AuditLog& audit,
                        std::ostream& out);

}  // namespace nvr::server::app
