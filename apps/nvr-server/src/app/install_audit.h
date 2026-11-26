#pragma once
// 설치 관리자의 제거 · 재설치 감사(인증 기준 V4 · TTA "응용프로그램 삭제/재설치", PRD R22.12):
//   nvr-server [--config <파일>] --audit-event system.uninstall|system.reinstall [--reason <글>]
// 설치 관리자가 제거(서비스 해제 뒤 · 데이터 삭제 전) · 재설치(서비스 등록 뒤) 때 부른다. 서버와 같은 감사 표 · 체인에
// 남긴다(integrity/reseal_command.cpp 와 같은 방식). 로컬 관리자 콘솔이 아니면 거부 행을 남기고 1.
#include <optional>
#include <string>
#include <vector>

#include "app/config.h"

namespace nvr::store {
class KeyStore;
}
namespace nvr::server::db {
class Database;
}

namespace nvr::server::app {

struct InstallAuditArgs {
  std::string action;  // system.uninstall · system.reinstall
  std::string reason;
};

// 인자 검사 — 틀리면 nullopt(사용법 오류, 종료 코드 2). 키를 열기 전에 부른다.
std::optional<InstallAuditArgs> parseInstallAuditArgs(const std::vector<std::string>& args);

// nvr::log::init · kc_init 이 끝난 뒤, 1판 감사 키 이전을 마친 keys 로 부른다. 성공 0 · 거부 또는 실패 1.
int runInstallAudit(const Config& cfg, db::Database& db, nvr::store::KeyStore& keys, const InstallAuditArgs& args);

}  // namespace nvr::server::app
