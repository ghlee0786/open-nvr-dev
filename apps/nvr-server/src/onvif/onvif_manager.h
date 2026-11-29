#pragma once
// 카메라 기능 조사를 돌리고 결과를 cameras 에 저장한다(PRD R5.2). 재시작 때는 조사하지 않은 카메라만 조사한다.
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

#include "api/api_server.h"
#include "common/common/interfaces.h"
#include "db/database.h"
#include "nvrstore/event_index.h"
#include "onvif/camera_scope.h"
#include "onvif/discovery.h"
#include "onvif/identity_check.h"
#include "onvif/probe.h"
#include "onvif/pullpoint.h"
#include "onvif/soap.h"

namespace nvr::server::auth {
class AuditLog;
struct AuditEvent;
}

namespace nvr::server::onvif {

class OnvifManager {
 public:
  // secrets 가 없거나 비밀번호를 풀지 못하면 빈 비밀번호로 조사한다. discovery 는 discover 가 Probe 를 보낼 곳(설정 onvif.discovery).
  OnvifManager(db::Database& db, ISecretBox* secrets, DiscoveryOptions discovery = {});
  // 돌고 있는 조사가 끝날 때까지 기다린다.
  ~OnvifManager();
  OnvifManager(const OnvifManager&) = delete;
  OnvifManager& operator=(const OnvifManager&) = delete;

  // 조사하고 CameraRepo::updateFields 로 저장한다. 결과는 probeDevice 와 같다. 카메라가 없으면 std::out_of_range.
  // 장치 지문(R15): 저장된 EPR · 시리얼 · HW ID · MAC 과 다르면 결과를 저장하지 않고 identity_state=mismatch ·
  // 감사 · 이벤트 camera.identity_mismatch(걸린 구독도 놓는다). identity_state 가 mismatch 인 카메라에는 관리자가 확인할 때까지 자격 증명을 보내지 않는다.
  // 카메라가 알린 주소의 호스트가 다르면(uri_rejected) 감사 camera.uri_rejected.
  nlohmann::json probeCamera(const std::string& id);
  // 별도 스레드에서 probeCamera. 이미 그 카메라를 조사 중이면 아무것도 하지 않는다.
  void probeAsync(const std::string& id);
  // {"camera_id","state":"idle|running|done","steps"?,"probe_state","probed_us"?,"error"?}
  // 이 프로세스에서 조사한 적이 없으면 DB 의 probe_state 로 답한다(state 는 probe_state 가 있으면 done, 없으면 idle).
  nlohmann::json probeProgress(const std::string& id);
  // onvif_url 이 있고 probe_state 가 빈 카메라만 probeAsync 한다. 처음 부를 때 1시간 주기 시각 측정(refreshTimeOffsets)과
  // PullPoint 구독 맞춤(reconcileSubscriptions)도 띄운다.
  void startupCheck();

  // 카메라 시각 오차를 인증 없는 GetSystemDateAndTime 으로 재어(왕복 시간의 절반을 반영) cameras.time_offset_ms 에 둔다.
  // WS-Security Created 용이고 녹화 시각에는 쓰지 않는다(R5.2 · R2.4). 등록(조사) 때 · 1시간마다 · SOAP 인증이 거절됐을 때 부른다.
  // 응답이 없으면 nullopt(값은 그대로). 카메라가 없으면 std::out_of_range.
  std::optional<int64_t> measureTimeOffset(const std::string& id);
  // onvif_url 이 있는 카메라 중 1시간 넘게 재지 않은 것을 잰다.
  void refreshTimeOffsets();
  // cameras.rtsp_cache 의 채널마다 sdp 를 지운다 — 다음 RTSP 연결은 DESCRIBE 부터(R3.4-1 캐시 무효화). 재조사 뒤에 스스로
  // 부르고, 인코더 · 프로파일 설정(Set*Configuration)을 바꾼 뒤에도 부른다. 수집 쪽은 다음 reconcile 때 메모리 캐시에서도 지운다.
  void invalidateSdp(const std::string& id);
  // device_url 과 호스트 · 포트가 같은 장치로 등록된 카메라마다 invalidateSdp(POST /discovery/encoder 성공 뒤).
  void invalidateSdpForDevice(const std::string& device_url);
  // 그 장치 주소(host · port)로 등록된 첫 카메라 id. 없으면 빈 문자열.
  std::string cameraForDevice(const std::string& device_url);

  // 계약 밖 — WS-Discovery 결과(DiscoveredDevice JSON)에 같은 EPR 또는 host 로 등록된 카메라 id 를 "camera_id" 로 붙인다.
  // 응답을 보낸 주소와 호스트가 다른 XAddrs 는 버리고 "xaddrs_rejected" 에 남긴다(R15 — 조용히 고쳐 쓰지 않는다).
  // nic 이 비지 않으면 그 서버 NIC(listNics 의 이름)으로 보낸다 — 모르는 이름이면 std::invalid_argument.
  nlohmann::json discover(int timeout_ms, const std::string& nic = {});

  // 카메라 검색 범위(R15). 정해 두면 POST /discovery/probe 의 대상이 범위 밖일 때 400 out_of_camera_subnet.
  // nullptr(기본)이면 검사하지 않는다. registerRoutes 전에 부른다.
  void setCameraScope(const CameraScope* scope) { scope_ = scope; }
  const CameraScope* cameraScope() const { return scope_; }
  db::Database& database() { return db_; }
  // 등록된 카메라의 인증 없는 EPR 조회(조사 전 장치 지문 대조). 기본은 카메라 host:3702 로 유니캐스트 WS-Discovery Probe
  // (IPv4 만). 계약 밖(시험용) — 시험이 바꾼다.
  using EprLookup = std::function<std::optional<std::string>(const nvr::dto::Camera&)>;
  void setEprLookup(EprLookup f) { epr_lookup_ = std::move(f); }
  // 감사 · 거부 기록(discovery.scan · discovery.probe 등). audit 이 없으면 남기지 않는다.
  void audit(auth::AuditEvent e);
  // 재연결 앞 인증 없는 장치 대조(R15 ③ · P3a) — RTSP(수집) · PullPoint 가 자격 증명을 보내기 전에 부른다. 저장된 EPR · MAC 과
  // 다르면 identity_state=device_mismatch · 이벤트 · 감사 camera.identity_mismatch(조사 경로와 같은 처리)를 남기고 false.
  // 얻지 못하면 true 이고 카메라마다 1시간에 한 번 이벤트 camera.identity_unverified. 성공한 대조는 5분 캐시. 조회는 네트워크라
  // 호출 스레드를 길어야 1.5초 막는다 — 수집 io 스레드에서 부르지 않는다.
  bool preConnectCheck(const std::string& id) { return preConnectVerdict(id) == PreCheck::Ok; }
  // 위와 같되 대조를 하지 못한 경우(DB 읽기 · 판정 예외)를 Retry 로 나눈다(PullPoint 는 물러났다 다시 묻는다).
  PreCheck preConnectVerdict(const std::string& id);
  // 계약 밖(시험용) — 대조의 조회 · 시계를 바꾼다.
  void setIdentityGateOptions(IdentityGate::Options o) { gate_ = std::make_unique<IdentityGate>(std::move(o)); }
  // 걸려 있는 PullPoint 구독을 Unsubscribe 없이 놓는다(장치 지문 불일치 — 자격 증명을 보내지 않는다, R15).
  void abandonSubscriber(const std::string& id);

  // ---- PullPoint 이벤트 구독(R5.4) — startupCheck 가 띄우고 소멸자가 모두 Unsubscribe 한다 ----
  // 이 노드가 녹화 임대를 가졌는지(Active). 기본은 항상 true(단일 구성). H1 이 holdsLease 를 잇는다.
  void setLeaseHolder(std::function<bool()> holds);
  // 이 노드가 녹화하는 카메라인지. 기본은 enabled 카메라 전부(사용 안 함 카메라는 이것과 무관하게 구독하지 않는다).
  void setRecordingFilter(std::function<bool(const std::string& camera_id)> records);
  // 받은 알림(type "onvif.notification")과 camera.event_unavailable. 기본(빈 함수)은 로그만 남긴다.
  void setEventSink(PullPointSubscriber::EventFn sink);
  // 구독 맞춤 · 모든 PullPoint 구독기를 멈추고(합류) 이벤트 싱크를 뗀다 — 이 뒤로 싱크가 불리지 않는다. 서버 종료 때 싱크가
  // 잡은 객체(이벤트 스냅샷 받기 등)보다 먼저 부른다(리뷰2 88be M1). 소멸자도 부른다.
  void stopPullPoints();
  // 카메라 구간 보안(V10): certified(product.profile=certified)면 WS-Security 는 https 에서만 · HTTP Digest 는 SHA-256 만.
  // https 서버 인증서가 신뢰 규칙에 맞지 않으면 identity_state=mismatch · 감사 camera.identity_mismatch(audit 이 있으면).
  // startupCheck 전에 부른다.
  void setSecurity(bool certified, auth::AuditLog* audit);
  // 등록 전 조사(POST /discovery/probe)의 카메라 구간 보안 — 저장된 신뢰 규칙이 없으므로 인증 구성 여부만 싣는다.
  SoapSecurity probeSecurity() const;
  // 시험이 주기를 줄인다. startupCheck 전에 부른다.
  void setPullPointOptions(PullPointOptions opts);
  // lease 를 가졌으면 enabled · 녹화 대상 · capabilities.events.ws_pullpoint · services.events 가 있는 카메라를 구독하고
  // 나머지는 멈춘다(Unsubscribe). lease 가 없으면 모두 멈춘다. startupCheck 뒤 reconcile_interval 마다 스스로 부른다.
  void reconcileSubscriptions();
  // 카메라의 구독 상태(PullPointSubscriber::status). 구독기가 없으면 {"state":"idle"}. 진단 화면용.
  nlohmann::json eventStatus(const std::string& id);
  // 카메라 JPEG(snapshot_uri — live_profile · record_profile · 나머지 순, R6 이벤트 스냅샷)을 카메라 계정 · 신뢰 규칙 ·
  // 대역 검사로 받는다(SoapClient::getBytes). 주소가 없거나 실패하면 ok=false.
  HttpBytes fetchSnapshot(const nvr::dto::Camera& c, size_t max_bytes, int timeout_ms);
  // 카메라 PTZ 서비스(services.ptz)로 SOAP 동작을 보낸다(S22 P2 — 카메라 계정 · 신뢰 규칙 · 시각 오차). 성공이면 빈 글자,
  // 아니면 까닭: no_ptz_service · untrusted(장치 지문 불일치 · 자격 증명을 보낼 수 없는 호스트) · fault · unreachable ·
  // no_home_position(Fault subcode ter:NoHomePosition — 카메라에 홈 위치가 정해지지 않았다).
  // 실패는 서버 로그 onvif.call_failed{camera_id, service, op, reason, http_status, error, fault_code · fault_subcode · fault_reason}.
  std::string ptzCall(const nvr::dto::Camera& c, const std::string& body_xml);
  // ptz_limits 의 팬 · 틸트 범위를 카메라 PTZ 설정에 써 넣는다(S22 P3b · 리뷰 t17t F1 · F2 — 카메라에 영구 저장된다):
  // ① 이동에 쓰는 프로파일(record_profile, 없으면 live_profile)에 묶인 PTZ 설정 token(Media1 GetProfile, 없으면 Media2 GetProfiles)
  // ② GetConfigurationOptions 의 도 단위 공간(SphericalPositionSpaceDegrees)과 그 범위 ③ GetConfiguration 으로 받은 설정을 그대로
  // 두고 PanTiltLimits 만 그 공간 · 범위(도, 카메라 범위로 자름)로 바꿔 SetConfiguration(ForcePersistence). 성공하면
  // capabilities.ptz.limits_applied = {pan, tilt}, 아니면 지운다. 성공이면 빈 글자, 아니면 까닭(no_profile_configuration ·
  // no_degrees_space · bad_configuration · 보내기 까닭).
  std::string pushPtzLimits(const nvr::dto::Camera& c);

 private:
  std::string password(const std::string& id);  // 풀지 못하면 ""
  // 카메라 서비스(services 의 이름 — ptz · media · media2)로 SOAP 을 보낸다(ptzCall 의 몸통). reply 가 있으면 응답 본문을 담는다
  std::string serviceSoap(const nvr::dto::Camera& c, const std::string& service, const std::string& body_xml, std::string* reply);
  // 카메라의 tls_* 로 SoapSecurity 를 만든다(tofu 학습 · 지문 거부를 cameras 에 남긴다).
  SoapSecurity securityFor(const nvr::dto::Camera& c);
  // cameras.capabilities.events.last_subscription 을 바꾼다(null 이면 지운다).
  void saveSubscription(const std::string& id, const nlohmann::json& sub);
  void stopSubscribers(std::map<std::string, std::unique_ptr<PullPointSubscriber>> subs);
  // 장치 지문 불일치 처리(조사 · 재연결 앞 대조) — identity_state · 감사 · 이벤트. abandon 이면 PullPoint 구독도 놓는다(구독기
  // 스레드 안에서 부를 때는 false — 그 구독기는 스스로 멈춘다).
  void markIdentityMismatch(const nvr::dto::Camera& cam, const nlohmann::json& m, bool abandon);
  void emitEvent(const nvr::dto::Event& ev);

  db::Database& db_;
  ISecretBox* secrets_;
  bool certified_ = false;
  auth::AuditLog* audit_ = nullptr;
  const CameraScope* scope_ = nullptr;
  EprLookup epr_lookup_;
  std::unique_ptr<IdentityGate> gate_ = std::make_unique<IdentityGate>();
  const DiscoveryOptions discovery_;
  std::mutex mu_;
  std::map<std::string, nlohmann::json> progress_;
  std::map<std::string, std::jthread> workers_;
  std::map<std::string, std::chrono::steady_clock::time_point> offset_checked_;  // 마지막 시각 측정

  std::mutex caps_mu_;  // capabilities 읽고-고쳐-쓰기(조사 저장 · 구독 주소 저장)를 줄 세운다
  std::mutex pp_mu_;    // 아래 PullPoint 상태
  std::function<bool()> lease_holder_;
  std::function<bool(const std::string&)> recording_filter_;
  PullPointSubscriber::EventFn event_sink_;
  PullPointOptions pp_opts_;
  std::map<std::string, std::unique_ptr<PullPointSubscriber>> subscribers_;
  std::map<std::string, std::string> subscriber_keys_;  // 구독 대상이 바뀌었는지(주소 · 자격 증명)
  std::mutex reconcile_mu_;  // reconcileSubscriptions 를 한 번에 하나만

  std::jthread reconciler_;
  std::jthread refresher_;  // 마지막에 선언 — 먼저 멈춘다
};

// 제조사 기본 계정(admin/12345 · admin/admin · root/pass …)인가 — 카메라 보안 점검의 「기본 비밀번호 의심」(PRD 놓치기 쉬운 기능).
bool isVendorDefaultCredential(const std::string& username, const std::string& password);

// 서버 조립의 PullPoint 배선(R5.4): holds(이 노드가 임대를 가진 Active 인가)가 참일 때만 · 녹화 대상(사용 ·
// recording.mode 가 off 아님) 카메라만 구독하고, 받은 알림과 camera.event_unavailable 을 events 에 넣는다(GET /events).
// startupCheck 전에 부른다.
// after_insert: 이벤트를 events.db 에 둔 뒤 부른다(이벤트 스냅샷 받기, R6) — 비면 부르지 않는다.
void wirePullPoint(OnvifManager& mgr, db::Database& db, nvr::store::EventIndex& events, std::function<bool()> holds,
                   std::function<void(const nvr::dto::Event&)> after_insert = {});

// POST /api/v1/discovery/scan · GET /api/v1/discovery/:scan_id · POST /api/v1/discovery/probe(camera.discover — 대상은
// 카메라 검색 범위 안 · 사용자당 동시 2, 감사 discovery.scan · discovery.probe),
// POST · GET /api/v1/cameras/:id/probe(camera.manage)
void registerRoutes(api::ApiServer& api, OnvifManager& mgr);

}  // namespace nvr::server::onvif
