#include "ingest/audio_policy.h"

#include <algorithm>
#include <initializer_list>
#include <string_view>

#include "db/repos.h"
#include "nvrcore/log.h"

namespace nvr::server::ingest {

using nlohmann::json;

namespace {

bool oneOf(std::initializer_list<std::string_view> list, const std::string& v) {
  return std::find(list.begin(), list.end(), v) != list.end();
}

bool nonEmptyString(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() && !it->get_ref<const std::string&>().empty();
}

// 감사 detail 의 이전 · 이후 값
json audioState(const dto::Camera& c) {
  return {{"site_type", c.site_type}, {"audio_policy", c.audio_policy}, {"audio_basis", c.audio_basis}};
}

}  // namespace

std::optional<CameraFieldError> checkCameraSecurity(const dto::Camera& c) {
  auto bad = [](std::string m) { return CameraFieldError{"bad_request", std::move(m)}; };
  if (!oneOf({"public", "non_public"}, c.site_type)) return bad("site_type 은 public 또는 non_public 이어야 한다");
  if (!oneOf({"disabled", "live_only", "live_and_record"}, c.audio_policy))
    return bad("audio_policy 는 disabled|live_only|live_and_record 중 하나여야 한다");
  if (!oneOf({"ok", "mismatch"}, c.identity_state)) return bad("identity_state 는 ok 또는 mismatch 여야 한다");
  if (c.max_sessions && *c.max_sessions < 1) return bad("max_sessions 는 1 이상이어야 한다");
  if (!c.audio_basis.is_null() && !c.audio_basis.is_object()) return bad("audio_basis 는 객체여야 한다");
  if (c.audio_policy == "disabled") return std::nullopt;
  // 공개 장소의 녹음 · 청취는 법으로 막혀 있다(개인정보 보호법 제25조 제5항 · 통신비밀보호법 제3조 · 제14조).
  if (c.site_type == "public")
    return CameraFieldError{"audio_forbidden_public", "공개 장소 카메라는 녹음 · 청취를 켤 수 없다"};
  if (!c.audio_basis.is_object() || !nonEmptyString(c.audio_basis, "ground") ||
      !nonEmptyString(c.audio_basis, "doc_ref") || !nonEmptyString(c.audio_basis, "reason"))
    return bad("녹음 · 청취를 켜려면 audio_basis(ground · doc_ref · reason)가 필요하다");
  return std::nullopt;
}

std::vector<auth::AuditEvent> cameraSecurityAudits(const dto::Camera* before, const dto::Camera& after) {
  const dto::Camera defaults;
  const dto::Camera& b = before ? *before : defaults;
  std::vector<auth::AuditEvent> out;
  if (b.site_type != after.site_type || b.audio_policy != after.audio_policy || b.audio_basis != after.audio_basis) {
    auth::AuditEvent e;
    e.action = "audio.policy";
    e.target = after.id;
    if (after.audio_basis.is_object() && nonEmptyString(after.audio_basis, "reason"))
      e.reason = after.audio_basis["reason"].get<std::string>();
    e.detail = {{"before", audioState(b)}, {"after", audioState(after)}};
    out.push_back(std::move(e));
  }
  // 켤 때도 끌 때도 남긴다 — 평문 인증이 허용된 기간을 감사 기록만으로 알 수 있어야 한다.
  if (b.allow_basic_auth != after.allow_basic_auth) {
    auth::AuditEvent e;
    e.action = "camera.basic_auth";
    e.target = after.id;
    e.detail = {{"before", b.allow_basic_auth}, {"after", after.allow_basic_auth}};
    out.push_back(std::move(e));
  }
  return out;
}

bool changesPermissions(const std::vector<auth::AuditEvent>& audits) {
  return std::any_of(audits.begin(), audits.end(), [](const auth::AuditEvent& e) { return e.action == "audio.policy"; });
}

void writeCameraSecurityAudits(auth::AuditLog& audit, std::vector<auth::AuditEvent> audits, const std::string& user_id,
                               const std::string& username, const std::string& ip) {
  for (auto& e : audits) {
    if (e.action == "camera.basic_auth" && e.detail["after"] == true)
      nvr::log::json({{"level", "warn"},
                      {"cam", e.target},
                      {"event", "camera.basic_auth"},
                      {"msg", "RTSP Basic 인증을 허용했다 — 비밀번호가 평문(base64)으로 오간다"}});
    e.user_id = user_id;
    e.username = username;
    e.ip = ip;
    audit.write(e);
  }
}

void retireRecordAudio(db::Database& db, auth::AuditLog* audit) {
  try {
    for (const auto& row : db.query("SELECT id, recording, audio_policy FROM cameras")) {
      if (!row["recording"].is_string()) continue;
      auto rec = json::parse(row["recording"].get<std::string>(), nullptr, false);
      if (!rec.is_object() || !rec.contains("record_audio")) continue;
      const std::string id = row["id"].get<std::string>();
      const bool was_on = rec["record_audio"] == true;
      rec.erase("record_audio");
      json cols = {{"recording", rec}};
      if (was_on) cols["audio_policy"] = "disabled";
      db::CameraRepo(db).updateFields(id, cols);
      if (!was_on || !audit) continue;
      // 근거(audio_basis) 없이 켜져 있던 녹음이라 기본 잠금으로 되돌린다(R8.10).
      auth::AuditEvent e;
      e.action = "audio.policy";
      e.target = id;
      e.reason = "record_audio_removed";
      e.detail = {{"before", {{"record_audio", true}, {"audio_policy", row["audio_policy"]}}},
                  {"after", {{"audio_policy", "disabled"}}}};
      audit->write(e);
    }
  } catch (const std::exception& ex) {
    // 남은 record_audio 는 DTO 가 읽지 않으므로 녹음이 켜지지는 않는다 — 시작을 막지 않고 경고만 남긴다.
    nvr::log::json({{"level", "warn"}, {"event", "audio.retire_failed"}, {"detail", ex.what()}});
  }
}

}  // namespace nvr::server::ingest
