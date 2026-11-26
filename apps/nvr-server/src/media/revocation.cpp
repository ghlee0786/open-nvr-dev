#include "media/revocation.h"

#include <algorithm>
#include <chrono>

#include "nvrcore/log.h"
#include "nvrcore/media_protocol.h"
#include "nvrcore/time.h"

namespace nvr::server::media {

namespace proto = nvr::media;
using nlohmann::json;

void notePlaybackPosition(const std::vector<uint8_t>& msg, std::atomic<int64_t>& position) {
  // 헤더 2 바이트째가 type, FRAME payload 의 처음 8B 가 ts_us(리틀 엔디언)다.
  if (msg.size() < proto::kHeaderSize + 8 || msg[2] != static_cast<uint8_t>(proto::MsgType::Frame)) return;
  uint64_t ts = 0;
  for (int i = 7; i >= 0; --i) ts = (ts << 8) | msg[proto::kHeaderSize + static_cast<size_t>(i)];
  position.store(static_cast<int64_t>(ts));
}

Revocation::Revocation(MediaDeps& deps, asio::io_context& io) : deps_(deps), io_(io), timer_(io) {}

Revocation::~Revocation() { stop(); }

void Revocation::start() {
  {
    std::lock_guard lk(gate_->mu);
    gate_->io = &io_;
  }
  if (!deps_.no_revoke_notify) {
    // 콜백은 요청 · sweep 스레드에서 온다 — 막지 않게 io 스레드로 넘기고, 색인은 io 스레드에서만 만진다.
    auto gate = gate_;
    principal_sub_ = deps_.auth.subscribePrincipalChanged([this, gate](const std::vector<std::string>& users) {
      gate->post([this, users] {
        for (const auto& u : users) revokeUser(u);
      });
    });
    session_sub_ = deps_.auth.subscribeSessionState(
        [this, gate](const std::string&, const std::string& user_id, auth::SessionState) {
          // 끝난 세션은 연결을 끊고, 잠김 · 풀림은 다시 읽은 세션(Principal::locked)으로 연결이 FRAME 을 멈추거나
          // 다시 보낸다(R8.6 · R13.6 — refreshPrincipal).
          gate->post([this, user_id] { revokeUser(user_id); });
        });
  }
  schedule();
}

void Revocation::stop() {
  gate_->close();
  for (int* id : {&principal_sub_, &session_sub_})
    if (*id) {
      deps_.auth.unsubscribe(*id);
      *id = 0;
    }
  timer_.cancel();
}

void Revocation::schedule() {
  int ms = deps_.revalidate_ms;
  if (ms <= 0) {
    try {
      ms = deps_.auth.policy().revalidate_s * 1000;
    } catch (const std::exception&) {
      ms = 300'000;  // 정책을 읽지 못하면 기본 주기
    }
  }
  // 주기마다 정책을 다시 읽는다 — revalidate_s 를 바꾸면 다음 주기부터 따른다.
  timer_.expires_after(std::chrono::milliseconds(ms));
  timer_.async_wait([this](asio::error_code ec) {
    if (ec) return;
    revalidateAll();
    schedule();
  });
}

int64_t Revocation::now() const { return deps_.now_us ? deps_.now_us() : nvr::nowUs(); }

void Revocation::addConnection(RevocableConnection* c, const std::string& user_id, const std::string& token_hash) {
  conns_[c] = Entry{user_id, token_hash, {}};
  by_user_[user_id].insert(c);
}

void Revocation::addStream(RevocableConnection* c, uint32_t sid, RevocableStream s) {
  if (auto it = conns_.find(c); it != conns_.end()) it->second.streams[sid] = std::move(s);
}

void Revocation::removeStream(RevocableConnection* c, uint32_t sid) {
  if (auto it = conns_.find(c); it != conns_.end()) it->second.streams.erase(sid);
}

std::vector<Revocation::OpenStream> Revocation::streamsOf(const std::string& user_id) const {
  std::vector<OpenStream> out;
  const auto u = by_user_.find(user_id);
  if (u == by_user_.end()) return out;
  for (auto* c : u->second)
    if (const auto e = conns_.find(c); e != conns_.end())
      for (const auto& [sid, s] : e->second.streams) out.push_back({e->second.token_hash, sid, s.kind, s.cameras});
  return out;
}

void Revocation::removeConnection(RevocableConnection* c) {
  auto it = conns_.find(c);
  if (it == conns_.end()) return;
  if (auto u = by_user_.find(it->second.user_id); u != by_user_.end()) {
    u->second.erase(c);
    if (u->second.empty()) by_user_.erase(u);
  }
  conns_.erase(it);
}

void Revocation::revokeUser(const std::string& user_id, std::optional<std::vector<std::string>> cameras) {
  auto it = by_user_.find(user_id);
  if (it == by_user_.end()) return;
  // check 가 색인을 고치므로 복사해 돈다.
  const std::vector<RevocableConnection*> list(it->second.begin(), it->second.end());
  for (auto* c : list) check(c, cameras);
}

void Revocation::revalidateAll() {
  std::vector<RevocableConnection*> list;
  for (const auto& [c, e] : conns_) list.push_back(c);
  for (auto* c : list) check(c, std::nullopt);
}

std::string Revocation::fatalReason(const std::string& user_id) {
  return !deps_.auth.principalFor(user_id) || deps_.auth.lockedUntil(user_id) ? "account_disabled" : "token_revoked";
}

void Revocation::check(RevocableConnection* c, const std::optional<std::vector<std::string>>& cameras) {
  auto it = conns_.find(c);
  if (it == conns_.end()) return;
  const std::string user = it->second.user_id;
  try {
    // 세션(존재 · 만료 · 사용자 활성)을 본다.
    auto p = deps_.auth.validateHash(it->second.token_hash);
    if (!p) {
      const size_t n = it->second.streams.size();
      const std::string reason = fatalReason(user);
      removeConnection(c);
      c->revokeConnection(reason);
      audit(user, nullptr, 0, reason, n);
      return;
    }
    c->refreshPrincipal(*p);

    struct Lost {
      uint32_t sid;
      std::string camera, reason;
      json details;
    };
    std::vector<Lost> lost;
    const int64_t t = now();
    for (const auto& [sid, s] : it->second.streams) {
      if (cameras && std::none_of(s.cameras.begin(), s.cameras.end(), [&](const std::string& cam) {
            return std::find(cameras->begin(), cameras->end(), cam) != cameras->end();
          }))
        continue;
      const uint32_t need = s.kind == StreamKind::live ? nvr::perm::LIVE : nvr::perm::PLAYBACK;
      for (const auto& cam : s.cameras) {
        if (!(deps_.perms.cameraPerms(*p, cam) & need)) {
          lost.push_back({sid, cam, "perm_changed", json::object()});
          break;
        }
        // 재생 하한은 시간이 지나면 올라간다(playback_limit_hours) — 마지막으로 보낸 프레임이 창 밖이면 닫는다.
        if (s.kind == StreamKind::playback && s.position_us) {
          const int64_t floor = deps_.perms.playbackFloorUs(*p, cam, t);
          if (s.position_us->load() < floor) {
            lost.push_back({sid, cam, "playback_limit", {{"allowed_from_us", floor}}});
            break;
          }
        }
      }
    }
    for (auto& l : lost) {
      removeStream(c, l.sid);
      c->revokeStream(l.sid, l.reason, std::move(l.details));
      audit(user, l.camera, l.sid, l.reason, 1);
    }
  } catch (const std::exception& e) {
    // DB 가 잠시 바쁘면 다음 알림 · 주기에 다시 본다.
    nvr::log::json({{"level", "warn"}, {"msg", "Media: 권한 재평가 실패"}, {"user", user}, {"error", e.what()}});
  }
}

void Revocation::audit(const std::string& user_id, const json& camera, uint32_t sid, const std::string& reason,
                       size_t streams) {
  nvr::log::json({{"level", "info"},
                  {"msg", "Media: 권한 회수"},
                  {"user", user_id},
                  {"camera", camera},
                  {"stream_id", sid},
                  {"reason", reason}});
  auth::AuditLog* sink = deps_.audit ? deps_.audit : deps_.auth.audit();
  if (!sink) return;
  auth::AuditEvent e;
  e.action = "perm.revoke";
  e.target = user_id;
  e.reason = reason;
  e.detail = {{"user", user_id},
              {"camera", camera},
              {"stream_id", sid},
              {"streams", streams},
              {"perm_epoch", deps_.auth.permEpoch()}};
  try {
    sink->write(e);
  } catch (const std::exception& ex) {
    nvr::log::json({{"level", "error"}, {"msg", "Media: perm.revoke 감사를 쓰지 못했다"}, {"error", ex.what()}});
  }
}

}  // namespace nvr::server::media
