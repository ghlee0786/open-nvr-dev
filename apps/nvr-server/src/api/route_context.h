#pragma once
// REST 라우트 파일(api/routes_*.cpp)이 함께 받는 의존과 공용 도우미.
// server.cpp 가 지금 있는 서비스로 채우고, 아직 만들지 않았거나 이 구성에 없는 서비스는 nullptr 이다 — 라우트는
// 필요한 포인터가 nullptr 이면 그 기능을 빼고 동작한다. 등록 함수는 RouteContext 를 참조로 붙잡으므로 RouteContext 는
// ApiServer 가 멈출 때까지 살아 있어야 한다. 등록 함수 안에서 만든 서비스를 포인터에 넣으면 뒤에 등록하는 라우트가 본다.
// 여기서 전방 선언한 형은 정의할 때 같은 이름공간 · class 로 둔다.
#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "api/api_server.h"
#include "auth/audit_log.h"
#include "auth/auth_service.h"
#include "auth/permissions.h"
#include "common/common/interfaces.h"
#include "db/database.h"
#include "nvrcore/dto.h"
#include "nvrcore/uuid.h"

namespace nvr::store {
class KeyStore;
class KeyRing;
class RecIndex;
class EventIndex;
}  // namespace nvr::store
namespace nvr::tls {
class CertStore;
}
namespace nvr::integrity {
class IntegrityService;
}
namespace nvr::server {
namespace api {
class VolumeSpace;
}
namespace app {
struct Config;
}
namespace clock {
class ClockMonitor;
}
namespace config_backup {
class ConfigBackup;
}
namespace cluster {
class ClusterService;
}
namespace exports {
class ExportRunner;
}
namespace ingest {
class CameraSessionManager;
}
namespace integrity {
class IntegrityMonitor;
}
namespace live {
class LiveHub;
}
namespace media {
class MediaServer;
struct ITicketKeys;
}
namespace net {
class NetFilter;
}
namespace onvif {
class OnvifManager;
class CameraScope;
}
namespace selftest {
class SelfTestRegistry;
}
namespace record {
class Recorder;
class StorageManager;
}  // namespace record
}  // namespace nvr::server

namespace nvr::server::api {

class SseHub;
class AlarmStore;
class WebhookSender;

// 형 이름을 모두 한정해 적는다 — 멤버 이름(clock · cluster …)이 이름공간 이름과 같아 GCC 가 "changes meaning" 으로
// 거절하지 않게.
struct RouteContext {
  nvr::server::db::Database* db = nullptr;
  nvr::server::auth::AuthService* auth = nullptr;
  nvr::server::auth::PermissionEvaluator* perms = nullptr;
  nvr::server::auth::AuditLog* audit = nullptr;
  nvr::server::ISecretBox* secrets = nullptr;  // 카메라 비밀번호를 "nvr-cred|<id>" 로 감싼다
  // 이벤트 규칙 webhook 보내기(api/webhook.h). nullptr 이면 POST /event-rules/test real 의 webhook 은 not_available.
  nvr::server::api::WebhookSender* webhooks = nullptr;
  nvr::server::cluster::ClusterService* cluster = nullptr;  // nullptr 이면 단일 노드(로그인 응답의 노드 목록은 자기 하나)
  nvr::server::media::MediaServer* media = nullptr;
  nvr::server::ingest::CameraSessionManager* sessions = nullptr;
  nvr::server::live::LiveHub* live = nullptr;
  nvr::server::onvif::OnvifManager* onvif = nullptr;
  // 카메라 검색 범위(R15, onvif/camera_scope.h). nullptr 이면 카메라 등록 · 주소 변경의 대역 검사를 하지 않는다.
  const nvr::server::onvif::CameraScope* camera_scope = nullptr;
  const nvr::server::app::Config* config = nullptr;

  nvr::store::KeyStore* keys = nullptr;
  nvr::store::KeyRing* keyring = nullptr;
  nvr::store::RecIndex* recindex = nullptr;
  // 노드 부하 표본(app/node_load.h NodeLoadMeter::sample — {cpu_pct, …}). 비면 health cpu 는 null.
  std::function<nlohmann::json()> node_load;
  // 볼륨 공간 캐시(api/volume_space.h — 작업 스레드가 잰다). nullptr 이면 health volumes[] 의 공간은 null.
  const nvr::server::api::VolumeSpace* volume_space = nullptr;
  nvr::store::EventIndex* events = nullptr;
  // 이벤트 스냅샷(R6 — 카메라 JPEG, 없으면 IDR 원본을 클립 DEK 로 암호화해 둔 것)을 복호화해 돌려준다. 없으면 nullopt.
  // 스냅샷을 쓰는 쪽(이벤트 클립 기록)이 아직 없어 서버는 비워 둔다 — 그동안 GET /events/{id}/snapshot 은 404 no_snapshot.
  struct EventSnapshot {
    std::vector<uint8_t> data;
    std::string content_type = "image/jpeg";
  };
  std::function<std::optional<EventSnapshot>(const nvr::dto::Event&)> event_snapshots;
  // 그 사용자의 열린 영상 스트림(MediaServer::userStreams — api 는 media 를 링크하지 않아 함수로 받는다). 없으면 빈 목록.
  std::function<nlohmann::json(const std::string& user_id)> user_streams;
  nvr::server::record::Recorder* recorder = nullptr;
  nvr::server::record::StorageManager* storage = nullptr;
  nvr::tls::CertStore* certs = nullptr;
  nvr::server::api::SseHub* sse = nullptr;
  // 알람 저장소(S16) — 없으면 GET /alarms 는 빈 목록 · 처리는 404
  nvr::server::api::AlarmStore* alarms = nullptr;
  nvr::server::clock::ClockMonitor* clock = nullptr;
  nvr::integrity::IntegrityService* integrity = nullptr;
  // 시동 · 하루 1회 · 관리자 요청 무결성 상태(routes_integrity.cpp). nullptr 이면 무결성 라우트가 404 다.
  nvr::server::integrity::IntegrityMonitor* integrity_monitor = nullptr;
  nvr::server::exports::ExportRunner* exports = nullptr;
  // 접속 허용 · 차단 목록(V6, routes_netfilter.cpp) · 설정 백업 · 복원(V7, routes_config_backup.cpp). nullptr 이면 그 라우트가 404 다.
  nvr::server::net::NetFilter* netfilter = nullptr;
  nvr::server::config_backup::ConfigBackup* config_backup = nullptr;
  // 자체시험 모음(V8, routes_system.cpp). nullptr 이면 POST /system/selftest 가 404 다.
  nvr::server::selftest::SelfTestRegistry* selftest = nullptr;
  // 묶음 미디어 주소(POST /media-endpoints, routes_media_endpoints.cpp) — 티켓 키 · 자기 Media 주소 · 노드 id.
  // tickets 가 nullptr 이면 그 라우트가 404 다. node_id 는 TLS 상태(routes_tls.cpp)도 쓴다.
  nvr::server::media::ITicketKeys* tickets = nullptr;
  std::string media_url;
  std::function<std::string(const httplib::Request&)> media_url_for;  // 있으면 media_url 대신 요청마다 정한다
  std::string node_id;
};

// ---- 라우트 파일이 함께 쓰는 도우미 ----

inline nlohmann::json body(const httplib::Request& req) {
  return req.body.empty() ? nlohmann::json::object() : nlohmann::json::parse(req.body);
}

// 본문의 키로 저장된 값을 덮는다(PUT 이 일부 필드만 보내도 조사 결과 등 나머지를 지우지 않게).
template <class T>
T merged(const T& existing, const nlohmann::json& patch) {
  nlohmann::json j = existing;
  if (patch.is_object()) j.update(patch);
  return j.get<T>();
}

inline bool contains(const std::vector<std::string>& v, const std::string& s) {
  return std::find(v.begin(), v.end(), s) != v.end();
}

inline std::string newId() { return nvr::Uuid::generate().str(); }

inline void ok(httplib::Response& res) { sendJson(res, 200, {{"ok", true}}); }

inline void auditWrite(const RouteContext& d, const auth::Principal& p, const httplib::Request& req,
                       const std::string& action, const std::string& target, const std::string& detail = {}) {
  d.audit->write(p.user_id, p.username, action, target, detail, req.remote_addr);
}

}  // namespace nvr::server::api
