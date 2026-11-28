#include "nvrcore/dto.h"

#include <algorithm>
#include <iterator>

namespace nvr::dto {

using nlohmann::json;

namespace {

// 빠진 키와 null 은 기본값을 둔다(DB NULL · 옛 클라이언트 호환).
template <class T>
void get(const json& j, const char* key, T& v) {
  auto it = j.find(key);
  if (it == j.end() || it->is_null()) return;
  it->get_to(v);
}

template <class T>
void get(const json& j, const char* key, std::optional<T>& v) {
  auto it = j.find(key);
  if (it == j.end() || it->is_null()) {
    v.reset();
    return;
  }
  v = it->get<T>();
}

void get(const json& j, const char* key, json& v) {
  if (auto it = j.find(key); it != j.end()) v = *it;
}

template <class T>
void put(json& j, const char* key, const T& v) {
  j[key] = v;
}

template <class T>
void put(json& j, const char* key, const std::optional<T>& v) {
  j[key] = v ? json(*v) : json(nullptr);
}

// 필드 목록을 한 곳에만 적기 위해 to_json · from_json 이 같은 방문 함수를 쓴다.
struct Writer {
  json& j;
  template <class T>
  void operator()(const char* key, const T& v) const { put(j, key, v); }
};
struct Reader {
  const json& j;
  template <class T>
  void operator()(const char* key, T& v) const { get(j, key, v); }
};

template <class F>
void fields(MediaProfile& v, F&& f) {
  f("token", v.token);
  f("name", v.name);
  f("codec", v.codec);
  f("width", v.width);
  f("height", v.height);
  f("fps", v.fps);
  f("bitrate_kbps", v.bitrate_kbps);
  f("gov", v.gov);
  f("rtsp_uri", v.rtsp_uri);
  f("snapshot_uri", v.snapshot_uri);
}

template <class F>
void fields(RecordingSettings& v, F&& f) {
  f("mode", v.mode);
  f("schedule", v.schedule);
  f("segment_seconds", v.segment_seconds);
  f("pre_event_s", v.pre_event_s);
  f("post_event_s", v.post_event_s);
  f("retention_days", v.retention_days);
  f("cipher_suite", v.cipher_suite);
  f("dual_record", v.dual_record);
  f("event_storage", v.event_storage);
}

// password 는 따로 다룬다(비어 있으면 쓰지 않는다).
template <class F>
void fields(Camera& v, F&& f) {
  f("id", v.id);
  f("name", v.name);
  f("description", v.description);
  f("enabled", v.enabled);
  f("region_id", v.region_id);
  f("host", v.host);
  f("http_port", v.http_port);
  f("onvif_url", v.onvif_url);
  f("username", v.username);
  f("vendor", v.vendor);
  f("model", v.model);
  f("firmware", v.firmware);
  f("serial", v.serial);
  f("hardware_id", v.hardware_id);
  f("mac", v.mac);
  f("endpoint_ref", v.endpoint_ref);
  f("site_type", v.site_type);
  f("audio_policy", v.audio_policy);
  f("audio_basis", v.audio_basis);
  f("max_sessions", v.max_sessions);
  f("allow_basic_auth", v.allow_basic_auth);
  f("credential_hosts", v.credential_hosts);
  f("identity_state", v.identity_state);
  f("tls_trust", v.tls_trust);
  f("tls_fingerprint", v.tls_fingerprint);
  f("tls_ca_pem", v.tls_ca_pem);
  f("onvif_profiles", v.onvif_profiles);
  f("services", v.services);
  f("capabilities", v.capabilities);
  f("media_profiles", v.media_profiles);
  f("record_profile", v.record_profile);
  f("live_profile", v.live_profile);
  f("recording", v.recording);
  f("rtsp_transport", v.rtsp_transport);
  f("rtsp_cache", v.rtsp_cache);
  f("time_offset_ms", v.time_offset_ms);
  f("probe_state", v.probe_state);
  f("probed_us", v.probed_us);
  f("geo_lat", v.geo_lat);
  f("geo_lng", v.geo_lng);
  f("map_id", v.map_id);
  f("map_x", v.map_x);
  f("map_y", v.map_y);
  f("ptz_limits", v.ptz_limits);
  f("privacy_masks", v.privacy_masks);
  f("created_us", v.created_us);
  f("updated_us", v.updated_us);
  f("effective_perms", v.effective_perms);
  f("groups", v.groups);
}

template <class F>
void fields(Region& v, F&& f) {
  f("id", v.id);
  f("parent_id", v.parent_id);
  f("name", v.name);
  f("sort", v.sort);
  f("type", v.type);
}

template <class F>
void fields(Group& v, F&& f) {
  f("id", v.id);
  f("name", v.name);
  f("sort", v.sort);
  f("members", v.members);
  f("parent_id", v.parent_id);
}

template <class F>
void fields(CameraRule& v, F&& f) {
  f("scope", v.scope);
  f("target", v.target);
  f("allow", v.allow);
  f("deny", v.deny);
}

template <class F>
void fields(RoleProfile& v, F&& f) {
  f("id", v.id);
  f("name", v.name);
  f("builtin", v.builtin);
  f("global", v.global);
  f("camera_rules", v.camera_rules);
  f("playback_limit_hours", v.playback_limit_hours);
  f("event_media_hours", v.event_media_hours);
  f("ptz_priority", v.ptz_priority);
  f("session_limit", v.session_limit);
  f("allowed_ips", v.allowed_ips);
}

template <class F>
void fields(User& v, F&& f) {
  f("id", v.id);
  f("username", v.username);
  f("display_name", v.display_name);
  f("roles", v.roles);
  f("enabled", v.enabled);
  f("must_change_password", v.must_change_password);
}

template <class F>
void fields(ClusterNode& v, F&& f) {
  f("id", v.id);
  f("url", v.url);
  f("media", v.media);
  f("role", v.role);
}

template <class F>
void fields(ClusterInfo& v, F&& f) {
  f("nodes", v.nodes);
}

template <class F>
void fields(LoginRequest& v, F&& f) {
  f("user", v.user);
  f("password", v.password);
  f("force", v.force);
}

template <class F>
void fields(LoginSession& v, F&& f) {
  f("kind", v.kind);
  f("idle_s", v.idle_s);
  f("lock_mode", v.lock_mode);
  f("absolute_until_us", v.absolute_until_us);
}

template <class F>
void fields(SiteInfo& v, F&& f) {
  f("name", v.name);
}

template <class F>
void fields(LoginResponse& v, F&& f) {
  f("token", v.token);
  f("user", v.user);
  f("permissions", v.permissions);
  f("cluster", v.cluster);
  f("must_change_password", v.must_change_password);
  f("session", v.session);
  f("password_expired", v.password_expired);
  f("site", v.site);
}

template <class F>
void fields(Event& v, F&& f) {
  f("id", v.id);
  f("camera_id", v.camera_id);
  f("type", v.type);
  f("severity", v.severity);
  f("start_us", v.start_us);
  f("end_us", v.end_us);
  f("source", v.source);
  f("data", v.data);
  f("snapshot_path", v.snapshot_path);
  f("clip_path", v.clip_path);
  f("acked_by", v.acked_by);
  f("acked_us", v.acked_us);
}

template <class T>
void write(json& j, const T& v) {
  j = json::object();
  fields(const_cast<T&>(v), Writer{j});  // Writer 는 읽기만 한다
}

template <class T>
void read(const json& j, T& v) {
  v = T{};
  if (j.is_object()) fields(v, Reader{j});
}

}  // namespace

#define NVR_DTO_JSON(Type)                                    \
  void to_json(json& j, const Type& v) { write(j, v); }      \
  void from_json(const json& j, Type& v) { read(j, v); }

NVR_DTO_JSON(MediaProfile)
NVR_DTO_JSON(RecordingSettings)
NVR_DTO_JSON(Region)
NVR_DTO_JSON(Group)
NVR_DTO_JSON(CameraRule)
NVR_DTO_JSON(RoleProfile)
NVR_DTO_JSON(ClusterNode)
NVR_DTO_JSON(ClusterInfo)
NVR_DTO_JSON(LoginRequest)
NVR_DTO_JSON(LoginSession)
NVR_DTO_JSON(SiteInfo)
NVR_DTO_JSON(LoginResponse)
NVR_DTO_JSON(Event)

#undef NVR_DTO_JSON

void to_json(json& j, const Camera& v) {
  write(j, v);
  if (!v.password.empty()) j["password"] = v.password;
}

void from_json(const json& j, Camera& v) {
  read(j, v);
  if (j.is_object()) get(j, "password", v.password);
}

void to_json(json& j, const User& v) {
  write(j, v);
  if (!v.password.empty()) j["password"] = v.password;
}

void from_json(const json& j, User& v) {
  read(j, v);
  if (j.is_object()) get(j, "password", v.password);
}

json errorJson(const std::string& code, const std::string& message, const json& details) {
  json e{{"code", code}, {"message", message}};
  if (!details.is_null() && !details.empty()) e["details"] = details;
  return {{"error", std::move(e)}};
}

bool isErrorCode(std::string_view code) {
  return std::find(std::begin(kErrorCodes), std::end(kErrorCodes), code) != std::end(kErrorCodes);
}

}  // namespace nvr::dto
