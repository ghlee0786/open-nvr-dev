#pragma once
// 서버 이벤트 스트림(SSE) 허브(PRD R12.4 · R7.7 · R8.6). 발행 지점은 publish 만 부르고, 연결마다 권한 · 범위로 걸러
// GET /events/stream(api/sse.cpp)이 내보낸다. 각 이벤트는 노드 안 단조 번호(id:)를 달고 최근 60초 · 1,000건을 링에
// 둬 Last-Event-ID 로 이어 준다. perm_changed · session · security_alert(계정 잠금)는 AuthService 구독으로 스스로 낸다. 수집 sink 로 붙이면
// 녹화 채널(stream 0)의 오르내림을 camera_state · recording_state 로 낸다.
#include <httplib.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "auth/audit_log.h"
#include "auth/auth_service.h"
#include "auth/permissions.h"
#include "common/common/interfaces.h"
#include "db/database.h"
#include "nvrcore/dto.h"

namespace nvr::server::api {

// camera_id 가 있으면 그 카메라에 권한(cameraPerms ≠ 0)이 있는 연결에만, user_id · session_id 가 있으면 그 사용자 ·
// 세션의 연결에만, perms_any 가 비지 않으면 그 전역 권한 가운데 하나를 가진 연결에만 간다. 여럿이면 모두 맞아야 한다.
struct SseScope {
  std::optional<std::string> camera_id;
  std::optional<std::string> user_id;
  std::optional<std::string> session_id;
  std::vector<std::string> perms_any;
};

struct SseOptions {
  std::chrono::milliseconds keepalive{2000};  // 이만큼 보낸 것이 없으면 주석 줄을 보낸다(R12.4)
  std::function<int64_t()> now_us;            // 시험용 가짜 시계(링 60초 · 세션 만료 판정). 없으면 nvr::nowUs
};

class SseHub : public IFrameSink {
 public:
  static constexpr size_t kRingMax = 1000;
  static constexpr int64_t kRingAgeUs = 60'000'000;
  static constexpr int kPerUser = 4;

  SseHub(db::Database& db, auth::AuthService& auth, auth::PermissionEvaluator& perms, SseOptions opts = {});
  ~SseHub() override;  // stop · 구독 해제
  SseHub(const SseHub&) = delete;
  SseHub& operator=(const SseHub&) = delete;

  // type 은 R12.4 표의 이름. 스레드 안전하고 허브 잠금만 잠깐 쥔다(DB · 소켓을 기다리지 않는다). 돌려주는 값은 id.
  uint64_t publish(const std::string& type, nlohmann::json data, SseScope scope = {});
  // 저장된 이벤트 행을 SSE event 로 낸다(R12.4 — data 는 id · camera_id · type · severity · start_us · end_us). 카메라
  // 이벤트는 그 카메라에 권한이 있는 연결에, 카메라 없는 시스템 이벤트는 system.config 를 가진 연결에만 간다.
  uint64_t publishEvent(const nvr::dto::Event& ev);
  // 이벤트 확인을 SSE event_acked{id, camera_id, acked_by, acked_us} 로 낸다(R12.4) — 거름은 publishEvent 와 같다.
  uint64_t publishEventAcked(const nvr::dto::Event& ev);
  // 감사 저장소 용량 단계가 바뀌면(ok · warn · critical · full) audit_capacity{used_pct, level} 을 audit.view 또는
  // system.config 를 가진 연결에 낸다(R12.4 · R8.11). 소멸자가 감사 쪽 알림을 풀어 둔다.
  void watchAuditCapacity(auth::AuditLog& audit);
  // 열린 스트림을 모두 끝낸다(ApiServer::stop 이 keepalive 주기만큼 기다리지 않게 먼저 부른다).
  void stop();

  // ---- GET /events/stream(api/sse.cpp) ----
  struct Stream;
  // 사용자의 스트림이 이미 kPerUser 개면 nullptr. last_event_id 가 링 안이면 그다음부터, 아니면 reset 부터 보낸다.
  std::shared_ptr<Stream> open(const auth::Principal& p, std::optional<uint64_t> last_event_id);
  // chunked content provider 의 몸통 — 보낼 것이 생기거나 keepalive 주기가 될 때까지 기다렸다 쓴다. 쓰기가 실패하면 false.
  bool pump(Stream& s, httplib::DataSink& sink);
  void close(Stream& s);

  // ---- IFrameSink — 녹화 채널(stream 0)의 연결 · 끊김(수집 io 스레드에서 온다) ----
  void onStreamInfo(const std::string& camera_id, int stream, const nvr::StreamParams& params) override;
  void onFrame(const std::string&, int, std::shared_ptr<const nvr::Frame>) override {}
  void onChannelDown(const std::string& camera_id, int stream) override;

 private:
  struct Entry {
    uint64_t id = 0;
    int64_t at_us = 0;
    std::string type;
    nlohmann::json data;
    SseScope scope;
  };
  // 화면 잠금(screen) 세션의 알람 요약 — 잠긴 뒤 들어온 event · alarm 수와 최고 심각도(R8.6).
  struct LockInfo {
    bool screen = true;
    int64_t locked_us = 0;
    uint64_t counted_id = 0;  // 이 id 까지 셌다(같은 세션의 연결 여럿이 한 이벤트를 두 번 세지 않게)
    int count = 0, max_severity = 0;
  };
  struct SessionInfo {
    std::string kind;
    int64_t created_us = 0, absolute_until_us = 0;
  };

  int64_t now() const;
  void trimLocked(int64_t now_us);
  void onPrincipalChanged(const std::vector<std::string>& user_ids);
  void onSessionState(const std::string& session_id, const std::string& user_id, auth::SessionState st);
  void onAccountLocked(const auth::AccountLocked& ev);
  std::string endReason(const std::string& session_id, const std::string& user_id);
  bool cameraAllowed(Stream& s, const std::string& camera_id);

  db::Database& db_;
  auth::AuthService& auth_;
  auth::PermissionEvaluator& perms_;
  SseOptions opts_;
  int principal_sub_ = 0, session_sub_ = 0, locked_sub_ = 0;

  std::mutex mu_;
  auth::AuditLog* capacity_audit_ = nullptr;  // watchAuditCapacity 로 건 감사 — 소멸자가 알림을 푼다
  std::condition_variable cv_;
  bool stopping_ = false;
  uint64_t last_id_ = 0;
  std::deque<std::shared_ptr<const Entry>> ring_;
  std::set<std::shared_ptr<Stream>> streams_;
  std::map<std::string, LockInfo> locks_;           // 잠긴 세션
  std::map<std::string, SessionInfo> sessions_;     // 스트림을 연 세션(끝난 사유 판정용)
  std::set<std::string> online_;                    // 녹화 채널이 붙은 카메라
};

}  // namespace nvr::server::api
