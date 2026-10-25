#pragma once
// 카메라 세션 관리자(PRD R3.1 · R3.3 · R3.4-1 · R3.4-5, 계약 7). 카메라마다 녹화 채널(main, stream 0)과
// 라이브 채널(sub, stream 1)을 따로 두고, 재연결 · 백오프 · 단계 로그 · diagnostics 를 맡는다.
// 스트림 사다리의 다른 단계(stream 2 이상 = media_profiles[stream-2])도 시청자가 있으면 라이브 채널처럼 연다.
// 카메라가 세션을 거절하면(session_limit) 그때 열린 세션 수를 실측 한도로 남기고, 라이브 단계 대신 녹화 채널을
// 팬아웃한다(R20.2 — 녹화가 라이브보다 앞선다).
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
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
}

namespace nvr::server::ingest {

struct IngestOptions {
  ISecretBox* secrets = nullptr;  // 카메라 비밀번호(password_enc, AAD "nvr-cred|<id>")를 푼다. 없으면 비밀번호 없이 붙는다.
  int live_linger_s = 30;         // 라이브 채널: 마지막 release 뒤 닫기까지
  // SHA-256 소문자 hex(RTSP Digest SHA-256). 비면 kc_sha256 으로 채운다.
  std::function<std::string(std::string_view)> sha256_hex;
  // 계약 밖(시험용) — 재연결 백오프 · 인증 실패 대기에 곱한다. 1 이면 PRD 값(1·2·4·8·16·30초, 5분).
  double backoff_scale = 1.0;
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
  // false 면 녹화 채널을 열지 않는다(Standby 등). start 뒤에 바꾸면 곧바로 reconcile 한다.
  void setRecordingAllowed(bool allowed);
  // cameras 를 읽어 녹화 채널을 열고 닫는다. URL · 계정 · 전송 방식이 바뀐 채널은 다시 연다.
  void reconcile();
  // 카메라의 캐시 SDP 를 지운다(메모리 · cameras.rtsp_cache) — 다음 연결은 fast_start 하지 않고 DESCRIBE 부터(R3.4-1).
  // 프로파일 · 인코더 설정을 바꾼 뒤(Set*Configuration) · 재조사 · 펌웨어 변경 뒤에 부른다.
  void invalidateSdp(const std::string& camera_id);
  void start();
  void stop();
  // {"camera_id","channels":{"record":{…},"live":{…}}}. 카메라가 DB 에도 메모리에도 없으면 null.
  nlohmann::json diagnostics(const std::string& camera_id);

  // 이 노드의 카메라별 열린 RTSP 세션 수(연결 중 · 스트리밍 채널). 하트비트 camera_sessions 의 출처다(R20.2).
  std::map<std::string, int> sessionCounts() const;
  // 다른 노드의 카메라별 세션 수(하트비트 camera_sessions). session_limit 때 실측 한도에 더한다. 기본은 빈 맵(단일 구성).
  void setPeerSessionCounts(std::function<std::map<std::string, int>()> fn);

  void acquireLive(const std::string& camera_id, int stream) override;
  void releaseLive(const std::string& camera_id, int stream) override;

 private:
  struct Channel;
  struct Target;
  struct Closing;

  std::shared_ptr<Channel> channelLocked(const std::string& camera_id, int stream);
  void configureLocked(Channel& ch, const Target& t);
  bool wantedLocked(const Channel& ch) const;
  void applyLocked(const std::shared_ptr<Channel>& ch, std::vector<Closing>& to_close);
  void closeLocked(const std::shared_ptr<Channel>& ch, std::vector<Closing>& to_close);
  void openLocked(const std::shared_ptr<Channel>& ch);
  // 떼어 낸 클라이언트를 멈추고 sink 에 onChannelDown 을 알린다(잠금 밖에서 부른다).
  void finishClosing(std::vector<Closing> list);
  void saveCache(const std::string& camera_id, const std::string& channel, const nlohmann::json& cache);
  // rtsp_cache.observed_max_sessions — 값이 바뀔 때만, 카메라당 1분에 한 번까지 쓴다(R7.4).
  void saveObservedMax(const std::string& camera_id, int sessions);
  int openSessionsLocked(const std::string& camera_id, const Channel* except) const;
  bool fanoutViewersLocked(const std::string& camera_id) const;
  // 팬아웃 상태(Channel::fanout)를 녹화 채널의 전달 목록에 옮긴다.
  void syncFanoutLocked(const std::string& camera_id);
  // 녹화 채널 프레임을 팬아웃 중인 라이브 stream 번호로도 넘긴다(녹화기는 빼고).
  void forwardFanout(Channel& ch, const std::shared_ptr<const nvr::Frame>& f);
  void onClosed(const std::shared_ptr<Channel>& ch, uint64_t gen, const std::string& failure_class,
                const std::string& detail);
  void scheduleRetry(const std::shared_ptr<Channel>& ch, int64_t delay_ms);
  void lingerExpired(const std::shared_ptr<Channel>& ch, uint64_t linger_gen);
  void event(const std::string& camera_id, const std::string& type, int severity, nlohmann::json data);
  std::vector<std::pair<std::string, Target>> loadTargets(const std::string* only_id);

  db::Database& db_;
  nvr::store::EventIndex* events_;
  IngestOptions opts_;

  asio::io_context io_;
  std::unique_ptr<asio::executor_work_guard<asio::io_context::executor_type>> work_;
  std::vector<std::thread> threads_;

  std::shared_mutex sinks_mu_;
  std::vector<IFrameSink*> sinks_;
  std::vector<IFrameSink*> record_sinks_;  // sinks_ 가운데 녹화기
  auth::AuditLog* audit_ = nullptr;
  std::mutex cache_mu_;  // cameras.rtsp_cache 읽고-고쳐-쓰기
  std::map<std::string, std::chrono::steady_clock::time_point> observed_saved_;  // cache_mu_ — 마지막 실측 한도 쓰기

  mutable std::mutex mu_;
  std::function<std::map<std::string, int>()> peer_counts_;
  bool started_ = false;
  bool recording_allowed_ = false;
  // (camera_id, stream) → 채널
  std::map<std::pair<std::string, int>, std::shared_ptr<Channel>> channels_;
};

}  // namespace nvr::server::ingest
