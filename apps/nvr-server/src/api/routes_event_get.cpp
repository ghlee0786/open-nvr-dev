#include "api/alarms.h"
#include "api/core_routes.h"
#include "nvrcore/time.h"
#include "nvrcore/uuid.h"
#include "nvrstore/event_index.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;

// GET /events/{id}(PRD R12.2) — 이벤트 한 건. 카메라 이벤트는 그 카메라의 EVENT 권한, 카메라가 없는 시스템 이벤트는
// system.config. id 는 UUID 만 받는다(/events/stream 은 SSE 가 먼저 등록한다).
void registerEventGetRoutes(ApiServer& api, RouteContext& d) {
  api.route("GET", "/api/v1/events/:id", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    const std::string id = req.path_params.at("id");
    if (!d.events || !nvr::Uuid::parse(id)) return sendError(res, 404, "not_found", "이벤트가 없다");
    const auto ev = d.events->byId(id);
    if (!ev) return sendError(res, 404, "not_found", "이벤트가 없다");
    const bool system_event = ev->camera_id.empty();
    if (system_event ? !contains(p.global, "system.config")
                     : !(d.perms->cameraPerms(p, ev->camera_id) & nvr::perm::EVENT))
      return sendError(res, 403, "forbidden", "이 이벤트를 볼 권한이 없다",
                       {{"need", system_event ? "system.config" : "EVENT"}});
    json out = *ev;
    if (d.alarms) d.alarms->annotate(out);  // data.alarm_id · alarm_state · alarm_owner(U-054 K4 ⑩)
    sendJson(res, 200, out);
  });

  // GET /events/{id}/snapshot(PRD R12.2 · R8.9) — 복호화한 스냅샷. 카메라의 EVENT 권한, 이벤트 시각이 PLAYBACK 이 있으면
  // 재생 하한 · 없으면 event_media_hours 안이어야 한다(밖이면 403 forbidden · reason outside_window). 스냅샷이 없으면
  // 404 not_found · reason no_snapshot. 보면 감사 snapshot.view(카메라 · 이벤트, 같은 사용자 · 카메라 1분 묶음).
  // 마스크 카메라 규칙은 2단계다.
  api.route("GET", "/api/v1/events/:id/snapshot", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    const std::string id = req.path_params.at("id");
    if (!d.events || !nvr::Uuid::parse(id)) return sendError(res, 404, "not_found", "이벤트가 없다");
    const auto ev = d.events->byId(id);
    if (!ev) return sendError(res, 404, "not_found", "이벤트가 없다");
    if (ev->camera_id.empty()) return sendError(res, 404, "not_found", "카메라 이벤트가 아니라 스냅샷이 없다", {{"reason", "no_snapshot"}});
    if (!(d.perms->cameraPerms(p, ev->camera_id) & nvr::perm::EVENT))
      return sendError(res, 403, "forbidden", "이 이벤트를 볼 권한이 없다", {{"need", "EVENT"}});
    if (ev->start_us < d.perms->eventMediaFloorUs(p, ev->camera_id, nvr::nowUs()))
      return sendError(res, 403, "forbidden", "이 이벤트의 스냅샷을 볼 수 있는 기간이 지났다", {{"reason", "outside_window"}});
    auto snap = d.event_snapshots ? d.event_snapshots(*ev) : std::nullopt;
    if (!snap) return sendError(res, 404, "not_found", "이 이벤트의 스냅샷이 없다", {{"reason", "no_snapshot"}});
    if (d.audit) {
      auth::AuditEvent e;
      e.action = "snapshot.view";
      e.user_id = p.user_id;
      e.username = p.username;
      e.ip = req.remote_addr;
      e.target = ev->camera_id;
      e.detail = {{"camera", ev->camera_id}, {"event_id", ev->id}};
      d.audit->writeBundled("snapshot.view|" + p.user_id + "|" + ev->camera_id, e);
    }
    res.set_header("Cache-Control", "no-store");  // 복호화한 이미지를 중간 · 클라이언트 캐시에 남기지 않는다(R8.9 클라이언트 캐시)
    res.set_content(std::string(snap->data.begin(), snap->data.end()), snap->content_type);
  });
}

}  // namespace nvr::server::api
