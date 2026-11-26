#include "api/core_routes.h"

#include <kcrypto/kcrypto.h>

#include <algorithm>
#include <string>

#include "nvrcore/encoding.h"
#include "nvrcore/time.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

int64_t num(const Request& req, const char* key, int64_t def) {
  return req.has_param(key) ? std::stoll(req.get_param_value(key)) : def;
}

// 정렬 · 조건 결합 값이 틀리면 error 에 사유를 둔다(400).
auth::AuditQuery queryOf(const Request& req, int64_t def_limit, int64_t max_limit, std::string* error) {
  auth::AuditQuery q;
  q.from_us = num(req, "from", 0);
  q.to_us = num(req, "to", 0);
  q.user = req.get_param_value("user");
  q.action = req.get_param_value("action");
  q.result = req.get_param_value("result");
  q.category = req.get_param_value("category");
  q.target = req.get_param_value("target");
  q.q = req.get_param_value("q");
  if (req.has_param("sort")) q.sort = req.get_param_value("sort");
  if (req.has_param("order")) q.order = req.get_param_value("order");
  const std::string match = req.has_param("match") ? req.get_param_value("match") : "all";
  q.match_any = match == "any";
  if (!auth::auditSortValid(q.sort))
    *error = "sort 는 ts · seq · user · action · result · category 가운데 하나다";
  else if (q.order != "asc" && q.order != "desc")
    *error = "order 는 asc · desc 가운데 하나다";
  else if (match != "all" && match != "any")
    *error = "match 는 all · any 가운데 하나다";
  q.limit = static_cast<int>(std::clamp<int64_t>(num(req, "limit", def_limit), 1, max_limit));
  return q;
}

// audit.view · audit.export 의 대상 — 준 조회 조건만.
std::string conditions(const auth::AuditQuery& q) {
  json j = json::object();
  if (q.from_us) j["from"] = q.from_us;
  if (q.to_us) j["to"] = q.to_us;
  for (const auto& [k, v] : {std::pair<const char*, const std::string*>{"user", &q.user},
                             {"action", &q.action},
                             {"result", &q.result},
                             {"category", &q.category},
                             {"target", &q.target},
                             {"q", &q.q}})
    if (!v->empty()) j[k] = *v;
  if (q.sort != "ts") j["sort"] = q.sort;
  if (q.order != "desc") j["order"] = q.order;
  if (q.match_any) j["match"] = "any";
  return j.dump();
}

void record(const RouteContext& d, const auth::Principal& p, const Request& req, auth::AuditEvent e) {
  e.user_id = p.user_id;
  e.username = p.username;
  e.ip = req.remote_addr;
  d.audit->write(e);
}

}  // namespace

void registerAuditRoutes(ApiServer& api, RouteContext& d) {
  // 거부(403 · 423) 기록과 audit_full 거절은 ApiServer 가 모든 라우트 앞뒤에서 한다.
  api.setAudit(d.audit);

  // 조회 · 내보내기 · 검증 자체도 감사에 남긴다.
  api.route("GET", "/api/v1/audit", "audit.view", [&d](const Request& req, Response& res, const auth::Principal& p) {
    std::string bad;
    const auto q = queryOf(req, 1000, 10000, &bad);
    if (!bad.empty()) return sendError(res, 400, "bad_request", bad);
    auto rows = d.audit->list(q);
    auth::AuditEvent e;
    e.action = "audit.view";
    e.target = conditions(q);
    e.detail = {{"rows", rows.size()}};
    record(d, p, req, std::move(e));
    sendJson(res, 200, rows);
  });

  // CSV(오래된 것부터) + 그때의 최신 체크포인트(X-NVR-Audit-Checkpoint, JSON). 파일 해시는 X-Content-SHA256.
  api.route("GET", "/api/v1/audit/export", "audit.view",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              std::string bad;
              const auto q = queryOf(req, 100000, 1000000, &bad);
              if (!bad.empty()) return sendError(res, 400, "bad_request", bad);
              int64_t rows = 0;
              const std::string csv = d.audit->exportCsv(q, &rows);
              uint8_t digest[32];
              if (auth::cryptoCheck("hash", kc_sha256(reinterpret_cast<const uint8_t*>(csv.data()), csv.size(), digest)) !=
                  KC_OK)
                return sendError(res, 503, "crypto_error", std::string("kc_sha256 실패: ") + kc_last_error());
              const std::string sha = nvr::hexEncode(digest);
              const auto cp = d.audit->latestCheckpoint();
              auth::AuditEvent e;
              e.action = "audit.export";
              e.target = conditions(q);
              e.detail = {{"rows", rows}, {"sha256", sha}};
              record(d, p, req, std::move(e));
              res.status = 200;
              res.set_header("Content-Disposition", "attachment; filename=\"audit-" + std::to_string(nvr::nowUs()) +
                                                        ".csv\"");
              res.set_header("X-Content-SHA256", sha);
              if (cp) res.set_header("X-NVR-Audit-Checkpoint", json(*cp).dump());
              res.set_content(csv, "text/csv; charset=utf-8");
            });

  api.route("POST", "/api/v1/audit/verify", "audit.view",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              const auto in = body(req);
              const int64_t from = in.value("from_seq", int64_t{0}), to = in.value("to_seq", int64_t{0});
              auto out = d.audit->verify(from, to);
              const bool anchor_ok = out["anchor"].is_null() || out["anchor"]["ok"].get<bool>();
              auth::AuditEvent e;
              e.action = "audit.verify";
              e.target = std::to_string(from) + "-" + (to ? std::to_string(to) : std::string());
              if (!out["ok"].get<bool>()) {
                e.result = "failed";
                e.reason = "first_bad_seq=" + std::to_string(out["first_bad_seq"].get<int64_t>());
              } else if (!anchor_ok) {
                e.result = "failed";
                e.reason = "anchor_mismatch";
              }
              e.detail = out;
              record(d, p, req, std::move(e));
              sendJson(res, 200, out);
            });

  api.route("GET", "/api/v1/audit/capacity", "audit.view",
            [&d](const Request&, Response& res, const auth::Principal&) {
              sendJson(res, 200, d.audit->capacity());
            });

  api.route("GET", "/api/v1/audit/inspections", "audit.view",
            [&d](const Request& req, Response& res, const auth::Principal&) {
              sendJson(res, 200, d.audit->inspections(static_cast<int>(std::clamp<int64_t>(num(req, "limit", 100), 1, 1000))));
            });

  api.route("POST", "/api/v1/audit/inspections", "audit.view",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              const auto in = body(req);
              const int64_t from = in.value("from_us", int64_t{0}), to = in.value("to_us", int64_t{0});
              if (from <= 0 || to < from || !in.contains("result"))
                return sendError(res, 400, "bad_request", "from_us · to_us · result 가 필요하다");
              auto row = d.audit->addInspection(p.username, from, to, in.value("scope", ""),
                                                in["result"].get<std::string>(), in.value("action", ""));
              auth::AuditEvent e;
              e.action = "audit.inspection";
              e.target = std::to_string(from) + "-" + std::to_string(to);
              e.reason = row["result"].get<std::string>();
              e.detail = {{"id", row["id"]}, {"scope", row["scope"]}, {"action", row["action"]}};
              record(d, p, req, std::move(e));
              sendJson(res, 201, row);
            });
}

}  // namespace nvr::server::api
