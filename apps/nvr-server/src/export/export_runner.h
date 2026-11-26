#pragma once
// 내보내기 작업(PRD R16 · R8.9) — exports 표(0510_exports.sql)의 요청 검사 · 계획 · 상태 기계.
// 상태: queued → preparing → ready · partial · failed · cancelled · expired(PRD R16). 필드 이름은 state 하나다(status 아님).
// 이 판은 검사 · 계획 · 작업 만들기 · 조회(E3-5a)까지 — 목록 · 취소 · 정리 · 재시작 처리는 E3-5b.
// 실행(서버 안 복호화 → 격리 하위 프로세스 nvr-export --mux-stdio)은 E3-6 — 그 전에는 작업이 queued 에 머문다.
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "auth/audit_log.h"
#include "auth/auth_service.h"
#include "auth/permissions.h"
#include "db/database.h"

namespace nvr::store {
class RecIndex;
}  // namespace nvr::store

namespace nvr::server::exports {

using Range = std::pair<int64_t, int64_t>;

// 라우트가 그대로 오류 응답으로 바꾼다(code 는 오류 코드 표의 값, details 는 그 코드의 필드).
struct ExportError : std::runtime_error {
  ExportError(int status, std::string code, const std::string& message, nlohmann::json details = nullptr)
      : std::runtime_error(message), status(status), code(std::move(code)), details(std::move(details)) {}
  int status;
  std::string code;
  nlohmann::json details;
};

// split 상한(R16 — 요청이 정하는 값이라 서버가 하한 · 부분 수를 막는다. 없으면 max_bytes=1 이 부분 수억 개를 만든다).
inline constexpr uint64_t kMinSplitBytes = uint64_t{1} << 20;  // max_bytes 는 0(크기로 안 자름) 또는 1 MiB 이상
inline constexpr int64_t kMaxParts = 2000;                     // 한 작업의 파일 수 상한(모든 카메라 합)

struct ExportOptions {
  std::filesystem::path data_dir;  // 작업 폴더는 <data_dir>/exports/<id>/
  bool certified = false;          // product.profile=certified — 평문 MP4 반출 거부(400 format_not_allowed)
  int tz_offset_min = 0;           // 파일 이름의 서버 표준시 − UTC(분)
  int per_user = 2, total = 4;     // 동시에 도는(queued · preparing) 작업 수 상한 → 429
  int64_t max_span_us = int64_t{7} * 24 * 3600 * 1'000'000;  // 한 작업 최대 7일
  int64_t keep_us = int64_t{24} * 3600 * 1'000'000;          // ready · partial 을 받을 수 있는 시간
  std::function<int64_t()> now_us;                           // 시험용 가짜 시계. 없으면 nvr::nowUs
  // 이 노드에 없고 다른 노드가 가진 녹화 구간(R16 노드를 넘는 구간) → excluded.why=other_node. 비면 없음.
  std::function<std::vector<Range>(const std::string& camera_id, int64_t from_us, int64_t to_us)> other_node;
};

class ExportRunner {
 public:
  // audit 은 nullptr 이면 로그로만(감사를 쓰는 취소 · 정리는 E3-5b).
  ExportRunner(db::Database& db, nvr::store::RecIndex& index, auth::PermissionEvaluator& perms, auth::AuditLog* audit,
               ExportOptions opts);

  // POST /exports/estimate → {cameras:[{camera, recorded_us, gaps, forbidden, other_node, bytes, files}]}
  nlohmann::json estimate(const auth::Principal& p, const nlohmann::json& body);
  // POST /exports → 작업 id(queued). 검사(400 · 403 · 429)에 걸리면 ExportError.
  std::string create(const auth::Principal& p, const nlohmann::json& body);
  // GET /exports/{id} 의 본문. 없거나 남의 작업이면 nullopt.
  std::optional<nlohmann::json> get(const auth::Principal& p, const std::string& id);

 private:
  struct Plan;
  int64_t now() const;
  Plan plan(const auth::Principal& p, const nlohmann::json& body, bool for_create);

  db::Database& db_;
  nvr::store::RecIndex& index_;
  auth::PermissionEvaluator& perms_;
  auth::AuditLog* audit_;
  ExportOptions opts_;
  std::mutex mu_;  // create 의 동시 작업 수 검사와 행 넣기를 한 번에
};

}  // namespace nvr::server::exports
