#include "api/sse_hub.h"

#include <algorithm>
#include <string_view>
#include <utility>
#include <vector>

#include "nvrcore/log.h"
#include "nvrcore/time.h"

namespace nvr::server::api {

using nlohmann::json;

namespace {

// force 로그인이 끊은 세션을 가려내는 창 — 같은 사용자의 새 세션이 이만큼 안에 생겼으면 replaced 로 본다.
constexpr int64_t kReplaceWindowUs = 5'000'000;

bool isAlarm(const std::string& type) { return type == "event" || type == "alarm"; }

}  // namespace

// 연결 하나. cursor 이후의 링 항목을 보낸다. reset · perm_dirty · summary_due 는 다른 스레드가 허브 잠금을 쥐고 세우고,
// 나머지는 그 연결의 pump 스레드만 만진다.
struct SseHub::Stream {
  auth::Principal principal;
  uint64_t cursor = 0;
  bool reset = false;
  bool perm_dirty = false;
  bool summary_due = false;
  bool screen = false;      // 마지막으로 본 화면 잠금 상태
  bool denied_all = false;  // 사용자가 사라졌다(곧 세션 종료가 온다)
  int sent_count = -1, sent_max = -1;
  std::map<std::string, bool> cams;  // 카메라 권한 캐시(perm_changed 에 비운다)
  // 처음 pump 가 곧바로 주석 줄을 보내게 — 클라이언트가 연결됐음을 바로 안다.
  std::chrono::steady_clock::time_point last_write{};
};

SseHub::SseHub(db::Database& db, auth::AuthService& auth, auth::PermissionEvaluator& perms, SseOptions opts)
    : db_(db), auth_(auth), perms_(perms), opts_(std::move(opts)) {
  // 번호를 시각(us)에서 시작한다 — 서버를 다시 띄운 뒤 옛 Last-Event-ID 가 새 링의 다른 이벤트와 겹쳐 잘못 이어지지 않게.
  last_id_ = static_cast<uint64_t>(std::max<int64_t>(0, nvr::nowUs()));
  principal_sub_ = auth_.subscribePrincipalChanged([this](const std::vector<std::string>& ids) { onPrincipalChanged(ids); });
  session_sub_ = auth_.subscribeSessionState(
      [this](const std::string& sid, const std::string& uid, auth::SessionState st) { onSessionState(sid, uid, st); });
  locked_sub_ = auth_.subscribeAccountLocked([this](const auth::AccountLocked& ev) { onAccountLocked(ev); });
}

SseHub::~SseHub() {
  if (capacity_audit_) capacity_audit_->setCapacityListener({});
  stop();
  auth_.unsubscribe(principal_sub_);
  auth_.unsubscribe(session_sub_);
  auth_.unsubscribe(locked_sub_);
}

void SseHub::watchAuditCapacity(auth::AuditLog& audit) {
  capacity_audit_ = &audit;
  audit.setCapacityListener([this](const auth::AuditCapacity& c) {
    publish("audit_capacity", {{"used_pct", c.used_pct}, {"level", c.level}},
            {std::nullopt, std::nullopt, std::nullopt, {"audit.view", "system.config"}});
  });
}

int64_t SseHub::now() const { return opts_.now_us ? opts_.now_us() : nvr::nowUs(); }

void SseHub::trimLocked(int64_t now_us) {
  while (ring_.size() > kRingMax) ring_.pop_front();
  while (!ring_.empty() && ring_.front()->at_us < now_us - kRingAgeUs) ring_.pop_front();
}

uint64_t SseHub::publishEvent(const nvr::dto::Event& ev) {
  SseScope scope;
  if (ev.camera_id.empty())
    scope.perms_any = {"system.config"};
  else
    scope.camera_id = ev.camera_id;
  return publish("event",
                 {{"id", ev.id},
                  {"camera_id", ev.camera_id},
                  {"type", ev.type},
                  {"severity", ev.severity},
                  {"start_us", ev.start_us},
                  {"end_us", ev.end_us}},
                 std::move(scope));
}

uint64_t SseHub::publishEventAcked(const nvr::dto::Event& ev) {
  SseScope scope;
  if (ev.camera_id.empty())
    scope.perms_any = {"system.config"};
  else
    scope.camera_id = ev.camera_id;
  return publish("event_acked",
                 {{"id", ev.id}, {"camera_id", ev.camera_id}, {"acked_by", ev.acked_by}, {"acked_us", ev.acked_us}},
                 std::move(scope));
}

uint64_t SseHub::publish(const std::string& type, json data, SseScope scope) {
  auto e = std::make_shared<Entry>();
  e->at_us = now();
  e->type = type;
  e->data = std::move(data);
  e->scope = std::move(scope);
  std::lock_guard lk(mu_);
  e->id = ++last_id_;
  ring_.push_back(e);
  trimLocked(e->at_us);
  cv_.notify_all();
  return e->id;
}

void SseHub::stop() {
  std::lock_guard lk(mu_);
  stopping_ = true;
  cv_.notify_all();
}

std::shared_ptr<SseHub::Stream> SseHub::open(const auth::Principal& p, std::optional<uint64_t> last_event_id) {
  std::optional<SessionInfo> info;
  try {
    auto rows = db_.query("SELECT kind, created_us, absolute_until_us FROM sessions WHERE session_id=?", {p.session_id});
    if (!rows.empty())
      info = SessionInfo{rows[0]["kind"].get<std::string>(), rows[0]["created_us"].get<int64_t>(),
                         rows[0]["absolute_until_us"].get<int64_t>()};
  } catch (const std::exception& e) {
    nvr::log::json({{"level", "warn"}, {"event", "sse.session_lookup_failed"}, {"error", e.what()}});
  }
  auto s = std::make_shared<Stream>();
  s->principal = p;
  const int64_t t = now();
  std::lock_guard lk(mu_);
  if (std::count_if(streams_.begin(), streams_.end(),
                    [&](const auto& o) { return o->principal.user_id == p.user_id; }) >= kPerUser)
    return nullptr;
  trimLocked(t);
  s->cursor = last_id_;
  if (last_event_id) {
    const auto it = std::lower_bound(ring_.begin(), ring_.end(), *last_event_id,
                                     [](const auto& e, uint64_t id) { return e->id < id; });
    if (it != ring_.end() && (*it)->id == *last_event_id)
      s->cursor = *last_event_id;
    else
      s->reset = true;
  }
  if (p.locked) {
    auto [it, fresh] = locks_.try_emplace(p.session_id);
    if (fresh) it->second = LockInfo{p.lock_mode != "operation", t, last_id_};
    s->screen = it->second.screen;
    s->summary_due = s->screen;
  }
  if (info) sessions_[p.session_id] = *info;
  streams_.insert(s);
  return s;
}

void SseHub::close(Stream& s) {
  std::lock_guard lk(mu_);
  std::erase_if(streams_, [&](const auto& o) { return o.get() == &s; });
}

bool SseHub::cameraAllowed(Stream& s, const std::string& camera_id) {
  if (s.denied_all) return false;
  auto [it, fresh] = s.cams.try_emplace(camera_id, false);
  if (fresh) {
    try {
      it->second = perms_.cameraPerms(s.principal, camera_id) != 0;
    } catch (const std::exception& e) {
      s.cams.erase(it);  // 다음 이벤트에서 다시 본다
      nvr::log::json({{"level", "warn"}, {"event", "sse.perm_check_failed"}, {"error", e.what()}});
      return false;
    }
  }
  return it->second;
}

bool SseHub::pump(Stream& s, httplib::DataSink& sink) {
  std::vector<std::shared_ptr<const Entry>> batch;
  bool reset = false, perm_dirty = false, summary_due = false, timed_out = false;
  uint64_t from = 0;
  std::optional<LockInfo> lock;
  {
    std::unique_lock lk(mu_);
    timed_out = !cv_.wait_until(lk, s.last_write + opts_.keepalive, [&] {
      return stopping_ || s.reset || s.perm_dirty || s.summary_due || last_id_ > s.cursor;
    });
    if (stopping_) {
      sink.done();
      return true;
    }
    from = s.cursor;
    if (last_id_ > from) {
      if (ring_.empty() || ring_.front()->id > from + 1) {
        // 링에서 밀려난 항목이 있다(느린 연결) — 이어 줄 수 없으니 상태를 다시 읽게 한다.
        s.reset = true;
        from = last_id_;
      } else {
        auto it = std::upper_bound(ring_.begin(), ring_.end(), from,
                                   [](uint64_t id, const auto& e) { return id < e->id; });
        batch.assign(it, ring_.end());
      }
      s.cursor = last_id_;
    }
    reset = std::exchange(s.reset, false);
    perm_dirty = std::exchange(s.perm_dirty, false);
    summary_due = std::exchange(s.summary_due, false);
    if (auto it = locks_.find(s.principal.session_id); it != locks_.end()) lock = it->second;
  }

  if (perm_dirty) {
    // 권한 쓰기 뒤 — 프로파일이 바뀌었을 수 있어 Principal 을 다시 읽는다(세션 필드는 그대로 둔다).
    s.cams.clear();
    auto fresh = auth_.principalFor(s.principal.user_id);
    s.denied_all = !fresh;
    if (fresh) {
      s.principal.global = std::move(fresh->global);
      s.principal.profiles = std::move(fresh->profiles);
    }
  }

  std::string out;
  auto frame = [&](uint64_t id, std::string_view type, const json& data) {
    out += "id: " + std::to_string(id) + "\nevent: ";
    out += type;
    out += "\ndata: " + data.dump() + "\n\n";
  };
  // 화면 잠금 세션의 요약. 같은 세션의 다른 연결이 이미 센 항목은 다시 세지 않고, 바뀐 값만 보낸다.
  auto summary = [&](uint64_t id, const Entry* alarm) {
    int count = 0, max_severity = 0;
    {
      std::lock_guard lk(mu_);
      auto it = locks_.find(s.principal.session_id);
      if (it == locks_.end()) return;  // 그사이 풀렸다 — 뒤에 unlocked 가 온다
      auto& li = it->second;
      if (alarm && alarm->id > li.counted_id) {
        li.counted_id = alarm->id;
        ++li.count;
        if (alarm->data.is_object() && alarm->data.contains("severity") && alarm->data["severity"].is_number_integer())
          li.max_severity = std::max(li.max_severity, alarm->data["severity"].get<int>());
      }
      count = li.count;
      max_severity = li.max_severity;
    }
    if (count == s.sent_count && max_severity == s.sent_max) return;
    s.sent_count = count;
    s.sent_max = max_severity;
    frame(id, "alarm_summary", {{"count", count}, {"max_severity", max_severity}});
  };

  bool screen = s.screen, finished = false;
  if (reset) frame(from, "reset", json::object());
  if (summary_due && screen) summary(from, nullptr);
  for (const auto& e : batch) {
    const auto& sc = e->scope;
    if (sc.user_id && *sc.user_id != s.principal.user_id) continue;
    if (sc.session_id && *sc.session_id != s.principal.session_id) continue;
    if (!sc.perms_any.empty() && std::none_of(sc.perms_any.begin(), sc.perms_any.end(), [&](const std::string& g) {
          return std::find(s.principal.global.begin(), s.principal.global.end(), g) != s.principal.global.end();
        }))
      continue;
    if (e->type == "session" && sc.session_id) {
      frame(e->id, "session", e->data);
      const std::string st = e->data.value("state", "");
      if (st == "locked") {
        screen = lock ? lock->screen : true;
        s.sent_count = s.sent_max = -1;
        if (screen) summary(e->id, nullptr);
      } else if (st == "unlocked") {
        // 잠긴 동안 걸러 낸 이벤트가 있으니 상태를 다시 읽게 한다.
        if (screen) frame(e->id, "reset", json::object());
        screen = false;
      } else {
        finished = true;  // revoked · expired · replaced — 이 세션의 스트림은 끝이다
        break;
      }
      continue;
    }
    // 화면 잠금(R8.6): 카메라 이름 · id 가 담긴 것은 보내지 않고 미처리 알람 수 · 최고 심각도만.
    if (screen) {
      if (isAlarm(e->type) && (!sc.camera_id || cameraAllowed(s, *sc.camera_id))) summary(e->id, e.get());
      continue;
    }
    if (sc.camera_id && !cameraAllowed(s, *sc.camera_id)) continue;
    frame(e->id, e->type, e->data);
  }
  s.screen = screen;

  if (out.empty()) {
    if (!timed_out) return true;  // 깨웠지만 이 연결에 갈 것이 없었다
    out = ": keepalive\n\n";
  }
  if (!sink.write(out.data(), out.size())) return false;
  s.last_write = std::chrono::steady_clock::now();
  if (finished) sink.done();
  return true;
}

void SseHub::onPrincipalChanged(const std::vector<std::string>& user_ids) {
  {
    std::lock_guard lk(mu_);
    for (const auto& s : streams_)
      if (std::find(user_ids.begin(), user_ids.end(), s->principal.user_id) != user_ids.end()) s->perm_dirty = true;
  }
  for (const auto& u : user_ids) publish("perm_changed", {{"user", u}}, SseScope{std::nullopt, u, std::nullopt});
}

std::string SseHub::endReason(const std::string& session_id, const std::string& user_id) {
  // AuthService 의 종료 알림에는 사유가 없다 — 연 때 읽어 둔 세션 정보와 지금 상태로 가린다.
  std::optional<SessionInfo> info;
  bool locked = false;
  {
    std::lock_guard lk(mu_);
    if (auto it = sessions_.find(session_id); it != sessions_.end()) info = it->second;
    locked = locks_.count(session_id) > 0;
  }
  if (!info) return "revoked";
  const int64_t t = now();
  // 절대 시간이 지났거나, 잠긴 관리 세션이 유휴로 끝났다(R8.6 — 업무 세션은 잠긴 채 절대 시간까지 간다).
  if (t >= info->absolute_until_us || (info->kind == "mgmt" && locked)) return "expired";
  try {
    if (!db_.query("SELECT 1 FROM sessions WHERE user_id=? AND session_id<>? AND created_us>? AND created_us>=? LIMIT 1",
                   {user_id, session_id, info->created_us, t - kReplaceWindowUs})
             .empty())
      return "replaced";
  } catch (const std::exception&) {
  }
  return "revoked";
}

void SseHub::onSessionState(const std::string& session_id, const std::string& user_id, auth::SessionState st) {
  const SseScope scope{std::nullopt, user_id, session_id};
  switch (st) {
    case auth::SessionState::locked: {
      // 잠금 방식은 정책이다 — 관리 세션은 언제나 screen(R8.6).
      std::string kind;
      {
        std::lock_guard lk(mu_);
        if (auto it = sessions_.find(session_id); it != sessions_.end()) kind = it->second.kind;
      }
      bool screen = true;
      if (kind != "mgmt") {
        try {
          screen = auth_.policy().lock_mode != "operation";
        } catch (const std::exception&) {
        }
      }
      {
        std::lock_guard lk(mu_);
        locks_[session_id] = LockInfo{screen, now(), last_id_};
      }
      publish("session", {{"state", "locked"}}, scope);
      break;
    }
    case auth::SessionState::active: {
      {
        std::lock_guard lk(mu_);
        locks_.erase(session_id);
      }
      publish("session", {{"state", "unlocked"}}, scope);
      break;
    }
    case auth::SessionState::ended: {
      const std::string reason = endReason(session_id, user_id);
      {
        std::lock_guard lk(mu_);
        locks_.erase(session_id);
        sessions_.erase(session_id);
      }
      publish("session", {{"state", reason}}, scope);
      break;
    }
  }
}

// 계정 잠금 즉시 통보(34장 2.2.2) — 사용자 관리 · 시스템 설정 권한을 가진 관리 세션에만. 잠긴 계정이 관리 권한
// 계정이면 critical.
void SseHub::onAccountLocked(const auth::AccountLocked& ev) {
  SseScope scope;
  scope.perms_any = {"user.manage", "system.config"};
  publish("security_alert",
          {{"kind", "account_locked"},
           {"user", ev.username},
           {"ip", ev.ip},
           {"ts_us", ev.ts_us},
           {"severity", ev.admin ? "critical" : "warning"}},
          std::move(scope));
}

void SseHub::onStreamInfo(const std::string& camera_id, int stream, const nvr::StreamParams&) {
  if (stream != 0) return;
  {
    std::lock_guard lk(mu_);
    if (!online_.insert(camera_id).second) return;
  }
  const SseScope scope{camera_id, std::nullopt, std::nullopt};
  publish("camera_state", {{"camera", camera_id}, {"state", "online"}}, scope);
  publish("recording_state", {{"camera", camera_id}, {"state", "recording"}, {"since_us", now()}}, scope);
}

void SseHub::onChannelDown(const std::string& camera_id, int stream) {
  if (stream != 0) return;
  {
    std::lock_guard lk(mu_);
    if (online_.erase(camera_id) == 0) return;
  }
  // 수집은 끊긴 이유를 sink 에 넘기지 않는다 — 녹화 채널이 내려가면 연결 끊김으로 인한 녹화 공백으로 낸다.
  const SseScope scope{camera_id, std::nullopt, std::nullopt};
  publish("camera_state", {{"camera", camera_id}, {"state", "offline"}}, scope);
  publish("recording_state",
          {{"camera", camera_id}, {"state", "gap"}, {"reason", "camera"}, {"since_us", now()}}, scope);
}

}  // namespace nvr::server::api
