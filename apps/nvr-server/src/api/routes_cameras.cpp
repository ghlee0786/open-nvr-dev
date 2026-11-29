#include "api/core_routes.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "app/config.h"
#include "db/repos.h"
#include "ingest/audio_policy.h"
#include "ingest/camera_session_manager.h"
#include "ingest/session_budget.h"
#include "record/recorder.h"
#include "onvif/camera_scope.h"
#include "onvif/discovery.h"

namespace nvr::server::api {

using httplib::Request;
using httplib::Response;
using nlohmann::json;
namespace dto = nvr::dto;

namespace {

std::optional<std::string> checkRecording(const dto::RecordingSettings& r) {
  if (r.segment_seconds < 1 || r.segment_seconds > 60) return "segment_seconds 는 1~60 이어야 한다";
  if (r.cipher_suite != "ARIA256-GCM" && r.cipher_suite != "LEA256-GCM")
    return "cipher_suite 는 ARIA256-GCM 또는 LEA256-GCM 이어야 한다";
  if (!contains({"continuous", "schedule", "event", "off"}, r.mode))
    return "mode 는 continuous|schedule|event|off 중 하나여야 한다";
  return std::nullopt;
}

// ---- PTZ 제한 · 프라이버시 마스크(PRD R15 · S22 P1) — 모르는 키는 버리고 정규형으로 바꾼다. 틀리면 까닭.

bool shortText(const json& v, bool allow_empty) {
  return v.is_string() && v.get<std::string>().size() <= 64 && (allow_empty || !v.get<std::string>().empty());
}

// [lo, hi] 정수 · lim 안 · lo ≤ hi
std::optional<std::string> degRange(const json& in, const char* key, int lim, json& out) {
  const json v = in.contains(key) ? in[key] : json{-lim, lim};
  if (!v.is_array() || v.size() != 2 || !v[0].is_number_integer() || !v[1].is_number_integer())
    return std::string("ptz_limits.") + key + " 는 [최소, 최대] 정수(도)다";
  const int lo = v[0].get<int>(), hi = v[1].get<int>();
  if (lo < -lim || hi > lim || lo > hi) return std::string("ptz_limits.") + key + " 는 -" + std::to_string(lim) + "~" +
                                                std::to_string(lim) + " 안의 [최소 ≤ 최대]다";
  out[key] = {lo, hi};
  return std::nullopt;
}

std::optional<std::string> normalizePtzLimits(json& j) {
  if (j.is_null()) return std::nullopt;
  if (!j.is_object()) return "ptz_limits 는 객체 또는 null 이다";
  json out = json::object();
  if (auto e = degRange(j, "pan", 180, out)) return e;
  if (auto e = degRange(j, "tilt", 90, out)) return e;
  const json home = j.value("home_return_s", json(0));
  if (!home.is_number_integer() || (home != 0 && (home < 10 || home > 3600)))
    return "ptz_limits.home_return_s 는 0(안 함) 또는 10~3600 초다";
  out["home_return_s"] = home;
  const json presets = j.value("presets", json());
  if (!presets.is_null()) {
    if (!presets.is_array() || presets.size() > 100) return "ptz_limits.presets 는 프리셋 token 배열(100개까지) 또는 null 이다";
    for (const auto& t : presets)
      if (!shortText(t, false)) return "ptz_limits.presets 의 token 은 1~64바이트 글자다";
  }
  out["presets"] = presets;
  if (j.contains("home_preset")) {
    if (!shortText(j["home_preset"], true)) return "ptz_limits.home_preset 은 64바이트 이하 글자다";
    if (!j["home_preset"].get<std::string>().empty()) out["home_preset"] = j["home_preset"];
  }
  j = std::move(out);
  return std::nullopt;
}

std::optional<std::string> normalizePrivacyMasks(json& j) {
  if (j.is_null()) return std::nullopt;
  if (!j.is_object()) return "privacy_masks 는 객체 또는 null 이다";
  const json masks = j.value("masks", json::array());
  if (!masks.is_array() || masks.size() > 32) return "privacy_masks.masks 는 마스크 배열(32개까지)이다";
  json out = {{"masks", json::array()}};
  std::set<std::string> ids;
  for (const auto& m : masks) {
    if (!m.is_object() || !shortText(m.value("id", json()), false) || !ids.insert(m["id"].get<std::string>()).second)
      return "privacy_masks.masks[].id 는 겹치지 않는 1~64바이트 글자다";
    if (!shortText(m.value("name", json("")), true)) return "privacy_masks.masks[].name 은 64바이트 이하 글자다";
    const std::string kind = m.value("kind", json()).is_string() ? m["kind"].get<std::string>() : "";
    const json pts = m.value("points", json());
    if (kind != "rect" && kind != "polygon") return "privacy_masks.masks[].kind 는 rect · polygon 이다";
    if (!pts.is_array() || (kind == "rect" ? pts.size() != 4 : pts.size() < 3 || pts.size() > 32))
      return "privacy_masks.masks[].points 는 rect 4점 · polygon 3~32점이다";
    for (const auto& pt : pts)
      if (!pt.is_array() || pt.size() != 2 || !pt[0].is_number() || !pt[1].is_number() || pt[0] < 0 || pt[0] > 1 ||
          pt[1] < 0 || pt[1] > 1)
        return "privacy_masks.masks[].points 의 점은 영상 기준 0~1 의 [x, y] 다";
    out["masks"].push_back({{"id", m["id"]}, {"name", m.value("name", json(""))}, {"kind", kind}, {"points", pts}});
  }
  const json scopes = j.value("scopes", json::object());
  if (!scopes.is_object()) return "privacy_masks.scopes 는 객체다";
  out["scopes"] = json::object();
  for (const auto& [key, def] : {std::pair{"live", true}, std::pair{"playback", true}, std::pair{"export", false}}) {
    const json v = scopes.value(key, json(def));
    if (!v.is_boolean()) return std::string("privacy_masks.scopes.") + key + " 는 참 · 거짓이다";
    out["scopes"][key] = v;
  }
  for (const char* key : {"burn_in", "live_unmask"}) {
    const json v = j.value(key, json(false));
    if (!v.is_boolean()) return std::string("privacy_masks.") + key + " 는 참 · 거짓이다";
    out[key] = v;
  }
  // 해상도 변경 재확인 — 서버가 채우는 값이라 모양만 지키고, 본문 값의 처리(유지 · 지움)는 저장하는 쪽이 정한다
  const json review = j.value("resolution_review", json());
  out["resolution_review"] = review.is_object() && shortText(review.value("from", json()), true) &&
                                     shortText(review.value("to", json()), true)
                                 ? json{{"from", review["from"]}, {"to", review["to"]}}
                                 : json();
  if (j.contains("preset")) {
    if (!shortText(j["preset"], true)) return "privacy_masks.preset 은 64바이트 이하 글자다";
    if (!j["preset"].get<std::string>().empty()) out["preset"] = j["preset"];
  }
  j = std::move(out);
  return std::nullopt;
}

// tls_fingerprint 의 표기를 고친다(checkCameraTransport). 인증 구성(product.profile=certified)은 평문 전송 카메라를
// 400 camera_transport_insecure 로 거부한다(V10).
std::optional<ingest::CameraFieldError> checkCamera(const RouteContext& d, dto::Camera& c) {
  if (c.name.empty() || c.host.empty()) return ingest::CameraFieldError{"bad_request", "name 과 host 가 필요하다"};
  if (c.rtsp_transport != "tcp" && c.rtsp_transport != "udp")
    return ingest::CameraFieldError{"bad_request", "rtsp_transport 는 tcp 또는 udp 여야 한다"};
  if (auto e = checkRecording(c.recording)) return ingest::CameraFieldError{"bad_request", *e};
  if (auto e = normalizePtzLimits(c.ptz_limits)) return ingest::CameraFieldError{"bad_request", *e};
  if (auto e = normalizePrivacyMasks(c.privacy_masks)) return ingest::CameraFieldError{"bad_request", *e};
  if (auto e = ingest::checkCameraSecurity(c)) return e;
  return ingest::checkCameraTransport(c, d.config && d.config->product.profile == "certified");
}

// 카메라 검색 범위(R15): host 와 ONVIF 장치 주소(onvif_url, 없으면 host:http_port)가 settings.camera_subnets 안이어야 한다.
// 범위 밖 · 루프백 · 링크 로컬 · 허용 밖 포트면 까닭.
std::optional<std::string> checkCameraScope(const RouteContext& d, const dto::Camera& c) {
  if (!d.camera_scope) return std::nullopt;
  if (auto why = d.camera_scope->check(c.host, c.onvif_url.empty() ? c.http_port : 0)) return why;
  if (!c.onvif_url.empty()) return d.camera_scope->checkUrl(c.onvif_url);
  return std::nullopt;
}

// 자격 증명을 보낼 곳(host · onvif_url · http_port)이 바뀌었다 — 저장된 비밀번호를 폐기한다(R15).
bool addressChanged(const dto::Camera& a, const dto::Camera& b) {
  return a.host != b.host || a.onvif_url != b.onvif_url || a.http_port != b.http_port;
}

// 자격 증명 허용 목록(credential_hosts)을 검사 · 정규화하고, 바뀌면 재인증(current_password)과 카메라 대역 검사를 지나야 한다
// (사용자 결정 U-006 · R15). 막으면 응답을 보내고 false.
bool checkCredentialHosts(const RouteContext& d, const Request& req, Response& res, const auth::Principal& p, const json& in,
                          const dto::Camera* old, dto::Camera& c) {
  if (auto e = ingest::normalizeCredentialHosts(c)) {
    sendError(res, 400, e->code, e->message);
    return false;
  }
  if ((old ? old->credential_hosts : std::vector<std::string>{}) == c.credential_hosts) return true;
  const auto check = d.auth->unlock(ApiServer::bearerToken(req), in.value("current_password", ""));
  if (!check) {
    auth::AuditEvent e;
    e.action = "camera.credential_hosts";
    e.category = "config";
    e.target = c.id;
    e.result = "denied";
    e.reason = check.error.empty() ? "reauth_required" : check.error;
    e.user_id = p.user_id;
    e.username = p.username;
    e.ip = req.remote_addr;
    d.audit->write(e);
    if (check.error == "account_locked") sendError(res, 423, "account_locked", "계정이 잠겼다", check.details);
    else if (check.error == "rate_limited") sendError(res, 429, "rate_limited", "잠시 뒤 다시 시도한다", check.details);
    else sendError(res, 401, "reauth_required", "credential_hosts 를 바꾸려면 current_password 가 필요하다", {{"reason", "password"}});
    return false;
  }
  if (d.camera_scope)
    for (const auto& h : c.credential_hosts)
      if (auto why = d.camera_scope->check(h, 0)) {
        sendError(res, 400, "out_of_camera_subnet", "credential_hosts: " + *why, {{"host", h}});
        return false;
      }
  return true;
}

std::string lowered(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
  return s;
}

// 제안 지역(U-054 · E2E-S11-02): 조사 때 받은 Scopes location(capabilities.device.scopes) 값마다 차례로 — 지역 경로(뿌리부터 이름을
// "/" 로 이음)와 같으면 그 지역, 아니면 값의 마지막 마디가 이름인 지역이 하나뿐이면 그 지역(대소문자 무시). 없으면 null.
json suggestedRegion(const dto::Camera& c, const std::vector<dto::Region>& regions) {
  const json scopes = c.capabilities.is_object() && c.capabilities.contains("device") && c.capabilities["device"].is_object()
                           ? c.capabilities["device"].value("scopes", json::array())
                           : json::array();
  if (!scopes.is_array() || scopes.empty() || regions.empty()) return nullptr;
  std::vector<std::string> raw;
  for (const auto& s : scopes)
    if (s.is_string()) raw.push_back(s.get<std::string>());
  std::map<std::string, const dto::Region*> by_id;
  for (const auto& r : regions) by_id[r.id] = &r;
  auto path = [&](const dto::Region& r) {
    std::string p = r.name;
    const dto::Region* cur = &r;
    for (int depth = 0; depth < 64 && !cur->parent_id.empty() && by_id.count(cur->parent_id); ++depth) {
      cur = by_id[cur->parent_id];
      p = cur->name + "/" + p;
    }
    return lowered(p);
  };
  for (const auto& v : onvif::scopeValues(raw, "location")) {
    const std::string want = lowered(v), leaf = want.substr(want.rfind('/') == std::string::npos ? 0 : want.rfind('/') + 1);
    const dto::Region* by_name = nullptr;
    int named = 0;
    for (const auto& r : regions) {
      if (path(r) == want) return r.id;
      if (lowered(r.name) == leaf) by_name = &r, ++named;
    }
    if (named == 1) return by_name->id;
  }
  return nullptr;
}

json cameraOut(const RouteContext& d, dto::Camera c, uint32_t perms, const std::vector<dto::Region>& regions) {
  c.password.clear();
  c.effective_perms = perms;
  c.groups = db::GroupRepo(*d.db).groupsOf(c.id);
  json out = c;
  out["suggested_region_id"] = suggestedRegion(c, regions);
  // recording_state(PRD R12 GET /cameras) — SSE recording_state 는 오르내릴 때만 나오므로, 녹화가 시작된 뒤 접속한 클라이언트는
  // 이것이 없으면 타일이 계속 "녹화 상태 모름"이었다(2026-10-26 실 카메라 헤디드 시험). 녹화 채널이 받는 중이면 recording,
  // 녹화를 끈 카메라는 not_recording. 그 밖(연결 중 · 끊김)은 판정을 SSE(gap) 에 맡기고 싣지 않는다.
  // 녹화기가 아는 카메라는 디스크에 확인된 시각(durable_us)으로 판정한다(S5 R6 · R15) — gap 이면 recording_reason 도.
  const json rec = d.recorder ? d.recorder->recordingStatus(c.id) : json();
  if (!c.enabled || c.recording.mode == "off") {
    out["recording_state"] = "not_recording";
  } else if (rec.is_object() && rec.value("state", "") != "unknown") {
    out["recording_state"] = rec["state"];
    // 그 상태가 시작된 시각(U-054 K7 — SSE recording_state 의 since_us 와 같은 값). recording_state 는 문자열 그대로 둔다.
    if (rec.contains("since_us") && rec["since_us"].is_number_integer()) out["recording_state_since_us"] = rec["since_us"];
    if (rec.contains("reason")) out["recording_reason"] = rec["reason"];
  } else if (d.sessions) {
    json diag = d.sessions->diagnostics(c.id);  // const 가 아니어야 없는 키에 [] 가 안전하다
    if (diag.is_object() && diag["channels"]["record"].value("state", "") == "streaming") out["recording_state"] = "recording";
  }
  return out;
}

// 입력 비밀번호를 감싼다. 비어 있으면 저장된 값을 그대로 둔다(nullopt).
std::optional<std::vector<uint8_t>> sealPassword(const RouteContext& d, const dto::Camera& c) {
  if (c.password.empty()) return std::nullopt;
  if (!d.secrets) throw std::runtime_error("카메라 비밀번호를 감쌀 ISecretBox 가 없다");
  std::span<const uint8_t> plain(reinterpret_cast<const uint8_t*>(c.password.data()), c.password.size());
  return d.secrets->seal("nvr-cred|" + c.id, plain);
}

// 카메라를 저장하고 보안 필드 변경을 감사한다. 오디오 정책이 바뀌면 AUDIO 실효 권한이 바뀌므로 같은 트랜잭션에서
// perm_epoch 를 올리고 커밋 뒤 접속 중인 사용자를 다시 평가하게 한다(R8.8 · R8.10).
// 비밀번호를 바꾸거나, 주소가 바뀌었는데 새 비밀번호가 없어 저장된 password_enc 를 지우면 camera.credential 을 남긴다(R15 — 새 호스트로
// 옛 자격 증명이 나가지 않게).
void saveCamera(const RouteContext& d, const auth::Principal& p, const Request& req, const dto::Camera* old,
                const dto::Camera& c) {
  auto audits = ingest::cameraSecurityAudits(old, c);
  if (const auto before = old ? old->credential_hosts : std::vector<std::string>{}; before != c.credential_hosts) {
    auth::AuditEvent e;  // 허용 목록 — 호스트만, 비밀 없음(사용자 결정 U-006)
    e.action = "camera.credential_hosts";
    e.category = "config";
    e.target = c.id;
    e.detail = {{"before", before}, {"after", c.credential_hosts}};
    audits.push_back(std::move(e));
  }
  const bool perms_changed = ingest::changesPermissions(audits);
  const bool drop_password = old && c.password.empty() && addressChanged(*old, c);
  if (drop_password) {
    auth::AuditEvent e;
    e.action = "camera.credential";
    e.category = "config";
    e.target = c.id;
    e.reason = "address_changed";
    e.detail = {{"before", {{"host", old->host}, {"onvif_url", old->onvif_url}, {"http_port", old->http_port}}},
                {"after", {{"host", c.host}, {"onvif_url", c.onvif_url}, {"http_port", c.http_port}}},
                {"password", "cleared"}};
    audits.push_back(std::move(e));
  } else if (old && !c.password.empty()) {
    auth::AuditEvent e;
    e.action = "camera.credential";
    e.category = "config";
    e.target = c.id;
    e.reason = "password_changed";
    e.detail = {{"password", "changed"}};
    audits.push_back(std::move(e));
  }
  d.db->transaction([&](db::Database&) {
    db::CameraRepo repo(*d.db);
    repo.put(c, sealPassword(d, c));
    if (drop_password) repo.updateFields(c.id, {{"password_enc", nullptr}});
    if (perms_changed) d.auth->bumpPermEpoch();
  });
  ingest::writeCameraSecurityAudits(*d.audit, std::move(audits), p.user_id, p.username, req.remote_addr);
  if (perms_changed) d.auth->notifyPrincipalChanged(d.auth->activeUsers());
}

// 카메라 세션 예산(R20.2)을 넘는 녹화 설정이면 409 session_budget 을 보내고 true.
bool refuseSessionBudget(Response& res, const dto::Camera& before, const dto::Camera& after) {
  const auto over = ingest::checkSessionBudget(before, after);
  if (!over) return false;
  sendError(res, 409, "session_budget", "카메라 세션 예산을 넘는 녹화 설정이다(녹화 + 이중 녹화 + 전이 예비 1)",
            {{"max_sessions", over->max_sessions}, {"needed", over->needed}});
  return true;
}

}  // namespace

void registerCameraRoutes(ApiServer& api, RouteContext& d) {
  api.route("GET", "/api/v1/cameras", "", [&d](const Request&, Response& res, const auth::Principal& p) {
    json out = json::array();
    const auto regions = db::RegionRepo(*d.db).list();
    for (auto& c : db::CameraRepo(*d.db).list())
      if (uint32_t perms = d.perms->cameraPerms(p, c.id)) out.push_back(cameraOut(d, std::move(c), perms, regions));
    sendJson(res, 200, out);
  });

  api.route("GET", "/api/v1/cameras/:id", "", [&d](const Request& req, Response& res, const auth::Principal& p) {
    auto c = db::CameraRepo(*d.db).get(req.path_params.at("id"));
    uint32_t perms = c ? d.perms->cameraPerms(p, c->id) : 0;
    // 권한 없는 카메라는 있는지도 드러내지 않는다.
    if (!perms) return sendError(res, 404, "not_found", "카메라가 없다");
    sendJson(res, 200, cameraOut(d, std::move(*c), perms, db::RegionRepo(*d.db).list()));
  });

  api.route("POST", "/api/v1/cameras", "camera.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              const json in = body(req);
              auto c = in.get<dto::Camera>();
              // 보존 일수를 주지 않은 새 카메라는 설치 때 정한 기본값(settings.recording_defaults — R22.13 RetentionDays)
              if (!(in.contains("recording") && in["recording"].is_object() && in["recording"].contains("retention_days")))
                if (auto def = db::SettingsRepo(*d.db).get("recording_defaults");
                    def && def->is_object() && (*def)["retention_days"].is_number_integer())
                  c.recording.retention_days = (*def)["retention_days"].get<int>();
              if (c.id.empty()) {
                c.id = newId();
              } else if (auto u = nvr::Uuid::parse(c.id)) {
                c.id = u->str();
              } else {
                return sendError(res, 400, "bad_request", "id 는 UUID 여야 한다");
              }
              if (auto e = checkCamera(d, c)) return sendError(res, 400, e->code, e->message);
              if (c.privacy_masks.is_object()) c.privacy_masks["resolution_review"] = nullptr;  // 서버가 채우는 값
              if (auto why = checkCameraScope(d, c))
                return sendError(res, 400, "out_of_camera_subnet", *why, {{"host", c.host}});
              if (!checkCredentialHosts(d, req, res, p, in, nullptr, c)) return;
              if (auto e = ingest::checkCameraUriHosts(c)) return sendError(res, 400, e->code, e->message);
              db::CameraRepo repo(*d.db);
              if (repo.get(c.id)) return sendError(res, 409, "conflict", "이미 있는 카메라 id 다");
              if (refuseSessionBudget(res, dto::Camera{}, c)) return;
              saveCamera(d, p, req, nullptr, c);
              auditWrite(d, p, req, "camera.create", c.id, c.name);
              sendJson(res, 201, cameraOut(d, *repo.get(c.id), d.perms->cameraPerms(p, c.id), db::RegionRepo(*d.db).list()));
            });

  api.route("PUT", "/api/v1/cameras/:id", "camera.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::CameraRepo repo(*d.db);
              auto old = repo.get(req.path_params.at("id"));
              if (!old) return sendError(res, 404, "not_found", "카메라가 없다");
              const json patch = body(req);
              auto c = merged(*old, patch);
              c.id = old->id;
              if (!checkCredentialHosts(d, req, res, p, patch, &*old, c)) return;
              // host 만 바꾸면(클라이언트는 host 만 보낸다) 옛 host 를 가리키던 주소가 남아 새 비밀번호가 옛 호스트로 간다(R15 ④) —
              // 본문에 없는 onvif_url · services · media_profiles 의 옛 host 를 새 host 로 바꾸고 RTSP 캐시를 비운다.
              if (c.host != old->host) {
                if (!patch.contains("onvif_url")) c.onvif_url = ingest::replaceCameraHost(c.onvif_url, old->host, c.host);
                if (!patch.contains("services") && c.services.is_object())
                  for (auto& [k, v] : c.services.items())
                    if (v.is_string()) v = ingest::replaceCameraHost(v.get<std::string>(), old->host, c.host);
                if (!patch.contains("media_profiles"))
                  for (auto& m : c.media_profiles) {
                    m.rtsp_uri = ingest::replaceCameraHost(m.rtsp_uri, old->host, c.host);
                    m.snapshot_uri = ingest::replaceCameraHost(m.snapshot_uri, old->host, c.host);
                  }
                if (!patch.contains("rtsp_cache")) c.rtsp_cache = json::object();
                // 옛 host 도 새 host 도 아닌 곳(옛 NAT 행)을 가리키던 ONVIF 주소는 쓸 수 없다 — 비워 다음 조사가 채운다. 녹화 주소
                // (rtsp_uri)는 같은 요청에서 고쳐야 받는다(보안 재리뷰 ③ — host 만 바꾸는 고칠 길이 400 으로 막히지 않게).
                if (!patch.contains("onvif_url") && !c.onvif_url.empty() &&
                    !ingest::credentialHostAllowed(c.onvif_url, c.host, c.credential_hosts))
                  c.onvif_url.clear();
                if (!patch.contains("services") && c.services.is_object())
                  for (auto it = c.services.begin(); it != c.services.end();)
                    it = it->is_string() && !ingest::credentialHostAllowed(it->get<std::string>(), c.host, c.credential_hosts)
                             ? c.services.erase(it)
                             : std::next(it);
              }
              if (auto e = checkCamera(d, c)) return sendError(res, 400, e->code, e->message);
              // resolution_review 는 서버가 채운다 — 본문이 null 을 보낼 때만([위치 확인 완료]) 지우고, 그 밖에는 저장된 값을 둔다
              if (c.privacy_masks.is_object() && patch.contains("privacy_masks")) {
                const json& sent = patch["privacy_masks"];
                const bool clear = sent.is_object() && sent.contains("resolution_review") && sent["resolution_review"].is_null();
                c.privacy_masks["resolution_review"] =
                    !clear && old->privacy_masks.is_object() ? old->privacy_masks.value("resolution_review", json()) : json();
              }
              // 자격 증명이 갈 주소는 카메라 host 와 같아야 한다(결정 P(1)). 바꾸지 않은 옛 행(NAT 카메라 등)은 이름 변경 같은 다른
              // 고침을 막지 않는다 — 그 주소로는 수집 · 조사가 자격 증명을 보내지 않는다.
              if (addressChanged(*old, c))
                if (auto why = checkCameraScope(d, c))
                  return sendError(res, 400, "out_of_camera_subnet", *why, {{"host", c.host}});
              if (addressChanged(*old, c) || json(old->media_profiles) != json(c.media_profiles) || old->services != c.services ||
                  old->credential_hosts != c.credential_hosts)
                if (auto e = ingest::checkCameraUriHosts(c)) return sendError(res, 400, e->code, e->message);
              // 관리자가 장치 지문 불일치를 확인했다(교체로 처리) — 저장된 장치 지문을 비워 다음 조사가 새 장치의 값을 배운다.
              if (old->identity_state == "device_mismatch" && c.identity_state == "ok") {
                const std::pair<const char*, std::string dto::Camera::*> fingerprint[] = {
                    {"endpoint_ref", &dto::Camera::endpoint_ref},
                    {"mac", &dto::Camera::mac},
                    {"serial", &dto::Camera::serial},
                    {"hardware_id", &dto::Camera::hardware_id}};
                for (const auto& [key, field] : fingerprint)
                  if (!patch.contains(key)) c.*field = "";
              }
              // TLS 지문 · 신뢰 규칙을 고치면 지문 불일치가 풀린다(R3.3 — 풀지 않으면 자격 증명을 보내지 못해 다시 붙지 못한다).
              // 장치 지문은 남겨 다음 조사가 다시 대조한다.
              if (old->identity_state == "mismatch" && !patch.contains("identity_state") &&
                  (old->tls_trust != c.tls_trust || old->tls_fingerprint != c.tls_fingerprint || old->tls_ca_pem != c.tls_ca_pem))
                c.identity_state = "ok";
              // 카메라 전체 저장으로도 이중 녹화 · 관리자 한도를 바꿀 수 있다 — 녹화 설정 저장과 같은 예산 검사
              if (refuseSessionBudget(res, *old, c)) return;
              saveCamera(d, p, req, &*old, c);
              auditWrite(d, p, req, "camera.update", c.id, c.password.empty() ? "" : "password");
              sendJson(res, 200, cameraOut(d, *repo.get(c.id), d.perms->cameraPerms(p, c.id), db::RegionRepo(*d.db).list()));
            });

  api.route("DELETE", "/api/v1/cameras/:id", "camera.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::CameraRepo repo(*d.db);
              auto id = req.path_params.at("id");
              if (!repo.get(id)) return sendError(res, 404, "not_found", "카메라가 없다");
              repo.remove(id);
              auditWrite(d, p, req, "camera.delete", id);
              ok(res);
            });

  api.route("GET", "/api/v1/cameras/:id/recording", "camera.manage",
            [&d](const Request& req, Response& res, const auth::Principal&) {
              auto c = db::CameraRepo(*d.db).get(req.path_params.at("id"));
              if (!c) return sendError(res, 404, "not_found", "카메라가 없다");
              sendJson(res, 200, c->recording);
            });

  api.route("PUT", "/api/v1/cameras/:id/recording", "camera.manage",
            [&d](const Request& req, Response& res, const auth::Principal& p) {
              db::CameraRepo repo(*d.db);
              auto c = repo.get(req.path_params.at("id"));
              if (!c) return sendError(res, 404, "not_found", "카메라가 없다");
              auto rec = merged(c->recording, body(req));
              if (auto e = checkRecording(rec)) return sendError(res, 400, "bad_request", *e);
              dto::Camera after = *c;
              after.recording = rec;
              if (refuseSessionBudget(res, *c, after)) return;
              repo.updateFields(c->id, {{"recording", rec}});
              auditWrite(d, p, req, "camera.recording", c->id, json(rec).dump());
              sendJson(res, 200, rec);
            });
}

}  // namespace nvr::server::api
