#pragma once
// REST · DB · 클라이언트가 함께 쓰는 JSON 모델(계약 2). JSON 키는 필드 이름(snake_case)과 같다.
// from_json 은 빠진 키와 null 을 기본값으로 두고 모르는 키는 무시한다. 문자열 "" 은 DB NULL 과 같다고 본다.
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <nlohmann/json.hpp>

namespace nvr::dto {

struct MediaProfile {
  std::string token, name;
  std::string codec;  // codecName() 문자열
  int width = 0, height = 0;
  double fps = 0;
  int bitrate_kbps = 0;
  int gov = 0;
  std::string rtsp_uri, snapshot_uri;
};

// PRD R6. 녹음은 카메라 audio_policy 로 정한다(R8.10) — 옛 입력의 record_audio 는 모르는 키로 버린다.
struct RecordingSettings {
  std::string mode = "continuous";  // continuous | schedule | event | off
  nlohmann::json schedule;          // 기본 null
  int segment_seconds = 4;
  int pre_event_s = 5, post_event_s = 10;
  int retention_days = 30;
  std::string cipher_suite = "ARIA256-GCM";
  bool dual_record = false;
  std::string event_storage;
};

// PRD R5.3
struct Camera {
  std::string id, name, description;
  bool enabled = true;
  std::string region_id;
  std::string host;
  int http_port = 80;
  std::string onvif_url;
  std::string username;
  std::string password;  // 입력 전용 — 비어 있으면 JSON 에 쓰지 않는다. 응답 전에 서버가 비운다.
  std::string vendor, model, firmware, serial, hardware_id, mac, endpoint_ref;
  // 녹음 · 청취(R8.10) · 카메라 자격 증명 보호(R15) · 세션 한도(R20.2)
  std::string site_type = "public";       // public | non_public
  std::string audio_policy = "disabled";  // disabled | live_only | live_and_record
  nlohmann::json audio_basis;             // 기본 null — {ground, doc_ref, reason}
  std::optional<int> max_sessions;        // 관리자 값. null 이면 실측(rtsp_cache.observed_max_sessions) → 3
  bool allow_basic_auth = false;          // RTSP Basic 허용
  // 카메라 host 밖에서 자격 증명을 보내도 되는 호스트(R15 ② · 사용자 결정 U-006 — NAT 가 알린 주소 등). 기본 빈 목록 = 안 보냄.
  // 바꾸려면 camera.manage + 재인증(current_password), 감사 camera.credential_hosts.
  std::vector<std::string> credential_hosts;
  std::string identity_state = "ok";      // ok | mismatch(장치 지문 · TLS 인증서 지문이 저장값과 다르다)
  // 카메라 구간 TLS(RTSPS · HTTPS ONVIF, V10): pinned(tls_fingerprint 고정) | ca(tls_ca_pem 또는 OS 저장소) | tofu(첫 연결 지문 저장)
  std::string tls_trust = "tofu";
  std::string tls_fingerprint;  // 소문자 hex SHA-256(인증서 DER). tofu 는 서버가 첫 연결에서 채운다
  std::string tls_ca_pem;
  std::vector<std::string> onvif_profiles;
  nlohmann::json services, capabilities;
  std::vector<MediaProfile> media_profiles;
  std::string record_profile, live_profile;
  RecordingSettings recording;
  std::string rtsp_transport = "tcp";
  nlohmann::json rtsp_cache;
  int64_t time_offset_ms = 0;
  std::string probe_state;
  int64_t probed_us = 0;
  std::optional<double> geo_lat, geo_lng;
  std::optional<std::string> map_id;
  std::optional<double> map_x, map_y;
  // PTZ 제한 · 프라이버시 마스크(R15 · S22) — null = 없음. 모양과 검사는 서버 routes_cameras(PRD R15 표)
  nlohmann::json ptz_limits, privacy_masks;
  int64_t created_us = 0, updated_us = 0;
  uint32_t effective_perms = 0;     // 출력 전용
  std::vector<std::string> groups;  // 출력 전용
};

struct Region {
  std::string id, parent_id, name;
  int sort = 0;
  std::string type;  // site · building · floor · zone · room · 빈 값(유형 없음) — S11-01
};

struct Group {
  std::string id, name;
  int sort = 0;
  std::vector<std::string> members;  // camera id
  std::string parent_id;             // 상위 그룹(중첩 1단계) · 빈 값 = 최상위 — S11-02
};

// PRD R8.3
struct CameraRule {
  std::string scope;  // all | region | group | camera
  std::string target;
  uint32_t allow = 0, deny = 0;
};

struct RoleProfile {
  std::string id, name;
  bool builtin = false;
  std::vector<std::string> global;
  std::vector<CameraRule> camera_rules;
  int playback_limit_hours = 0;
  int event_media_hours = 24;  // PLAYBACK 없이 EVENT 만 있을 때 이벤트 스냅샷 · 알람 반복 재생을 볼 수 있는 기간(R8.3 · R8.9). 0 = 무제한
  int ptz_priority = 50;
  int session_limit = 0;
  std::vector<std::string> allowed_ips;
};

struct User {
  std::string id, username, display_name;
  std::vector<std::string> roles;
  bool enabled = true;
  bool must_change_password = false;
  std::string password;  // 입력 전용 — 비어 있으면 JSON 에 쓰지 않는다.
};

struct ClusterNode {
  std::string id, url, media, role;
};

struct ClusterInfo {
  std::vector<ClusterNode> nodes;
};

struct LoginRequest {
  std::string user, password;
  bool force = false;  // 같은 계정의 세션이 있으면(409 session_exists) 끊고 새로 만든다
};

// 로그인한 세션의 종류와 유휴 잠금 규칙(PRD R8.6)
struct LoginSession {
  std::string kind;  // mgmt(관리 권한을 하나라도 가진 세션) · work
  int idle_s = 0;
  std::string lock_mode;  // screen · operation
  int64_t absolute_until_us = 0;  // 세션 절대 만료 시각(µs) — 재개로 늘지 않는다. 0 = 알리지 않음(옛 서버)
};

// 사이트(관제센터) 표시 이름(PRD R12.2) — 서버 설정 site.name. 정하지 않았으면 빈 문자열.
struct SiteInfo {
  std::string name;
};

struct LoginResponse {
  std::string token;
  User user;
  std::vector<std::string> permissions;  // 전역 권한
  ClusterInfo cluster;
  bool must_change_password = false;
  LoginSession session;
  bool password_expired = false;
  SiteInfo site;
};

struct Event {
  std::string id, camera_id, type;
  int severity = 0;
  int64_t start_us = 0, end_us = 0;
  std::string source;
  nlohmann::json data;
  std::string snapshot_path, clip_path, acked_by;
  int64_t acked_us = 0;
};

void to_json(nlohmann::json& j, const MediaProfile& v);
void from_json(const nlohmann::json& j, MediaProfile& v);
void to_json(nlohmann::json& j, const RecordingSettings& v);
void from_json(const nlohmann::json& j, RecordingSettings& v);
void to_json(nlohmann::json& j, const Camera& v);
void from_json(const nlohmann::json& j, Camera& v);
void to_json(nlohmann::json& j, const Region& v);
void from_json(const nlohmann::json& j, Region& v);
void to_json(nlohmann::json& j, const Group& v);
void from_json(const nlohmann::json& j, Group& v);
void to_json(nlohmann::json& j, const CameraRule& v);
void from_json(const nlohmann::json& j, CameraRule& v);
void to_json(nlohmann::json& j, const RoleProfile& v);
void from_json(const nlohmann::json& j, RoleProfile& v);
void to_json(nlohmann::json& j, const User& v);
void from_json(const nlohmann::json& j, User& v);
void to_json(nlohmann::json& j, const ClusterNode& v);
void from_json(const nlohmann::json& j, ClusterNode& v);
void to_json(nlohmann::json& j, const ClusterInfo& v);
void from_json(const nlohmann::json& j, ClusterInfo& v);
void to_json(nlohmann::json& j, const LoginRequest& v);
void from_json(const nlohmann::json& j, LoginRequest& v);
void to_json(nlohmann::json& j, const LoginSession& v);
void from_json(const nlohmann::json& j, LoginSession& v);
void to_json(nlohmann::json& j, const SiteInfo& v);
void from_json(const nlohmann::json& j, SiteInfo& v);
void to_json(nlohmann::json& j, const LoginResponse& v);
void from_json(const nlohmann::json& j, LoginResponse& v);
void to_json(nlohmann::json& j, const Event& v);
void from_json(const nlohmann::json& j, Event& v);

// {"error":{"code":…,"message":…,"details":{…}}} — details 가 비었거나 null 이면 키를 넣지 않는다.
nlohmann::json errorJson(const std::string& code, const std::string& message,
                         const nlohmann::json& details = nullptr);

// 오류 코드 표(REST · Media 공용, 이 목록이 유일하다). HTTP 상태가 없는 코드(Media 전용)도 들어 있다.
inline constexpr std::string_view kErrorCodes[] = {
    "bad_request",      "unsupported",          "weak_password",       "single_host_only",
    "out_of_camera_subnet", "audio_forbidden_public", "unauthorized",  "invalid_credentials",
    "reauth_required",  "account_locked",       "session_locked",      "account_disabled",
    "account_expired",  "password_change_required", "forbidden",       "grant_exceeds_actor",
    "self_change",      "self_approval",        "ip_not_allowed",      "mgmt_ip_not_registered",
    "playback_limit",   "revoked",              "not_found",           "conflict",
    "session_exists",   "session_budget",       "no_target_volume",    "sod_conflict",
    "builtin",          "last_holder",          "self_lockout",        "oplog_truncated",
    "payload_too_large", "rate_limited",        "stream_limit",        "camera_offline",
    "crypto_error",     "not_active",           "audit_full",          "mgmt_readonly",
    "node_fenced",      "replication_pending",  "timeout",             "internal",
    "login_failed",     "reserved_username",    "rename_required",
    "camera_transport_insecure", "camera_failed",   "memo_required",       "format_not_allowed",
    "signature_invalid", "join_refused"};
bool isErrorCode(std::string_view code);

}  // namespace nvr::dto

// 카메라 권한 비트(PRD R8.2)와 전역 권한 문자열(R8.1)
namespace nvr::perm {

inline constexpr uint32_t LIVE = 1, PLAYBACK = 2, EXPORT = 4, PTZ = 8, AUDIO = 16, TALK = 32, EVENT = 64,
                          CONFIG = 128, UNMASK = 256, BOOKMARK = 512, ALL = 1023;

inline const std::vector<std::string> kGlobalAll = {
    "system.config", "user.manage", "role.manage", "camera.manage", "camera.discover",
    "region.manage", "group.manage", "storage.manage", "event.rule.manage", "audit.view",
    "cluster.manage", "layout.publish", "export.approve", "request.manage",
};

}  // namespace nvr::perm
