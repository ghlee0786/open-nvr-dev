#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <exception>
#include <fstream>
#include <iterator>

#include "api/admin_helpers.h"
#include "api/core_routes.h"
#include "db/repos.h"
#include "nvrcore/encoding.h"
#include "nvrstore/keys.h"
#include "record/paths.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

constexpr int kMaxBackupRetentionDays = 35;  // PRD R1.5 키 백업 보관 기간 B 상한

// B 기본값 = 카메라 보존 기간 최댓값(상한 35일) — nvr-server keys backup 과 같다.
int backupRetentionDays(db::Database& db) {
  int days = 0;
  for (const auto& c : db::CameraRepo(db).list()) days = std::max(days, c.recording.retention_days);
  return std::clamp(days, 0, kMaxBackupRetentionDays);
}

std::string fileName(const std::filesystem::path& p) { return record::utf8Path(p.filename()); }

}  // namespace

// 키 상태 · KEK 교체 · 키 백업(PRD R1.5 · R12.5). 키 값은 응답에도 감사에도 넣지 않는다.
void registerKeyRoutes(ApiServer& api, RouteContext& d) {
  api.route("GET", "/api/v1/keys", "system.config", [&d](const Request&, Response& res, const auth::Principal&) {
    if (!d.keys) return sendError(res, 404, "not_found", "키 저장소가 없는 구성이다");
    const auto st = d.keys->status();
    json kek = json::array();
    for (const auto& k : st.keks)
      kek.push_back({{"id", k.id},
                     {"state", k.state},
                     {"created_us", k.created_us},
                     {"escrowed_us", k.escrowed_us ? json(*k.escrowed_us) : json(nullptr)}});
    json backups = json::array();
    for (const auto& b : d.keys->backups(backupRetentionDays(*d.db)))
      backups.push_back({{"name", fileName(b.path)}, {"created_us", b.created_us}, {"expires_us", b.expires_us}});
    sendJson(res, 200,
             {{"kwk_provider", st.kwk_provider},
              {"kek", kek},
              {"dek", {{"active", st.dek_active}, {"shredded", st.dek_shredded}}},
              {"backups", backups}});
  });

  // {password, reason} → {job, state, done_rows, total_rows}. R1.5 1~6단계 — 중단된 교체(retiring)가 있으면 이어 간다.
  // 새 KEK 의 에스크로는 로컬 콘솔에서만 내보내므로 처음 부르면 escrow_required 에서 멈춘다. 감사 crypto.kek_rotate 는
  // 시작 · 배치 진행 · 끝.
  api.route("PUT", "/api/v1/keys/kek", "system.config", [&d](const Request& req, Response& res,
                                                            const auth::Principal& p) {
    if (!d.keys) return sendError(res, 404, "not_found", "키 저장소가 없는 구성이다");
    const json b = body(req);
    const std::string reason = b.value("reason", "");
    if (reason.empty()) return sendError(res, 400, "bad_request", "reason 이 필요하다", {{"field", "reason"}});
    if (!reauthenticate(d, req, res, p, b.value("password", ""), "crypto.kek_rotate", "kek")) return;
    if (!cryptoApproved(res)) return;
    const std::string job = newId();
    auditAdmin(d, req, p, "crypto.kek_rotate", d.keys->kekId(), "ok", reason, {{"job", job}, {"step", "start"}});
    nvr::store::KekRotation r;
    try {
      r = d.keys->rotateKek([&](const nvr::store::KekRotation& s) {
        if (s.state == "rewrapping" && s.done_rows > 0)
          auditAdmin(d, req, p, "crypto.kek_rotate", s.kek_id, "ok", reason,
                     {{"job", job}, {"step", "batch"}, {"done_rows", s.done_rows}, {"total_rows", s.total_rows}});
      });
    } catch (const std::exception& e) {
      auditAdmin(d, req, p, "crypto.kek_rotate", d.keys->kekId(), "failed", reason,
                 {{"job", job}, {"step", "end"}, {"error", e.what()}});
      if (!cryptoApproved(res)) return;
      return sendError(res, 500, "internal", "KEK 교체가 실패했다");
    }
    auditAdmin(d, req, p, "crypto.kek_rotate", r.kek_id, "ok", reason,
               {{"job", job},
                {"step", "end"},
                {"state", r.state},
                {"old_kek_id", r.old_kek_id},
                {"done_rows", r.done_rows},
                {"total_rows", r.total_rows}});
    sendJson(res, 200,
             {{"job", job}, {"state", r.state}, {"done_rows", r.done_rows}, {"total_rows", r.total_rows}});
  });

  // {password} → {name, created_us, expires_us}. <keys>/backup 에 keys.db 온라인 백업(.nkb). 감사 crypto.key_backup.
  api.route("POST", "/api/v1/keys/backup", "system.config", [&d](const Request& req, Response& res,
                                                                const auth::Principal& p) {
    if (!d.keys) return sendError(res, 404, "not_found", "키 저장소가 없는 구성이다");
    if (!reauthenticate(d, req, res, p, body(req).value("password", ""), "crypto.key_backup", "keys.db")) return;
    if (!cryptoApproved(res)) return;
    nvr::store::KeyBackup kb;
    try {
      kb = d.keys->backup(backupRetentionDays(*d.db));
    } catch (const std::exception& e) {
      auditAdmin(d, req, p, "crypto.key_backup", "keys.db", "failed", "", {{"error", e.what()}});
      return sendError(res, 500, "internal", "키 백업이 실패했다");
    }
    const std::string name = fileName(kb.path);
    auditAdmin(d, req, p, "crypto.key_backup", name, "ok", "", {{"name", name}, {"expires_us", kb.expires_us}});
    // 백업 파일의 SHA-256(소문자 hex — 백업 마법사 2단계, U-054 K7). 못 읽으면 null.
    json sha256 = nullptr;
    {
      std::ifstream in(kb.path, std::ios::binary);
      const std::string body((std::istreambuf_iterator<char>(in)), {});
      uint8_t h[32];
      if (in.good() || in.eof())
        if (kc_sha256(reinterpret_cast<const uint8_t*>(body.data()), body.size(), h) == KC_OK) sha256 = nvr::hexEncode(h);
    }
    sendJson(res, 200, {{"name", name}, {"created_us", kb.created_us}, {"expires_us", kb.expires_us}, {"sha256", sha256}});
  });
}

}  // namespace nvr::server::api
