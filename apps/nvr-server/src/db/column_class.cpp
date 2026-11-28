#include "db/column_class.h"

#include <map>
#include <set>
#include <string>

namespace nvr::server::db {

namespace {

using C = ColumnClass;

// 공개 열은 이름만, 공개가 아닌 열은 분류와 함께. 아직 이 판에 없는 표 · 열(다른 레인이 더하는 것)도 미리 둔다 — 없는 열은 쓰이지 않는다.
const std::map<std::string, std::map<std::string, C>, std::less<>>& table() {
  static const auto t = [] {
    std::map<std::string, std::map<std::string, C>, std::less<>> m;
    auto pub = [&](const char* tbl, std::initializer_list<const char*> cols) {
      for (const char* c : cols) m[tbl][c] = C::Public;
    };
    pub("cameras", {"id", "name", "description", "enabled", "region_id", "host", "http_port", "onvif_url", "username", "vendor",
                    "model", "firmware", "serial", "hardware_id", "mac", "endpoint_ref", "onvif_profiles", "services",
                    "capabilities", "media_profiles", "record_profile", "live_profile", "recording", "rtsp_transport",
                    "time_offset_ms", "probe_state", "probed_us", "geo_lat", "geo_lng", "map_id", "map_x", "map_y", "created_us",
                    "updated_us", "site_type", "audio_policy", "audio_basis", "max_sessions", "allow_basic_auth",
                    "identity_state", "tls_trust", "tls_fingerprint", "tls_ca_pem", "credential_hosts",
                    "ptz_limits", "privacy_masks"});  // core2 S22 P1(0518) 을 미리 — 제한 · 마스크 JSON, 자격 · 토큰 없음
    m["cameras"]["password_enc"] = C::Secret;
    m["cameras"]["rtsp_cache"] = C::Secret;  // 인증 방식 · realm · nonce · opaque(R3)
    pub("regions", {"id", "parent_id", "name", "sort", "type"});
    pub("groups", {"id", "name", "sort", "parent_id"});
    pub("group_members", {"group_id", "camera_id", "sort"});
    pub("users", {"id", "username", "display_name", "must_change_password", "enabled", "password_changed_us", "created_us",
                  "updated_us"});
    m["users"]["password_hash"] = C::Secret;
    pub("roles", {"id", "name", "builtin", "profile"});
    pub("user_roles", {"user_id", "role_id"});
    pub("layouts", {"user_id", "version", "json", "updated_us"});
    pub("event_targets", {"id", "kind"});
    m["event_targets"]["config"] = C::Secret;  // 원격 보관 · 외부 동작 대상 — 토큰 · 자격 증명이 들 수 있다
    pub("settings", {"key"});
    m["settings"]["value"] = C::SettingValue;
    pub("password_history", {"user_id", "created_us"});
    m["password_history"]["hash"] = C::Secret;
    pub("sessions", {"session_id", "user_id", "kind", "created_us", "absolute_until_us", "epoch_issued", "origin_node", "ip",
                     "locked_us", "revoked_us", "revoke_reason"});
    m["sessions"]["token_hash"] = C::Secret;
    m["sessions"]["resume_hash"] = C::Secret;
    pub("user_lockout", {"user_id", "failed_count", "locked_until_us", "locked_at_us"});
    pub("epoch_history", {"epoch", "node_id", "start_seq", "started_us", "reason", "prev_node"});
    pub("repl_conflicts", {"id", "origin_node", "epoch", "seq", "table", "op", "pk", "detected_us", "state", "resolved_by",
                           "resolved_us", "note"});
    m["repl_conflicts"]["json"] = C::NestedRow;
    pub("bookmarks", {"id", "camera_id", "start_us", "end_us", "title", "note", "created_by", "created_us", "locked"});
    pub("retention_holds", {"id", "camera_id", "from_us", "to_us", "reason", "source", "created_by", "created_us",
                            "released_by", "released_us"});
    pub("hold_status", {"hold_id", "node_id", "applied_us", "files"});
    // core2 S19(0515 maps · 0516 event_rules) — E2 의 봉인 webhook 토큰(token_enc)은 actions_json 안에 든다
    pub("event_rules", {"id", "name", "enabled", "priority", "triggers_json", "conditions_json", "sop_json", "updated_us"});
    m["event_rules"]["actions_json"] = C::Secret;
    pub("maps", {"id", "cameras", "hotspots", "updated_us"});
    pub("recording_locations", {"camera_id", "stream", "node_id", "from_us", "to_us", "reason", "epoch", "reported_us"});
    return m;
  }();
  return t;
}

// settings.value 를 보여도 되는 키(허용 목록) — 그 밖의 키는 값을 가린다. 지금 settings 표의 키(security_policy · mgmt_terminals ·
// perm_epoch · netfilter · camera_subnets)는 모두 보안 설정이라 비어 있다. 공개해도 되는 설정 키를 더하면 여기에.
const std::set<std::string, std::less<>> kPublicSettingKeys = {};

}  // namespace

std::optional<ColumnClass> columnClass(std::string_view tbl, std::string_view column) {
  const auto t = table().find(tbl);
  if (t == table().end()) return std::nullopt;
  const auto c = t->second.find(std::string(column));
  if (c == t->second.end()) return std::nullopt;
  return c->second;
}

bool maskSecrets(std::string_view tbl, nlohmann::json& row) {
  if (!row.is_object()) return false;
  bool masked = false;
  for (auto& [k, v] : row.items()) {
    if (v.is_null()) continue;
    const auto c = columnClass(tbl, k);
    bool hide = !c || *c == ColumnClass::Secret;  // 분류 안 된 열도 가린다
    if (c == ColumnClass::SettingValue)
      hide = !(row.contains("key") && row["key"].is_string() && kPublicSettingKeys.count(row["key"].get<std::string>()));
    if (c == ColumnClass::NestedRow) {
      const std::string inner = row.value("table", "");
      if (v.is_string()) v = nlohmann::json::parse(v.get<std::string>(), nullptr, false);
      if (v.is_object()) masked |= maskSecrets(inner, v);
      else hide = true;
      if (!hide) continue;
    }
    if (hide) {
      v = nullptr;
      masked = true;
    }
  }
  return masked;
}

}  // namespace nvr::server::db
