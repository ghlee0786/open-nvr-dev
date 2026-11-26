#pragma once
// nvr-server crypto reinit --reason "…"(PRD R1.2 · R22.9, 결정 I (가)): 암호 모듈이 ERROR 에 남아 REST 재초기화를 쓸 수 없을 때
// (토큰 해시 · 재인증이 같은 모듈을 쓴다) 서버 PC 의 로컬 콘솔에서 OS 관리자가 부른다. 이 명령은 모듈을 직접 부르지 않고
// nvr.db 로컬 값(kReinitRequestKey)에 요청을 남긴다 — 도는 서버의 CryptoRecovery 감시(1초 주기)가 ERROR 이면 그 자리에서
// kc_init() 을 부르고 결과(kReinitResultKey)와 감사 crypto.reinit{trigger:"console"} 을 남긴다. 거부(로컬 관리자 아님)는 여기서
// 감사에 남긴다(force_active_command 와 같다).
#include <chrono>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "app/config.h"

namespace nvr::server::db {
class Database;
}

namespace nvr::server::app {

// 값: {"reason", "requested_us", "os_user", "local_admin"}
inline constexpr const char* kReinitRequestKey = "crypto.reinit_request";
// 값: {"requested_us", "result": ok · failed · not_needed, "state", "done_us", "error"}
inline constexpr const char* kReinitResultKey = "crypto.reinit_result";

void writeReinitRequest(db::Database& db, const nlohmann::json& request);
// 남은 요청을 꺼내고 지운다(없으면 nullopt).
std::optional<nlohmann::json> takeReinitRequest(db::Database& db);
void writeReinitResult(db::Database& db, const nlohmann::json& result);

// nvr::log::init 이 끝난 뒤 부른다. 성공(APPROVED 로 돌아옴 · 이미 APPROVED) 0 · 거부 · 실패 1 · 사유 없음 2 ·
// wait 안에 서버의 결과가 없음 3(요청은 남아 서버가 뜨면 처리한다). 결과 JSON 을 표준 출력에 낸다.
int runCryptoReinitCommand(const Config& cfg, const std::string& reason,
                           std::chrono::milliseconds wait = std::chrono::seconds(10));

}  // namespace nvr::server::app
