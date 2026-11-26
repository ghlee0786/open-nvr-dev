#pragma once
// Media 권한 회수 · 주기 재검증(PRD R8.8 · R13.6). 색인과 판정은 MediaServer 의 io 스레드에서만 돈다.
//   색인: user_id → 연결 → 열린 스트림(stream_id · 카메라 · live/playback · 재생 위치).
//   revokeUser: 연결마다 세션(HELLO 티켓 연결은 티켓의 sid 세션)을 다시 보고, 잃었으면 ERROR{revoked, fatal:true}
//   뒤 연결을 닫는다. 살아 있으면 스트림마다 지금 권한으로 다시 평가해 잃은 것을 ERROR{revoked, stream_id, fatal:false}
//   로 닫는다(티켓으로 연 스트림도 사용자의 지금 권한을 본다). 재생은 재생 하한을 다시 계산해 마지막으로 보낸 FRAME 이
//   창 밖이면 닫는다. 회수마다 감사 perm.revoke(대상 = 사용자, detail = 카메라 · stream_id · 닫은 스트림 수).
//   부르는 곳: AuthService 알림(subscribePrincipalChanged · subscribeSessionState — io 스레드로 넘긴다)과
//   revalidate_s 주기 타이머(모든 연결). 세션 잠김 · 풀림(R8.6)은 refreshPrincipal 로 넘긴 Principal::locked 로 연결이 따른다.
#include <asio.hpp>

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "media/media_server.h"

namespace nvr::server::media {

enum class StreamKind { live, playback };

struct RevocableStream {
  StreamKind kind = StreamKind::live;
  std::vector<std::string> cameras;  // 라이브는 하나
  // 재생: 마지막으로 보낸 FRAME 의 ts_us(보내기 전에는 시작 시각). 세션 스레드가 쓰고 io 스레드가 읽는다.
  std::shared_ptr<std::atomic<int64_t>> position_us;
};

// 재생 세션이 내보내는 메시지가 FRAME 이면 그 ts_us 를 position 에 둔다(세션 스레드에서 부른다).
void notePlaybackPosition(const std::vector<uint8_t>& msg, std::atomic<int64_t>& position);

// 회수기가 연결에 시키는 일. Connection(media_server.cpp)이 구현하고, io 스레드에서만 불린다.
class RevocableConnection {
 public:
  // 다시 읽은 권한(roles 스냅숏)으로 바꾼다 — 그 뒤의 OPEN 도 이것으로 판정한다.
  // 세션이 잠겼으면(locked) ERROR{session_locked} 뒤 FRAME 을 멈추고(조작 잠금은 라이브 유지), 풀리면 다시 보낸다.
  virtual void refreshPrincipal(auth::Principal p) = 0;
  // 스트림을 닫고 ERROR{revoked, stream_id, fatal:false, details{reason, …}} 를 보낸다.
  virtual void revokeStream(uint32_t sid, const std::string& reason, nlohmann::json details) = 0;
  // 모든 스트림을 멈추고 ERROR{revoked, fatal:true, details{reason}} 를 보낸 뒤 연결을 닫는다.
  virtual void revokeConnection(const std::string& reason) = 0;

 protected:
  ~RevocableConnection() = default;
};

class Revocation {
 public:
  Revocation(MediaDeps& deps, asio::io_context& io);
  ~Revocation();
  Revocation(const Revocation&) = delete;
  Revocation& operator=(const Revocation&) = delete;

  // 알림 구독 · 주기 타이머를 건다(io.run 전). stop 은 io 스레드에서 부른다.
  void start();
  void stop();

  // 색인 — io 스레드에서만.
  void addConnection(RevocableConnection* c, const std::string& user_id, const std::string& token_hash);
  void addStream(RevocableConnection* c, uint32_t sid, RevocableStream s);
  void removeStream(RevocableConnection* c, uint32_t sid);
  void removeConnection(RevocableConnection* c);

  // 그 사용자의 연결을 다시 평가한다. cameras 가 있으면 그 카메라를 담은 스트림만 본다(연결 상태는 언제나 본다).
  void revokeUser(const std::string& user_id, std::optional<std::vector<std::string>> cameras = std::nullopt);
  // 모든 연결(주기 재검증)
  void revalidateAll();
  // 그 사용자의 열린 스트림(S12 열린 영상 세션) — io 스레드에서만.
  struct OpenStream {
    std::string token_hash;  // 연결의 세션 키 — 밖으로 내보내기 전에 session_id 로 바꾼다
    uint32_t stream_id = 0;
    StreamKind kind = StreamKind::live;
    std::vector<std::string> cameras;
  };
  std::vector<OpenStream> streamsOf(const std::string& user_id) const;

 private:
  struct Entry {
    std::string user_id, token_hash;
    std::map<uint32_t, RevocableStream> streams;
  };
  // AuthService 콜백이 Revocation 이 사라진 뒤에도 불릴 수 있다(notify 는 구독 목록을 복사한 뒤 잠금 밖에서 부른다) —
  // 콜백은 이것만 쥐고, stop 뒤에는 io 로 넘기지 않는다.
  struct Gate {
    std::mutex mu;
    asio::io_context* io = nullptr;
    template <class F>
    void post(F&& f) {
      std::lock_guard lk(mu);
      if (io) asio::post(*io, std::forward<F>(f));
    }
    void close() {
      std::lock_guard lk(mu);
      io = nullptr;
    }
  };

  void check(RevocableConnection* c, const std::optional<std::vector<std::string>>& cameras);
  // 잃은 연결의 사유 — 계정이 없거나 비활성 · 잠금이면 account_disabled, 아니면(세션 종료 · 만료) token_revoked
  std::string fatalReason(const std::string& user_id);
  void audit(const std::string& user_id, const nlohmann::json& camera, uint32_t sid, const std::string& reason,
             size_t streams);
  int64_t now() const;
  void schedule();

  MediaDeps& deps_;
  asio::io_context& io_;
  asio::steady_timer timer_;
  std::shared_ptr<Gate> gate_ = std::make_shared<Gate>();
  int principal_sub_ = 0, session_sub_ = 0;
  std::map<RevocableConnection*, Entry> conns_;
  std::map<std::string, std::set<RevocableConnection*>> by_user_;
};

}  // namespace nvr::server::media
