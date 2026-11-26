#include "ingest/audio_policy.h"

#include <algorithm>
#include <cctype>
#include <initializer_list>
#include <string_view>

#include "db/repos.h"
#include "nvrcore/log.h"
#include "rtsp/camera_tls.h"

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

namespace {

// "scheme://authority/…" 의 authority 와 그 안의 호스트 위치. RTSP 수집(rtsp_client parseUrl)과 같이 자른다.
struct Authority {
  size_t begin = 0, end = 0;          // url 안의 authority
  size_t host_begin = 0, host_end = 0;  // url 안의 호스트(IPv6 괄호 안쪽)
  bool userinfo = false;
};

std::optional<Authority> authorityOf(const std::string& url) {
  const size_t sep = url.find("://");
  if (sep == std::string::npos || sep == 0) return std::nullopt;
  Authority a;
  a.begin = sep + 3;
  a.end = std::min(url.find('/', a.begin), url.size());
  const std::string_view auth(url.data() + a.begin, a.end - a.begin);
  // 호스트는 마지막 @ 뒤 — RTSP 수집(rtsp_client parseUrl)과 같이 자른다. 계정 부분의 ':' 를 포트로 세지 않는다.
  const size_t at = auth.rfind('@');
  a.userinfo = at != std::string_view::npos;
  const size_t off = a.userinfo ? at + 1 : 0;
  const std::string_view hp = auth.substr(off);
  if (!hp.empty() && hp.front() == '[') {
    const size_t close = hp.find(']');
    if (close == std::string_view::npos) return std::nullopt;
    a.host_begin = a.begin + off + 1;
    a.host_end = a.begin + off + close;
  } else {
    const size_t colon = hp.find(':');
    // 괄호 없는 IPv6 는 자르는 곳마다 호스트가 달라진다 — 받지 않는다.
    if (colon != std::string_view::npos && hp.find(':', colon + 1) != std::string_view::npos) return std::nullopt;
    a.host_begin = a.begin + off;
    a.host_end = a.begin + off + std::min(colon, hp.size());
  }
  if (a.host_begin == a.host_end) return std::nullopt;
  return a;
}

bool iequal(std::string_view a, std::string_view b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
         });
}

std::string_view bare(std::string_view host) {
  if (host.size() >= 2 && host.front() == '[' && host.back() == ']') return host.substr(1, host.size() - 2);
  return host;
}

}  // namespace

bool sameCameraHost(const std::string& url, const std::string& host) {
  auto a = authorityOf(url);
  if (!a || a->userinfo || host.empty()) return false;
  return iequal(std::string_view(url).substr(a->host_begin, a->host_end - a->host_begin), bare(host));
}

std::string replaceCameraHost(const std::string& url, const std::string& from, const std::string& to) {
  if (!sameCameraHost(url, from) || to.empty()) return url;
  auto a = authorityOf(url);
  std::string h(bare(to));
  // 괄호는 새 값이 IPv6 일 때만 — 옛 값의 괄호(IPv6 → IPv4 변경)를 남기지 않는다(정확성 재리뷰 n1).
  if (h.find(':') != std::string::npos) h = "[" + h + "]";
  const bool bracketed = a->host_begin > a->begin && url[a->host_begin - 1] == '[';
  const size_t from_pos = bracketed ? a->host_begin - 1 : a->host_begin;
  const size_t to_pos = bracketed ? a->host_end + 1 : a->host_end;
  return url.substr(0, from_pos) + h + url.substr(to_pos);
}

bool credentialHostAllowed(const std::string& url, const std::string& host, const std::vector<std::string>& allowed) {
  if (sameCameraHost(url, host)) return true;
  for (const auto& h : allowed)
    if (sameCameraHost(url, h)) return true;
  return false;
}

std::optional<CameraFieldError> normalizeCredentialHosts(dto::Camera& c) {
  std::vector<std::string> out;
  for (auto h : c.credential_hosts) {
    std::string v(bare(h));
    for (auto& ch : v) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const bool v6 = std::count(v.begin(), v.end(), ':') >= 2;
    if (v.empty() || v.find_first_of("/@?#[]\\ \t") != std::string::npos || (!v6 && v.find(':') != std::string::npos))
      return CameraFieldError{"bad_request", "credential_hosts 의 값은 호스트 이름이나 IP 다(스킴 · 포트 · 경로 · 계정 없이): " + h};
    if (iequal(v, bare(c.host)) || std::find(out.begin(), out.end(), v) != out.end()) continue;
    out.push_back(std::move(v));
  }
  if (out.size() > kMaxCredentialHosts) return CameraFieldError{"bad_request", "credential_hosts 가 너무 많다"};
  c.credential_hosts = std::move(out);
  return std::nullopt;
}

std::optional<CameraFieldError> checkCameraUriHosts(const dto::Camera& c) {
  auto bad = [&](const std::string& what, const std::string& url) {
    // 거절한 주소를 되돌려 줄 때 계정 부분(user:password@)은 가린다 — 응답 · 로그로 비밀이 나가지 않게.
    std::string shown = url;
    if (auto a = authorityOf(url); a && a->userinfo) {
      const size_t at = url.rfind('@', a->end);
      shown = url.substr(0, a->begin) + "***" + url.substr(at);
    }
    return CameraFieldError{"bad_request", "host_mismatch: " + what + " 의 호스트가 카메라 host(" + c.host +
                                               ")와 다르거나 계정이 들어 있다: " + shown};
  };
  auto ok = [&](const std::string& url) { return credentialHostAllowed(url, c.host, c.credential_hosts); };
  if (!c.onvif_url.empty() && !ok(c.onvif_url)) return bad("onvif_url", c.onvif_url);
  for (const auto& p : c.media_profiles) {
    if (!p.rtsp_uri.empty() && !ok(p.rtsp_uri))
      return bad("media_profiles[].rtsp_uri", p.rtsp_uri + " — host 를 바꾸면 rtsp_uri(media_profiles)도 같은 요청에서 고치거나, " +
                                                  "그 호스트를 credential_hosts(허용 목록)에 넣는다");
    if (!p.snapshot_uri.empty() && !ok(p.snapshot_uri)) return bad("media_profiles[].snapshot_uri", p.snapshot_uri);
  }
  if (c.services.is_object())
    for (const auto& [k, v] : c.services.items())
      if (v.is_string() && !v.get_ref<const std::string&>().empty() && !ok(v.get<std::string>()))
        return bad("services." + k, v.get<std::string>());
  return std::nullopt;
}

std::optional<CameraFieldError> checkCameraSecurity(const dto::Camera& c) {
  auto bad = [](std::string m) { return CameraFieldError{"bad_request", std::move(m)}; };
  if (!oneOf({"public", "non_public"}, c.site_type)) return bad("site_type 은 public 또는 non_public 이어야 한다");
  if (!oneOf({"disabled", "live_only", "live_and_record"}, c.audio_policy))
    return bad("audio_policy 는 disabled|live_only|live_and_record 중 하나여야 한다");
  if (!oneOf({"ok", "mismatch", "device_mismatch"}, c.identity_state))
    return bad("identity_state 는 ok · mismatch · device_mismatch 중 하나여야 한다");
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

std::vector<std::string> insecureTransports(const dto::Camera& c) {
  auto starts = [](const std::string& s, std::string_view p) {
    if (s.size() < p.size()) return false;
    for (size_t i = 0; i < p.size(); ++i)
      if (std::tolower(static_cast<unsigned char>(s[i])) != p[i]) return false;
    return true;
  };
  std::vector<std::string> out;
  if (starts(c.onvif_url, "http://")) out.push_back("onvif_http");
  if (std::any_of(c.media_profiles.begin(), c.media_profiles.end(),
                  [&](const dto::MediaProfile& p) { return starts(p.rtsp_uri, "rtsp://"); }))
    out.push_back("rtsp");
  return out;
}

std::optional<CameraFieldError> checkCameraTransport(dto::Camera& c, bool certified) {
  auto bad = [](std::string m) { return CameraFieldError{"bad_request", std::move(m)}; };
  if (!rtsp::validTrust(c.tls_trust)) return bad("tls_trust 는 pinned|ca|tofu 중 하나여야 한다");
  if (!c.tls_fingerprint.empty()) {
    c.tls_fingerprint = rtsp::normalizeFingerprint(c.tls_fingerprint);
    if (c.tls_fingerprint.empty()) return bad("tls_fingerprint 는 SHA-256 지문(hex 64자)이어야 한다");
  }
  if (c.tls_trust == "pinned" && c.tls_fingerprint.empty()) return bad("tls_trust 가 pinned 면 tls_fingerprint 가 필요하다");
  if (c.tls_trust == "ca" && !c.tls_ca_pem.empty()) {
    // PEM 이 아닌 글은 읽을 인증서가 없을 뿐 오류가 아니므로(OS 저장소로 넘어간다) 인증서 블록이 있는지 먼저 본다.
    if (c.tls_ca_pem.find("-----BEGIN CERTIFICATE-----") == std::string::npos)
      return bad("tls_ca_pem 은 CA 인증서 PEM 이어야 한다");
    try {
      rtsp::cameraTlsProvider({"ca", "", c.tls_ca_pem, {}});
    } catch (const std::exception&) {
      return bad("tls_ca_pem 은 CA 인증서 PEM 이어야 한다");
    }
  }
  if (certified) {
    auto insecure = insecureTransports(c);
    if (!insecure.empty()) {
      std::string what;
      for (const auto& i : insecure) what += (what.empty() ? "" : " · ") + i;
      return CameraFieldError{"camera_transport_insecure",
                              "인증 구성에서는 평문 전송(" + what + ") 카메라를 등록할 수 없다 — rtsps:// · https:// 가 필요하다"};
    }
  }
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
  // 신뢰 규칙 · 고정 지문 · CA 를 바꾼 것(V10). 지문을 지우면 다음 연결이 tofu 로 다시 배운다.
  if (b.tls_trust != after.tls_trust || b.tls_fingerprint != after.tls_fingerprint || b.tls_ca_pem != after.tls_ca_pem) {
    auth::AuditEvent e;
    e.action = "camera.tls_trust";
    e.category = "security";
    e.target = after.id;
    e.detail = {{"before", {{"trust", b.tls_trust}, {"fingerprint", b.tls_fingerprint}}},
                {"after", {{"trust", after.tls_trust}, {"fingerprint", after.tls_fingerprint}}},
                {"ca_changed", b.tls_ca_pem != after.tls_ca_pem}};
    out.push_back(std::move(e));
  }
  // 일반 구성의 평문 전송(인증 구성은 checkCameraTransport 가 막는다) — 새로 생긴 평문 전송이 있을 때 남긴다.
  const auto was = insecureTransports(b), now = insecureTransports(after);
  if (!now.empty() && was != now) {
    auth::AuditEvent e;
    e.action = "camera.insecure_transport";
    e.category = "security";
    e.target = after.id;
    e.detail = {{"transports", now}};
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
    if (e.action == "camera.insecure_transport")
      nvr::log::json({{"level", "warn"},
                      {"cam", e.target},
                      {"event", "camera.insecure_transport"},
                      {"transports", e.detail["transports"]},
                      {"msg", "카메라 구간이 평문이다 — 인증 구성에서는 등록이 거부된다(rtsps:// · https:// 권장)"}});
    e.user_id = user_id;
    e.username = username;
    e.ip = ip;
    audit.write(e);
  }
}

void storeLearnedFingerprint(db::Database& db, const std::string& camera_id, const std::string& fingerprint) {
  db::CameraRepo repo(db);
  // 다른 채널 · 다른 연결이 먼저 배웠으면 그 값을 둔다(같은 카메라 인증서다 — 다르면 다음 연결이 거부한다).
  if (auto cam = repo.get(camera_id); cam && cam->tls_trust == "tofu" && cam->tls_fingerprint.empty())
    repo.updateFields(camera_id, {{"tls_fingerprint", fingerprint}});
  nvr::log::json({{"event", "camera.tls_tofu"}, {"cam", camera_id}, {"fingerprint", fingerprint}});
}

bool recordIdentityMismatch(db::Database& db, auth::AuditLog* audit, const std::string& camera_id,
                            const std::string& channel, const std::string& peer_fingerprint) {
  db::CameraRepo repo(db);
  auto cam = repo.get(camera_id);
  if (!cam) return false;
  nvr::log::json({{"level", "warn"}, {"event", "camera.identity_mismatch"}, {"cam", camera_id}, {"ch", channel},
                  {"trust", cam->tls_trust}, {"expected", cam->tls_fingerprint}, {"got", peer_fingerprint}});
  // 이미 관리자 확인을 기다린다. 장치 지문 불일치(device_mismatch)를 TLS 불일치로 덮어 자격 증명 중지가 풀리지 않게 한다.
  if (cam->identity_state != "ok") return false;
  repo.updateFields(camera_id, {{"identity_state", "mismatch"}});
  if (audit) {
    auth::AuditEvent e;
    e.action = "camera.identity_mismatch";
    e.category = "security";
    e.target = camera_id;
    e.result = "denied";
    e.reason = "tls_" + cam->tls_trust;
    e.detail = {{"channel", channel}, {"trust", cam->tls_trust}, {"expected", cam->tls_fingerprint}, {"got", peer_fingerprint}};
    audit->write(e);
  }
  return true;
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
