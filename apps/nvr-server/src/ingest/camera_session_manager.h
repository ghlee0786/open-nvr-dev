#pragma once
// 카메라 세션 관리자(PRD R3.1 · R3.3 · R3.4-1 · R3.4-5, 계약 7). 카메라마다 녹화 채널(main, stream 0)과
// 라이브 채널(sub, stream 1)을 따로 두고, 재연결 · 백오프 · 단계 로그 · diagnostics 를 맡는다.
// 스트림 사다리의 다른 단계(stream 2 이상 = media_profiles[stream-2])도 시청자가 있으면 라이브 채널처럼 연다.
#include <atomic>
#include <cstdint>
#include <functional>
#include <optional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>
#include <nlohmann/json.hpp>

#include "common/common/interfaces.h"
#include "db/database.h"
#include "nvrstore/recindex.h"

namespace nvr::server::auth {
class AuditLog;
struct AuditEvent;
}

namespace nvr::server::ingest {

struct IngestOptions {
  ISecretBox* secrets = nullptr;  // 카메라 비밀번호(password_enc, AAD "nvr-cred|<id>")를 푼다. 없으면 비밀번호 없이 붙는다.
  int live_linger_s = 30;         // 라이브 채널: 마지막 release 뒤 닫기까지
  // SHA-256 소문자 hex(RTSP Digest SHA-256). 비면 kc_sha256 으로 채운다.
  std::function<std::string(std::string_view)> sha256_hex;
  // 계약 밖(시험용) — 재연결 백오프 · 인증 실패 대기에 곱한다. 1 이면 PRD 값(1·2·4·8·16·30초, 5분).
  double backoff_scale = 1.0;
  // product.profile=certified(V10): 평문 rtsp:// 는 연결하지 않고, RTSP 인증은 Digest SHA-256 만 받는다.
  // 일반 구성은 Digest MD5 를 받되 경고 로그 · 감사 camera.weak_auth 를 남긴다(카메라마다 프로세스에서 한 번).
  bool certified = false;
  // 이름 host 의 풀린 주소 검사(카메라 검색 범위 · 서버 자신의 주소, R15) — rtsp::RtspOptions::check_address 로 넘긴다.
  std::function<std::optional<std::string>(const std::string& ip)> check_address;
  // 재연결 앞 인증 없는 장치 대조(R15 ③ · P3a, OnvifManager::preConnectCheck). 자격 증명을 보내는 연결 시도마다 별도 스레드에서
  // 부르고(네트워크 — io 스레드를 막지 않는다) 결과를 보고 연다. false 면 그 시도를 멈추고 카메라 설정을 다시 읽는다
  // (device_mismatch 면 자격 증명 없이). 비면 대조하지 않는다.
  std::function<bool(const std::string& camera_id)> pre_connect_check;
  // 녹화 채널이 세션 한도로 거절될 때 1초 간격 재시도를 이어 가는 길이(카메라 Session timeout 기본 60초, R7.6 예외). 지나면 보통
  // 백오프로 돌아가고 camera.record_session_limit 이벤트를 남긴다.
  int64_t session_limit_retry_window_ms = 60'000;
};

class CameraSessionManager : public ILiveChannelControl {
 public:
  // events 가 nullptr 이면 이벤트(camera.online · offline · auth_failed)를 남기지 않는다.
  CameraSessionManager(db::Database& db, nvr::store::EventIndex* events, IngestOptions opts);
  // 서버 조립이 EventIndex 를 따로 열 때까지: index 옆 events.db(RecIndex::events)를 쓴다.
  CameraSessionManager(db::Database& db, nvr::store::RecIndex* index, IngestOptions opts)
      : CameraSessionManager(db, index ? &index->events() : nullptr, std::move(opts)) {}
  ~CameraSessionManager() override;  // stop
  CameraSessionManager(const CameraSessionManager&) = delete;
  CameraSessionManager& operator=(const CameraSessionManager&) = delete;

  // sink 호출은 수집 io 스레드에서 온다 — 오래 막지 않는다(녹화 경로).
  // records 는 녹화기(Recorder) — 카메라 audio_policy 가 live_and_record 가 아니면 오디오 프레임을 받지 않는다(R8.10).
  void addSink(IFrameSink* sink, bool records = false);
  // 수집 경로의 감사(카메라 보안 이벤트)를 남길 곳. nullptr 이면 남기지 않는다.
  void setAudit(auth::AuditLog* audit);
  // false 면 dual_record 카메라만 녹화 채널을 연다(Standby — R7.5 이중 녹화). start 뒤에 바꾸면 곧바로 reconcile 한다.
  // reason 은 허락된 녹화의 까닭(녹화 위치 표 reason — active · switchover · failover · fenced · force, 전이 사유는 H5 가 넘긴다).
  void setRecordingAllowed(bool allowed, std::string reason = "active");
  // 지금 녹화하려는 카메라와 그 까닭(허락되면 setRecordingAllowed 의 reason, 아니면 dual_record 카메라만 "dual") — 녹화 위치 표(R7.5)
  std::vector<std::pair<std::string, std::string>> recordingCameras();
  // 녹화가 허락되지 않아도 녹화 채널을 계속 열 카메라(make-before-break 넘겨주기 — RecordingHandover, reason handover).
  // 바뀌면 곧바로 reconcile 한다.
  void setRecordingKeep(std::set<std::string> cameras);
  // 녹화 채널(stream 0)이 실제로 받고 있는(STREAMING) 녹화 카메라 — 하트비트 recording_digest(R7.3).
  std::set<std::string> recordingDigest() const;
  // 녹화 채널(stream 0)이 세션 한도로 거절돼 아직 붙지 못한 녹화 카메라 — 하트비트 record_blocked(H5-4). 붙으면 빠진다.
  std::set<std::string> recordBlocked() const;
  // cameras 를 읽어 녹화 채널을 열고 닫는다. URL · 계정 · 전송 방식이 바뀐 채널은 다시 연다.
  void reconcile();
  // 카메라의 캐시 SDP 를 지운다(메모리 · cameras.rtsp_cache) — 다음 연결은 fast_start 하지 않고 DESCRIBE 부터(R3.4-1).
  // 프로파일 · 인코더 설정을 바꾼 뒤(Set*Configuration) · 재조사 · 펌웨어 변경 뒤에 부른다.
  void invalidateSdp(const std::string& camera_id);
  void start();
  void stop();
  // {"camera_id","channels":{"record":{…},"live":{…}}}. 카메라가 DB 에도 메모리에도 없으면 null.
  nlohmann::json diagnostics(const std::string& camera_id);
  // health camera_states 의 카메라 상태(SSE camera_state 이름 — PRD REST 표 /system/health): 채널 하나라도 받는 중이면 online,
  // 연결을 열지 않았으면(시작 전 · 녹화 끔 · 시청 없음 · 모르는 카메라) idle, 그 밖은 마지막 실패로 — auth 는 auth_failed,
  // unsupported · basic_only 는 unsupported, 나머지(네트워크 · 시간 초과 · 아직 첫 시도 중 …)는 offline.
  std::string cameraState(const std::string& camera_id) const;
  // 이 노드가 카메라별로 받고 있는 RTSP 세션 수 {camera_id: n} — 하트비트 camera_sessions(R20.2).
  nlohmann::json sessionCounts() const;
  // 이중화 상태 화면의 노드 수(S14): {cameras: 녹화 채널(stream 0)이 붙은 카메라 수, live_relay: 라이브 채널(stream 1 이상)이
  // 붙은 카메라 수}.
  nlohmann::json channelCounts() const;
  // 카메라에서 받은 프레임 바이트 누적(노드 부하 rx_mbps — S14b).
  int64_t rxBytes() const { return rx_bytes_; }
  // 다른 노드가 그 카메라에 연 세션 수(하트비트 합, max_age_us 안에 받은 피어만). 세션 한도 실측에 더한다(R20.2).
  // start 전에 정한다. 없으면 0(단일 구성).
  void setPeerSessions(std::function<int(const std::string& camera_id, int64_t max_age_us)> f) { peer_sessions_ = std::move(f); }
  // 녹화 채널이 세션 한도로 거절되면 이 노드의 그 카메라 라이브 단계(stream ≥ 1)마다 부른다 — 시청자를 녹화 채널 팬아웃으로
  // 옮긴다(LiveHub::moveSubscribers, R20.2). 그 뒤 시청자가 없는 단계는 머무름 없이 닫는다. start 전에 정한다.
  void setLivePreempt(std::function<void(const std::string& camera_id, int stream)> f) { live_preempt_ = std::move(f); }

  void acquireLive(const std::string& camera_id, int stream) override;
  void releaseLive(const std::string& camera_id, int stream) override;

 private:
  struct Channel;
  struct Target;
  struct Closing;

  std::shared_ptr<Channel> channelLocked(const std::string& camera_id, int stream);
  void configureLocked(Channel& ch, const Target& t);
  bool wantedLocked(const Channel& ch) const;
  bool recordsLocked(const std::string& camera_id, const Target& t) const;  // 이 노드가 그 카메라를 녹화할지
  void applyLocked(const std::shared_ptr<Channel>& ch, std::vector<Closing>& to_close);
  void closeLocked(const std::shared_ptr<Channel>& ch, std::vector<Closing>& to_close);
  void openLocked(const std::shared_ptr<Channel>& ch);
  // 떼어 낸 클라이언트를 멈추고 sink 에 onChannelDown 을 알린다(잠금 밖에서 부른다).
  void finishClosing(std::vector<Closing> list);
  void saveCache(const std::string& camera_id, const std::string& channel, const nlohmann::json& cache);
  // 세션 한도 실측(R20.2): 카메라가 세션을 거절했을 때 살아 있던 수로 rtsp_cache.observed_max_sessions 를 낮추고(raise false),
  // 동시에 그보다 많이 받으면 그 수로 올린다(raise true). 값이 바뀔 때만 쓴다.
  void saveObservedMaxSessions(const std::string& camera_id, int open_sessions, bool raise);
  void onClosed(const std::shared_ptr<Channel>& ch, uint64_t gen, std::string failure_class,
                const std::string& detail);
  void scheduleRetry(const std::shared_ptr<Channel>& ch, int64_t delay_ms);
  void lingerExpired(const std::shared_ptr<Channel>& ch, uint64_t linger_gen);
  void event(const std::string& camera_id, const std::string& type, int severity, nlohmann::json data);
  // RTSPS tofu: 첫 연결의 인증서 지문을 메모리 채널 · cameras.tls_fingerprint 에 둔다.
  void learnFingerprint(const std::string& camera_id, const std::string& fingerprint);
  // RTSPS 서버 지문이 신뢰 규칙에 맞지 않는다 — identity_state=mismatch · 감사 camera.identity_mismatch(바뀔 때 한 번).
  void identityMismatch(const std::string& camera_id, const std::string& channel, const std::string& peer_fingerprint);
  // 일반 구성에서 Digest MD5 로 붙었다 — 경고 · 감사 camera.weak_auth(카메라마다 한 번).
  void weakAuth(const std::string& camera_id, const std::string& channel, const std::string& algorithm);
  void audit(auth::AuditEvent e);
  std::vector<std::pair<std::string, Target>> loadTargets(const std::string* only_id);
  // 장치 대조를 별도 스레드에서 돌리고 끝나면 io 에서 다시 연다(mu_ 를 쥐고 부른다).
  void startIdentityCheckLocked(const std::shared_ptr<Channel>& ch);

  db::Database& db_;
  nvr::store::EventIndex* events_;
  IngestOptions opts_;
  std::function<int(const std::string&, int64_t)> peer_sessions_;
  std::function<void(const std::string&, int)> live_preempt_;
  void preemptLive(const std::string& camera_id, const std::vector<int>& streams);

  asio::io_context io_;
  std::unique_ptr<asio::executor_work_guard<asio::io_context::executor_type>> work_;
  std::vector<std::thread> threads_;
  struct IdentityCheck {
    std::shared_ptr<std::atomic<bool>> done;
    std::jthread thread;
  };
  std::list<IdentityCheck> identity_checks_;  // mu_ — stop 이 기다린다

  std::shared_mutex sinks_mu_;
  std::vector<IFrameSink*> sinks_;
  std::vector<IFrameSink*> record_sinks_;  // sinks_ 가운데 녹화기
  auth::AuditLog* audit_ = nullptr;
  std::set<std::string> weak_auth_audited_;  // mu_ — camera.weak_auth 를 남긴 카메라
  std::mutex cache_mu_;  // cameras.rtsp_cache 읽고-고쳐-쓰기

  std::atomic<int64_t> rx_bytes_{0};
  mutable std::mutex mu_;
  bool started_ = false;
  bool recording_allowed_ = false;
  std::string recording_reason_ = "active";
  std::set<std::string> recording_keep_;  // setRecordingKeep
  // (camera_id, stream) → 채널
  std::map<std::pair<std::string, int>, std::shared_ptr<Channel>> channels_;
};

}  // namespace nvr::server::ingest
