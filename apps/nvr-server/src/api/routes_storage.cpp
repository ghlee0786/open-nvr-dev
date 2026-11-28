#include <charconv>
#include <filesystem>
#include <optional>
#include <set>

#include "api/admin_helpers.h"
#include "api/core_routes.h"
#include "nvrstore/recindex.h"
#include "record/paths.h"
#include "record/recorder.h"
#include "record/storage_manager.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

namespace {

json volumeJson(const nvr::store::VolumeRow& v) {
  json j{{"id", v.id},
         {"path", v.path},
         {"role", v.role},
         {"max_use_pct", v.max_use_pct},
         {"reserve_gb", v.reserve_gb},
         {"state", v.state},
         {"state_us", v.state_us},
         {"total_bytes", nullptr},
         {"free_bytes", nullptr},
         {"free_pct", nullptr}};
  std::error_code ec;
  const auto sp = std::filesystem::space(record::fromUtf8(v.path), ec);
  if (!ec && sp.capacity > 0) {
    j["total_bytes"] = sp.capacity;
    j["free_bytes"] = sp.available;
    j["free_pct"] = static_cast<int>(sp.available * 100 / sp.capacity);
  }
  return j;
}

std::optional<nvr::store::VolumeRow> findVolume(nvr::store::RecIndex& index, int64_t id) {
  for (auto& v : index.volumes())
    if (v.id == id) return v;
  return std::nullopt;
}

json eventTargets(db::Database& db) {
  json items = json::array();
  for (auto& r : db.query("SELECT id, kind, config FROM event_targets ORDER BY id")) {
    json cfg = r["config"].is_string() ? json::parse(r["config"].get<std::string>(), nullptr, false) : json(nullptr);
    if (cfg.is_discarded()) cfg = nullptr;
    // state: 이 판은 이벤트 저장 대상으로 보내지 않는다(전송기 없음 — E3) — 「정상」 으로 보이지 않게 늘 inactive(U-054 K3 ⑫)
    items.push_back({{"id", r["id"]}, {"kind", r["kind"]}, {"config", cfg}, {"state", "inactive"}, {"pending", 0}});  // pending: 업로드 대기 수(U-054 K7) — 전송기가 없어 0
  }
  return items;
}

}  // namespace

// 저장 볼륨 · 이벤트 저장 대상(PRD R12.2 · R2.6 · R6). 볼륨은 노드 로컬(recindex.db), 이벤트 저장 대상은 복제 테이블.
void registerStorageRoutes(ApiServer& api, RouteContext& d) {
  api.route("GET", "/api/v1/storage/volumes", "storage.manage", [&d](const Request&, Response& res,
                                                                    const auth::Principal&) {
    if (!d.recindex) return sendError(res, 404, "not_found", "녹화 인덱스가 없는 구성이다");
    json items = json::array();
    for (const auto& v : d.recindex->volumes()) items.push_back(volumeJson(v));
    sendJson(res, 200, {{"items", items}});
  });

  // {max_use_pct?(50~99), reserve_gb?(0 ~ 용량의 절반)} → 볼륨 + will_delete{files, bytes}(이 한도 때문에 지워질
  // 녹화) + reserve_over_limit(저장된 reserve_gb 가 절반을 넘는가). 상한은 reserve_gb 를 바꿀 때만 본다. role 바꾸기는 녹화기가 볼륨을 다시 고르지 못해 받지 않는다.
  api.route("PUT", "/api/v1/storage/volumes/:id", "storage.manage", [&d](const Request& req, Response& res,
                                                                        const auth::Principal& p) {
    if (!d.recindex) return sendError(res, 404, "not_found", "녹화 인덱스가 없는 구성이다");
    const std::string sid = req.path_params.at("id");
    int64_t id = 0;
    if (std::from_chars(sid.data(), sid.data() + sid.size(), id).ptr != sid.data() + sid.size())
      return sendError(res, 404, "not_found", "볼륨이 없다");
    const auto before = findVolume(*d.recindex, id);
    if (!before) return sendError(res, 404, "not_found", "볼륨이 없다");
    const json b = body(req);
    if (b.contains("role") && b["role"] != before->role)
      return sendError(res, 400, "unsupported", "볼륨 역할은 아직 바꾸지 않는다", {{"what", "role"}});
    const int pct = b.value("max_use_pct", before->max_use_pct);
    const int64_t reserve = b.value("reserve_gb", int64_t{before->reserve_gb});
    if (pct < 50 || pct > 99) return sendError(res, 400, "bad_request", "max_use_pct 는 50~99 다", {{"field", "max_use_pct"}});
    if (reserve < 0) return sendError(res, 400, "bad_request", "reserve_gb 는 0 이상이다", {{"field", "reserve_gb"}});
    // 여유를 늘리면 오래된 녹화가 바로 지워진다 — 바꿀 때는 용량의 절반까지만 받고, 용량을 모르면 바꾸지 않는다(R2).
    std::error_code ec;
    const auto sp = std::filesystem::space(record::fromUtf8(before->path), ec);
    const bool known = !ec && sp.capacity > 0;
    const uint64_t max_reserve = known ? sp.capacity / 2 / (1ull << 30) : 0;
    const bool over = static_cast<uint64_t>(reserve) > max_reserve;
    if (reserve != before->reserve_gb) {
      if (!known)
        return sendError(res, 409, "conflict", "볼륨의 용량을 읽을 수 없어 reserve_gb 를 바꾸지 않는다",
                         {{"current", before->state}});
      if (over)
        return sendError(res, 400, "bad_request",
                         "reserve_gb 는 용량의 절반(" + std::to_string(max_reserve) + ") 이하다", {{"field", "reserve_gb"}});
    }
    auto limits = *before;
    limits.max_use_pct = pct;
    limits.reserve_gb = static_cast<int>(reserve);
    json will_delete = nullptr, over_limit = nullptr;  // 용량을 모르면 null
    if (known) {
      const auto purge = record::estimatePurge(*d.recindex, limits, sp.capacity, sp.available);
      will_delete = {{"files", purge.files}, {"bytes", purge.bytes}};
      over_limit = over;
    }
    d.recindex->setVolumeLimits(id, pct, limits.reserve_gb);
    const auto after = findVolume(*d.recindex, id);
    auditAdmin(d, req, p, "storage.volume_update", before->path, "ok", "",
               {{"before", {{"max_use_pct", before->max_use_pct}, {"reserve_gb", before->reserve_gb}}},
                {"after", {{"max_use_pct", pct}, {"reserve_gb", reserve}}},
                {"will_delete", will_delete},
                {"reserve_over_limit", over_limit}});
    json out = volumeJson(*after);
    out["will_delete"] = will_delete;
    out["reserve_over_limit"] = over_limit;
    sendJson(res, 200, out);
  });

  // {password, reason} → 교체 · 포맷한 디스크를 그 볼륨으로 받아들인다(PRD R2.6 · R12.5): 재인증, 표식을 쓰고, 디스크에 파일이
  // 없는 행은 타임라인 · 재생에서 뺀다(행은 남김 — 감사 reason missing_after_volume_replace, 증거 잠금 행은 그대로), active 로
  // 돌려 녹화를 시작한다. 감사 storage.volume_accept(ok · denied · failed).
  api.route("POST", "/api/v1/storage/volumes/:id/accept", "storage.manage", [&d](const Request& req, Response& res,
                                                                                const auth::Principal& p) {
    if (!d.recindex || !d.recorder) return sendError(res, 404, "not_found", "녹화기가 없는 구성이다");
    const std::string sid = req.path_params.at("id");
    int64_t id = 0;
    if (std::from_chars(sid.data(), sid.data() + sid.size(), id).ptr != sid.data() + sid.size())
      return sendError(res, 404, "not_found", "볼륨이 없다");
    const auto before = findVolume(*d.recindex, id);
    if (!before) return sendError(res, 404, "not_found", "볼륨이 없다");
    const json b = body(req);
    const std::string reason = b.value("reason", "");
    if (reason.empty()) return sendError(res, 400, "bad_request", "reason 이 필요하다", {{"field", "reason"}});
    if (!reauthenticate(d, req, res, p, b.value("password", ""), "storage.volume_accept", before->path)) return;
    record::VolumeAcceptResult r;
    try {
      r = d.recorder->acceptVolume(id);
    } catch (const std::out_of_range& e) {
      return sendError(res, 404, "not_found", e.what());
    } catch (const std::logic_error& e) {
      auditAdmin(d, req, p, "storage.volume_accept", before->path, "denied", e.what(), {{"reason", reason}});
      return sendError(res, 409, "conflict", e.what(), {{"current", before->state}});
    } catch (const std::exception& e) {
      // 표식을 쓰지 못했다 — 행은 바꾸지 않았다.
      auditAdmin(d, req, p, "storage.volume_accept", before->path, "failed", e.what(), {{"reason", reason}});
      return sendError(res, 500, "internal", "볼륨 표식을 쓸 수 없다", {{"reason", "marker_write_failed"}});
    }
    const json detail = {{"reason", reason},
                         {"lost", {{"count", r.lost}, {"files", r.lost_files}, {"reason", "missing_after_volume_replace"}}},
                         {"kept_locked", r.kept_locked},
                         {"before", before->state}};
    auditAdmin(d, req, p, "storage.volume_accept", before->path, "ok", "", detail);
    json out = volumeJson(*findVolume(*d.recindex, id));
    out["lost"] = r.lost;
    out["lost_files"] = r.lost_files;
    out["kept_locked"] = r.kept_locked;
    sendJson(res, 200, out);
  });

  // {reason} → 202 {state: draining · drained, open_files}(PRD R12.5): 이 볼륨에 새 파일을 만들지 않고 열린 파일은 다음 세그먼트
  // 경계에서 다른 record(없으면 spare) 볼륨으로 옮긴다. 받을 볼륨이 없으면 409 no_target_volume. 감사 storage.volume_drain.
  // undrain {reason} → 200 볼륨(active) · 감사 storage.volume_undrain.
  for (const bool drain : {true, false}) {
    const std::string verb = drain ? "drain" : "undrain", action = "storage.volume_" + verb;
    api.route("POST", "/api/v1/storage/volumes/:id/" + verb, "storage.manage", [&d, drain, action](const Request& req,
                                                                                                  Response& res,
                                                                                                  const auth::Principal& p) {
      if (!d.recindex || !d.recorder) return sendError(res, 404, "not_found", "녹화기가 없는 구성이다");
      const std::string sid = req.path_params.at("id");
      int64_t id = 0;
      if (std::from_chars(sid.data(), sid.data() + sid.size(), id).ptr != sid.data() + sid.size())
        return sendError(res, 404, "not_found", "볼륨이 없다");
      const auto before = findVolume(*d.recindex, id);
      if (!before) return sendError(res, 404, "not_found", "볼륨이 없다");
      const std::string reason = body(req).value("reason", "");
      if (reason.empty()) return sendError(res, 400, "bad_request", "reason 이 필요하다", {{"field", "reason"}});
      record::VolumeDrainResult r;
      try {
        if (drain)
          r = d.recorder->drainVolume(id);
        else
          d.recorder->undrainVolume(id);
      } catch (const record::NoTargetVolume& e) {
        auditAdmin(d, req, p, action, before->path, "denied", e.what(), {{"reason", reason}});
        return sendError(res, 409, "no_target_volume", e.what(), {{"current", before->state}});
      } catch (const std::out_of_range& e) {
        return sendError(res, 404, "not_found", e.what());
      } catch (const std::logic_error& e) {
        auditAdmin(d, req, p, action, before->path, "denied", e.what(), {{"reason", reason}});
        return sendError(res, 409, "conflict", e.what(), {{"current", before->state}});
      }
      json detail = {{"reason", reason}, {"before", before->state}};
      if (drain) detail["open_files"] = r.open_files;
      auditAdmin(d, req, p, action, before->path, "ok", "", detail);
      if (drain) return sendJson(res, 202, {{"state", r.state}, {"open_files", r.open_files}});
      sendJson(res, 200, volumeJson(*findVolume(*d.recindex, id)));
    });
  }

  api.route("GET", "/api/v1/storage/event-targets", "storage.manage", [&d](const Request&, Response& res,
                                                                          const auth::Principal&) {
    sendJson(res, 200, {{"items", eventTargets(*d.db)}});
  });

  // {items:[{id, kind: local · remote · none, config}]} → 목록 전체를 바꾼다(없는 id 는 지운다).
  api.route("PUT", "/api/v1/storage/event-targets", "storage.manage", [&d](const Request& req, Response& res,
                                                                          const auth::Principal& p) {
    const json b = body(req);
    if (!b.contains("items") || !b["items"].is_array())
      return sendError(res, 400, "bad_request", "items 가 필요하다", {{"field", "items"}});
    std::set<std::string> ids;
    for (const auto& t : b["items"]) {
      const std::string id = t.value("id", ""), kind = t.value("kind", "");
      if (id.empty() || !ids.insert(id).second)
        return sendError(res, 400, "bad_request", "id 가 비었거나 겹친다", {{"field", "id"}});
      if (kind != "local" && kind != "remote" && kind != "none")
        return sendError(res, 400, "bad_request", "kind 는 local · remote · none 이다", {{"field", "kind"}});
    }
    const json before = eventTargets(*d.db);
    d.db->transaction([&](db::Database& db) {
      for (const auto& t : before)
        if (!ids.count(t["id"].get<std::string>())) db.remove("event_targets", {{"id", t["id"]}});
      for (const auto& t : b["items"])
        db.upsert("event_targets",
                  {{"id", t["id"]}, {"kind", t["kind"]}, {"config", t.value("config", json::object()).dump()}});
    });
    const json after = eventTargets(*d.db);
    auditAdmin(d, req, p, "storage.event_targets", "event_targets", "ok", "", {{"before", before}, {"after", after}});
    sendJson(res, 200, {{"items", after}});
  });
}

}  // namespace nvr::server::api
