#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <vector>

#include "api/admin_helpers.h"
#include "api/core_routes.h"
#include "api/sse_hub.h"
#include "nvrcore/time.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

// 모듈은 상태가 바뀐 시각 · 자가시험 시각을 남기지 않는다 — 이 프로세스에서 본 값으로 since_us · selftest.at_us 를 채운다.
struct CryptoTrack {
  std::mutex mu;
  kc_state state = KC_STATE_POWER_OFF;
  int64_t since_us = 0;
  std::optional<int64_t> selftest_at_us;

  // 지금 상태를 보고 바뀌었으면 시각을 새로 센다. 지금 상태를 돌려준다.
  kc_state observe() {
    std::lock_guard lk(mu);
    const kc_state s = kc_get_state();
    if (s != state) {
      state = s;
      since_us = nvr::nowUs();
    }
    return s;
  }
  void selftestRan() {
    std::lock_guard lk(mu);
    selftest_at_us = nvr::nowUs();
  }
};

// R1.2 의 자가시험 항목(무결성 시험이 마지막). ok 는 통과 true · 실패 false · 아직 안 함 null.
json selftestItems(bool* all_ok) {
  std::vector<kc_selftest_item> items(kc_selftest_report(nullptr, 0));
  kc_selftest_report(items.data(), items.size());
  json tests = json::array();
  *all_ok = !items.empty();
  for (const auto& i : items) {
    tests.push_back({{"name", i.name}, {"ok", i.result < 0 ? json(nullptr) : json(i.result == 1)}});
    if (i.result != 1) *all_ok = false;
  }
  return tests;
}

// kc_module_info = "kcrypto <버전> <빌드 식별자> approved-only <strict|dev>"
json moduleOf(const std::string& info) {
  std::istringstream in(info);
  std::string name, version, build_id;
  in >> name >> version >> build_id;
  return {{"name", name}, {"version", version}, {"build_id", build_id}};
}

void publishCrypto(const RouteContext& d, kc_state s) {
  if (!d.sse) return;
  json data{{"state", kcStateText(s)}};
  if (s != KC_STATE_APPROVED) data["last_error"] = kc_last_error();
  d.sse->publish("crypto", data);
}

}  // namespace

// 암호 모듈 상태 · 수동 재시험 · 재초기화(PRD R12.5 · R1.2).
void registerCryptoRoutes(ApiServer& api, RouteContext& d) {
  auto track = std::make_shared<CryptoTrack>();
  track->state = kc_get_state();
  track->since_us = nvr::nowUs();
  bool ok = false;
  for (const auto& t : selftestItems(&ok))
    if (!t["ok"].is_null()) track->selftest_at_us = track->since_us;  // 시동의 kc_init 결과

  api.route("GET", "/api/v1/system/crypto", "system.config", [track](const Request&, Response& res,
                                                                    const auth::Principal&) {
    const kc_state s = track->observe();
    bool ok = false;
    json tests = selftestItems(&ok);
    std::lock_guard lk(track->mu);
    const std::string info = kc_module_info();
    sendJson(res, 200,
             {{"state", kcStateText(s)},
              {"module", moduleOf(info)},
              {"module_info", info},
              {"since_us", track->since_us},
              {"last_error", kc_last_error()},
              {"selftest",
               {{"at_us", track->selftest_at_us ? json(*track->selftest_at_us) : json(nullptr)},
                {"ok", ok},
                {"tests", std::move(tests)}}}});
  });

  // {password} → {ok, tests}. APPROVED 가 아니면 409 conflict(재초기화를 쓴다). 실패하면 모듈이 ERROR 로 간다.
  api.route("POST", "/api/v1/system/crypto/selftest", "system.config",
            [&d, track](const Request& req, Response& res, const auth::Principal& p) {
              if (!reauthenticate(d, req, res, p, body(req).value("password", ""), "crypto.selftest", "kcrypto"))
                return;
              const kc_state before = track->observe();
              if (before != KC_STATE_APPROVED)
                return sendError(res, 409, "conflict", "암호 모듈이 승인 상태가 아니다 — 재초기화를 쓴다",
                                 {{"current", kcStateText(before)}});
              const kc_rc rc = kc_selftest();
              track->selftestRan();
              const kc_state after = track->observe();
              bool ok = false;
              json tests = selftestItems(&ok);
              ok = ok && rc == KC_OK;
              auditAdmin(d, req, p, "crypto.selftest", "kcrypto", ok ? "ok" : "failed", ok ? "" : kc_last_error(),
                         {{"before", kcStateText(before)}, {"after", kcStateText(after)}});
              if (after != before) publishCrypto(d, after);
              sendJson(res, 200, {{"ok", ok}, {"tests", std::move(tests)}});
            });

  // {password, reason} → {state, recording_resumed}. 이미 APPROVED 면 409 conflict. kc_init 을 다시 돌린다(자가시험 포함).
  // KEK 컨텍스트 · 녹화기는 그대로 살아 있어 APPROVED 로 돌아오면 녹화기가 다음 IDR 부터 새 파일을 연다(R1.2).
  // 다시 실패하면 503 crypto_error{state}.
  api.route("POST", "/api/v1/system/crypto/reinit", "system.config",
            [&d, track](const Request& req, Response& res, const auth::Principal& p) {
              const json b = body(req);
              const std::string reason = b.value("reason", "");
              if (reason.empty()) return sendError(res, 400, "bad_request", "reason 이 필요하다", {{"field", "reason"}});
              if (!reauthenticate(d, req, res, p, b.value("password", ""), "crypto.reinit", "kcrypto")) return;
              const kc_state before = track->observe();
              if (before == KC_STATE_APPROVED)
                return sendError(res, 409, "conflict", "암호 모듈이 이미 승인 상태다", {{"current", kcStateText(before)}});
              const kc_rc rc = kc_init();
              track->selftestRan();
              const kc_state after = track->observe();
              const bool ok = rc == KC_OK && after == KC_STATE_APPROVED;
              const bool resumed = ok && d.recorder != nullptr;
              auditAdmin(d, req, p, "crypto.reinit", "kcrypto", ok ? "ok" : "failed", reason,
                         {{"before", kcStateText(before)},
                          {"after", kcStateText(after)},
                          {"recording_resumed", resumed},
                          {"error", ok ? "" : kc_last_error()}});
              publishCrypto(d, after);
              if (!ok) return sendError(res, 503, "crypto_error", "재초기화가 실패했다", {{"state", kcStateText(after)}});
              sendJson(res, 200, {{"state", kcStateText(after)}, {"recording_resumed", resumed}});
            });
}

}  // namespace nvr::server::api
