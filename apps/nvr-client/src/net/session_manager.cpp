#include "net/session_manager.h"

#include <algorithm>
#include <utility>

#include <QFile>
#include <QPointer>
#include <QSaveFile>
#include <QTimer>

#include "common/clock.h"
#include "common/json_util.h"
#include "common/paths.h"
#include "net/tls_trust.h"

namespace nvr::client::net {

using nlohmann::json;

namespace {

constexpr int kBackoffMs[] = {1000, 2000, 5000};

QString nodesPath() { return appDataDir() + QStringLiteral("/nodes.json"); }

// "host:port" 처럼 scheme 이 없으면 https 로 본다.
QUrl normalizeUrl(const QString& s) {
  QString t = s.trimmed();
  if (t.isEmpty()) return {};
  if (!t.contains(QLatin1String("://"))) t.prepend(QLatin1String("https://"));
  QUrl u(t);
  return u.isValid() && !u.host().isEmpty() ? normalizedBaseUrl(u) : QUrl();
}

// 비밀번호를 보내도 되는 주소인가 — https 뿐이다(PRD 140 · R17.4).
bool isSecure(const QUrl& u) { return u.scheme() == QLatin1String("https"); }

ApiError plainMediaError(int http_status) {
  return {http_status, QStringLiteral("media_plain"),
          QStringLiteral("서버가 암호화하지 않은 영상 주소를 알렸다 — 평문으로는 연결하지 않는다")};
}

void appendUnique(std::vector<QUrl>& out, const QUrl& u) {
  if (u.isValid() && !u.isEmpty() && std::find(out.begin(), out.end(), u) == out.end()) out.push_back(u);
}

// TLS 가 아닌 scheme(tcp · http · 모르는 것)을 적은 Media 주소인가. scheme 이 없으면 TLS 로 본다(PRD 140 · 1743).
bool plainMediaUrl(const QString& s) {
  const QString t = s.trimmed();
  if (!t.contains(QLatin1String("://"))) return false;
  const QString scheme = t.section(QLatin1String("://"), 0, 0).toLower();
  return scheme != QLatin1String("tls") && scheme != QLatin1String("ssl") && scheme != QLatin1String("tcps");
}

// "tls://host:port" · "host:port" · "host" → (host, port). 0.0.0.0 · :: 같은 '모든 주소' 는 REST 호스트로 바꾼다.
// 평문 주소(plainMediaUrl)는 없는 것으로 본다. 알린 REST 서버를 TlsTrust 에 적어 둔다(지문).
std::optional<std::pair<QString, quint16>> parseMediaUrl(const QString& s, const QUrl& rest) {
  QString t = s.trimmed();
  if (t.isEmpty() || plainMediaUrl(t)) return std::nullopt;
  if (!t.contains(QLatin1String("://"))) t.prepend(QLatin1String("tls://"));
  const QUrl u(t);
  QString host = u.host();
  if (!u.isValid() || host.isEmpty()) return std::nullopt;
  if (host == QLatin1String("0.0.0.0") || host == QLatin1String("::")) host = rest.host();
  const quint16 port = static_cast<quint16>(u.port(7081));
  // 이 주소를 알린 REST 서버 — 로그인 때 확인한 지문을 같은 호스트의 Media 에도 쓴다(R17.4)
  TlsTrust::instance().setMediaRest(host, port, TlsTrust::hostPort(rest.host(), static_cast<quint16>(rest.port(443))));
  return std::make_pair(host, port);
}

ApiError offlineError() {
  return {0, QStringLiteral("offline"), QStringLiteral("서버와 연결이 끊겨 다시 연결하는 중이다")};
}

}  // namespace

SessionManager::SessionManager(QObject* parent)
    : QObject(parent), rest_(new RestClient(this)), auth_(new RestClient(this)), sse_(new SseClient(this)),
      backoff_(new QTimer(this)) {
  backoff_->setSingleShot(true);
  connect(backoff_, &QTimer::timeout, this, [this] {
    if (state_ == State::Reconnecting) runFailover();
  });
  connect(rest_, &RestClient::sessionLocked, this, &SessionManager::lockHinted);
  connect(sse_, &SseClient::event, this, [this](const SseEvent& ev) {
    if (ev.event == QLatin1String("session") && ev.data.is_object() && ev.data.value("state", json()) == json("locked")) emit lockHinted();
  });
  connect(rest_, &RestClient::connectionLost, this, [this] { startFailover(); });
  connect(rest_, &RestClient::notActive, this, [this] { startFailover(); });
  connect(sse_, &SseClient::disconnected, this, &SessionManager::startFailover);
  connect(sse_, &SseClient::event, this, [this](const SseEvent& ev) {
    emit sseEvent(ev);
    // 지금 노드가 active 에서 내려갔다(수동 전환 · 격리 · 따라잡기 — SSE cluster 의 state, PRD R12.4) — 쓰기에서 503 이 날 때까지
    // 기다리지 않고 새 Active 로 옮긴다(노드 발견 → 재개, U-046 카드 3 · SB5 컷 5)
    if (ev.event != QLatin1String("cluster") || !ev.data.is_object()) return;
    if (const auto e = ev.data.find("epoch"); e != ev.data.end() && e->is_number_integer())
      max_epoch_ = std::max(max_epoch_, e->get<qint64>());
    if (const auto s = ev.data.find("state"); s != ev.data.end() && s->is_string() && *s != "active") startFailover();
  });
  // 401(토큰 만료) — 같은 자격 증명으로 조용히 다시 로그인하고 원래 요청을 한 번 다시 보낸다.
  rest_->setAuthRecovery([this](RestClient::Resume resume) {
    if (state_ != State::Online) return false;
    // 잠긴 동안 세션이 끝났다 — 저장한 비밀번호로 되살리지 않는다. 풀 때 비밀번호를 받아 로그인한다.
    if (locked_) {
      ++gen_;
      sse_->stop();
      setState(State::Reconnecting);
      setSessionEnded(true);
      return false;
    }
    held_.push_back(std::move(resume));
    if (!refreshing_) {
      refreshing_ = true;
      attempt(Purpose::Refresh, {url_}, 0, {});
    }
    return true;
  });
}

SessionManager::~SessionManager() {
  // 소멸 중에는 신호를 내지 않고, 붙잡아 둔 요청의 done 만 끝낸다.
  blockSignals(true);
  clearSession();
}

void SessionManager::login(const QStringList& server_urls, const QString& user, const QString& password) {
  clearSession();
  ++login_serial_;
  last_servers_ = server_urls;
  last_user_ = user;
  login_trust_failure_.reset();
  user_ = user;
  password_ = password;
  for (const QString& s : server_urls) appendUnique(login_urls_, normalizeUrl(s));
  std::vector<QUrl> candidates = login_urls_;
  for (const QUrl& u : loadNodes(login_urls_)) appendUnique(candidates, u);
  setState(State::LoggingIn);
  // 평문 주소를 적었으면 보내지 않고 알린다(PRD 3039 「평문 주소 입력 거부」)
  for (const QUrl& u : login_urls_)
    if (!isSecure(u))
      return failLogin({0, QStringLiteral("plain_address"),
                        QStringLiteral("암호화하지 않은 주소로는 로그인하지 않는다(%1) — https 주소를 적는다").arg(u.toString())});
  attempt(Purpose::Login, std::move(candidates), 0,
          {0, QStringLiteral("no_server"), QStringLiteral("서버 주소가 없다")});
}

void SessionManager::logout() {
  if (state_ == State::Online) rest_->post(QStringLiteral("/api/v1/auth/logout"), json::object(), {});
  clearSession();
  setState(State::LoggedOut);
  emit signedOut();
}

void SessionManager::clearSession() {
  ++gen_;
  backoff_->stop();
  sse_->stop();
  refreshing_ = false;
  releaseHeld(offlineError());
  password_.fill(QChar(0));
  password_.clear();
  resume_secret_.fill(QChar(0));
  resume_secret_.clear();
  max_epoch_ = -1;  // 다른 세션 · 다른 클러스터의 epoch 를 끌고 가지 않는다
  user_.clear();
  must_rename_ = false;
  login_urls_.clear();
  info_ = {};
  url_ = QUrl();
  rest_->setToken({});
  rounds_ = 0;
  locked_ = false;
  session_ended_ = false;
}

void SessionManager::failLogin(const ApiError& error) {
  clearSession();
  setState(State::LoggedOut);
  emit loginFailed(error);
}

void SessionManager::recordTrustFailure(const QUrl& url, const QString& code) {
  const QString hp = TlsTrust::hostPort(url.host(), static_cast<quint16>(url.port(443)));
  addTrustFailure({hp, code, code == QLatin1String("tls_untrusted") ? TlsTrust::instance().untrustedFingerprint(hp) : QString(), wallUs()});
}

void SessionManager::addTrustFailure(const TrustFailure& failure) {
  for (TrustFailure& f : trust_failures_)
    if (f.host_port == failure.host_port && f.code == failure.code) {
      f = failure;
      return emit trustFailuresChanged();
    }
  trust_failures_.push_back(failure);
  emit trustFailuresChanged();
}

void SessionManager::setState(State s) {
  if (state_ == s) return;
  state_ = s;
  emit stateChanged(s);
}

void SessionManager::attempt(Purpose purpose, std::vector<QUrl> candidates, size_t index, ApiError last) {
  if (index == 0) round_trust_ = round_other_ = 0;
  if (index >= candidates.size()) {
    if (purpose == Purpose::Login) {
      failLogin(last);
    } else if (purpose == Purpose::Refresh) {
      refreshing_ = false;
      startFailover();
    } else if (round_trust_ > 0 && round_other_ == 0) {
      failLogin({0, QStringLiteral("failover_untrusted"),
                 QStringLiteral("모든 노드의 인증서를 믿을 수 없어 다시 연결하지 않았다 — 관리자에게 확인한 뒤 다시 로그인한다")});
    } else {
      backoff_->start(kBackoffMs[std::min<int>(rounds_++, static_cast<int>(std::size(kBackoffMs)) - 1)]);
    }
    return;
  }
  const QUrl url = candidates[index];
  // 서버가 알렸거나 전에 기억한 평문 노드에는 비밀번호를 보내지 않는다
  if (!isSecure(url)) return attempt(purpose, std::move(candidates), index + 1, std::move(last));
  const quint64 g = gen_;
  auth_->setBaseUrl(url);
  auth_->setTimeoutMs(rest_->timeoutMs());
  json body = nvr::dto::LoginRequest{ss(user_), ss(password_)};
  auth_->post(QStringLiteral("/api/v1/auth/login"), body,
              [this, g, purpose, candidates = std::move(candidates), index, url, last = std::move(last)](ApiResult r) mutable {
                if (g != gen_) return;
                if (r.ok) {
                  try {
                    auto resp = r.body.get<nvr::dto::LoginResponse>();
                    if (!resp.token.empty()) {
                      // must_rename 은 있을 때만 오는 필드(R12.2 `must_rename?`) — DTO 밖에서 읽는다
                      must_rename_ = r.body.value("must_rename", json(false)) == json(true);
                      resume_secret_ = QString::fromStdString(r.body.value("resume_secret", std::string()));
                      return onLoginOk(purpose, url, resp);
                    }
                  } catch (const json::exception&) {
                  }
                  r.error = {r.status, QStringLiteral("bad_json"), QStringLiteral("로그인 응답 형식이 틀렸다")};
                }
                // 처음 로그인은 401 · 403 이면 바로 실패(다른 노드도 같은 답을 한다). 장애 조치 · 재로그인 중에는
                // 401(자격 증명이 더는 맞지 않음)만 로그아웃으로 보고, 나머지는 다음 노드로 넘어간다.
                const int st = r.error.http_status;
                if (st == 401 || (purpose == Purpose::Login && st == 403)) return failLogin(r.error);
                // TLS 신뢰 실패(tls_*, R17.4): 사용자가 적은 주소면 거기서 멈추고 그 오류를 보인다. 장애 조치 · 재로그인 · 기억한
                // 노드면 그 노드만 건너뛴다(비밀번호는 가지 않았다).
                if (r.error.code.startsWith(QLatin1String("tls_"))) {
                  const QString hp = TlsTrust::hostPort(url.host(), static_cast<quint16>(url.port(443)));
                  const TrustFailure failure{hp, r.error.code,
                                             r.error.code == QLatin1String("tls_untrusted") ? TlsTrust::instance().untrustedFingerprint(hp) : QString(),
                                             wallUs()};
                  if (purpose == Purpose::Login && index < login_urls_.size()) {
                    login_trust_failure_ = failure;
                    return failLogin(r.error);
                  }
                  ++round_trust_;
                  addTrustFailure(failure);
                  if (g != gen_) return;  // 신호를 받은 쪽이 로그아웃 · 다시 로그인했다
                  return attempt(purpose, std::move(candidates), index + 1, std::move(last));
                }
                ++round_other_;
                attempt(purpose, std::move(candidates), index + 1, r.error);
              });
}

void SessionManager::onLoginOk(Purpose purpose, const QUrl& url, const nvr::dto::LoginResponse& r) {
  const QUrl prev = url_;
  info_ = r;
  url_ = url;
  rest_->setBaseUrl(url);
  rest_->setToken(qs(r.token));
  sse_->setBaseUrl(url);
  sse_->setToken(qs(r.token));
  saveNodes();
  rounds_ = 0;
  backoff_->stop();
  if (purpose == Purpose::Refresh) {
    refreshing_ = false;
    releaseHeld(std::nullopt);
    return;
  }
  sse_->start();
  setState(State::Online);
  if (purpose == Purpose::Login) {
    emit loggedIn();
    return;
  }
  if (prev != url) {
    const QString id = activeNodeId();
    QString role = QStringLiteral("active");
    for (const auto& n : info_.cluster.nodes)
      if (qs(n.id) == id && !n.role.empty()) role = qs(n.role);
    role[0] = role[0].toUpper();
    const QString name = id.isEmpty() ? url.authority() : id;
    emit failedOver(id, url, QStringLiteral("노드 %1(%2) 로 전환됨").arg(name, role));
  }
  emit sessionRestored();
}

void SessionManager::startFailover() {
  if (state_ != State::Online) return;
  ++gen_;  // 진행 중이던 조용한 재로그인 응답을 버린다
  refreshing_ = false;
  releaseHeld(offlineError());
  sse_->stop();
  rounds_ = 0;
  setState(State::Reconnecting);
  if (state_ == State::Reconnecting) runFailover();
}

void SessionManager::runFailover() {
  // 잠긴 동안은 probe(같은 세션이 살아 있는지), 아니면 세션 재개 — 어느 쪽이든 노드 발견으로 먼저 거른다(U-046 카드 3 · 비밀번호로
  // 몰래 새 세션을 만들지 않는다 — 카드 2a)
  discover(failoverCandidates(), 0, std::nullopt, -1, 0);
}

void SessionManager::discover(std::vector<QUrl> candidates, size_t index, std::optional<QUrl> best, qint64 best_epoch, int answered) {
  if (session_ended_) return;
  if (index == 0) {
    round_reached_.clear();
    round_unreachable_ = 0;
  }
  if (index >= candidates.size()) {
    if (answered == 0) {
      std::vector<QUrl> reached = std::move(round_reached_);
      return locked_ ? probe(std::move(reached), 0) : resumeAttempt(std::move(reached), 0);
    }
    round_unreachable_ = 0;
    if (best && best_epoch >= max_epoch_) return locked_ ? probe({*best}, 0) : resumeAttempt({*best}, 0);
    backoff_->start(kBackoffMs[0]);  // 받을 Active 가 아직 없다 — 1초마다 다시 묻는다
    return;
  }
  const QUrl url = candidates[index];
  if (!isSecure(url)) return discover(std::move(candidates), index + 1, best, best_epoch, answered);
  const quint64 g = gen_;
  auth_->setBaseUrl(url);
  auth_->setTimeoutMs(rest_->timeoutMs());
  auth_->get(QStringLiteral("/api/v1/cluster/whois"),
             [this, g, candidates = std::move(candidates), index, url, best, best_epoch, answered](ApiResult r) mutable {
               if (g != gen_) return;
               if (r.status == 0 && (r.error.code == QLatin1String("network") || r.error.code == QLatin1String("timeout"))) {
                 ++round_unreachable_;
                 if (url == url_ && !home_lost_ms_) home_lost_ms_ = monoUs() / 1000;  // probe 와 같은 단절 시각
               } else {
                 round_reached_.push_back(url);
                 if (url == url_) home_lost_ms_ = 0;  // 지금 노드가 다시 답한다 — probe 와 같게 단절 시각을 끈다
               }
               const json* st = r.ok && r.body.is_object() ? &r.body : nullptr;
               if (st && st->contains("state") && (*st)["state"].is_string() && st->contains("epoch") && (*st)["epoch"].is_number_integer()) {
                 ++answered;
                 const qint64 epoch = (*st)["epoch"].get<qint64>();
                 max_epoch_ = std::max(max_epoch_, epoch);
                 if ((*st)["state"] == "active" && epoch > best_epoch) best = url, best_epoch = epoch;
               }
               discover(std::move(candidates), index + 1, best, best_epoch, answered);
             });
}

void SessionManager::resumeAttempt(std::vector<QUrl> candidates, size_t index) {
  if (session_ended_) return;
  // 재개 비밀이 없으면(재개를 모르는 서버 · 응답에 없음) 잇지 못한다 — 재인증 카드로
  if (resume_secret_.isEmpty()) return setSessionEnded(true);
  if (index == 0) {
    round_trust_ = 0;
    round_other_ = std::exchange(round_unreachable_, 0);  // 노드 발견에서 닿지 않아 건너뛴 노드
  }
  if (index >= candidates.size()) {
    if (round_trust_ > 0 && round_other_ == 0)
      return failLogin({0, QStringLiteral("failover_untrusted"),
                        QStringLiteral("모든 노드의 인증서를 믿을 수 없어 다시 연결하지 않았다 — 관리자에게 확인한 뒤 다시 로그인한다")});
    backoff_->start(kBackoffMs[std::min<int>(rounds_++, static_cast<int>(std::size(kBackoffMs)) - 1)]);
    return;
  }
  const QUrl url = candidates[index];
  // 평문 노드에는 토큰 · 재개 비밀을 보내지 않는다(비밀번호와 같은 규칙)
  if (!isSecure(url)) return resumeAttempt(std::move(candidates), index + 1);
  const quint64 g = gen_;
  auth_->setBaseUrl(url);
  auth_->setTimeoutMs(rest_->timeoutMs());
  const json body = {{"token", ss(rest_->token())}, {"resume_secret", ss(resume_secret_)}};
  auth_->post(QStringLiteral("/api/v1/auth/resume"), body, [this, g, candidates = std::move(candidates), index, url](ApiResult r) mutable {
    if (g != gen_) return;
    if (r.ok) {
      try {
        auto resp = r.body.get<nvr::dto::LoginResponse>();
        if (!resp.token.empty()) {
          must_rename_ = r.body.value("must_rename", json(false)) == json(true);
          resume_secret_ = QString::fromStdString(r.body.value("resume_secret", std::string()));
          return onLoginOk(Purpose::Failover, url, resp);
        }
      } catch (const json::exception&) {
      }
    }
    // 401 reauth_required(복제되기 전의 장애 · 폐기 · 절대 만료) — 다른 노드도 같다. 로그아웃하지 않고 재인증을 기다린다
    if (r.status == 401) return setSessionEnded(true);
    if (r.error.code.startsWith(QLatin1String("tls_"))) {
      ++round_trust_;
      recordTrustFailure(url, r.error.code);
      if (g != gen_) return;
    } else {
      ++round_other_;  // 503 not_active · 연결 실패 · 그 밖 — 다음 노드
    }
    resumeAttempt(std::move(candidates), index + 1);
  });
}

void SessionManager::probe(std::vector<QUrl> candidates, size_t index) {
  if (session_ended_) return;
  if (index == 0) probe_401_ = probe_reached_ = 0;
  if (index >= candidates.size()) {
    // 닿은 노드가 모두 토큰을 모르면 세션이 끝난 것이다(세션이 복제되지 않는 이중화에서 Active 가 죽은 경우, K1)
    if (probe_reached_ > 0 && probe_401_ == probe_reached_) {
      ended_by_home_ = false;
      return setSessionEnded(true);
    }
    backoff_->start(kBackoffMs[std::min<int>(rounds_++, static_cast<int>(std::size(kBackoffMs)) - 1)]);
    return;
  }
  const QUrl url = candidates[index];
  if (!isSecure(url)) return probe(std::move(candidates), index + 1);
  const quint64 g = gen_;
  auth_->setBaseUrl(url);
  auth_->setTimeoutMs(rest_->timeoutMs());
  auth_->setToken(rest_->token());
  auth_->get(QStringLiteral("/api/v1/me"), [this, g, candidates = std::move(candidates), index, url](ApiResult r) mutable {
    if (g != gen_) return;
    if (r.ok || r.status == 403 || (r.status == 423 && r.error.code == QLatin1String("session_locked"))) return resumeOn(url);
    // 로그인한 노드가 토큰을 모른다고 하면 세션이 끝난 것이다 — 끝난 토큰을 되풀이해 보내지 않는다
    if (r.status == 401 && url == url_) {
      ended_by_home_ = true;
      return setSessionEnded(true);
    }
    if (r.error.code.startsWith(QLatin1String("tls_"))) {
      recordTrustFailure(url, r.error.code);  // 장애 조치와 같은 경고(토큰은 가지 않았다)
      if (g != gen_) return;
    } else if (url == url_) {
      // 끊겼으면 단절 시각을 켜고, 다시 답하면(5xx 라도) 끈다 — 살아 있는 세션 노드 옆의 401 을 세지 않게(재리뷰 n2)
      if (r.status == 0) {
        if (!home_lost_ms_) home_lost_ms_ = monoUs() / 1000;
      } else {
        home_lost_ms_ = 0;
      }
    } else if (r.status != 0) {
      // 401 은 세션을 알아야 할 노드의 것만 센다 — Standby 는 세션이 복제되지 않아 늘 401 이다(리뷰 M1). 로그인 응답에서 Active 였던 노드,
      // 또는 세션이 있던 노드에 승격 유예만큼 닿지 못한 뒤(새 Active 일 수 있음)의 다른 노드.
      const bool promoted = home_lost_ms_ && monoUs() / 1000 - home_lost_ms_ >= promotion_grace_ms_;
      if (r.status != 401 || promoted || knownActive(url)) {
        ++probe_reached_;
        if (r.status == 401) ++probe_401_;
      }
    }
    probe(std::move(candidates), index + 1);
  });
  auth_->setToken({});
}

void SessionManager::resumeOn(const QUrl& url) {
  home_lost_ms_ = 0;
  const bool moved = url != url_;
  url_ = url;
  rest_->setBaseUrl(url);
  sse_->setBaseUrl(url);
  rounds_ = 0;
  backoff_->stop();
  sse_->start();
  setState(State::Online);
  if (moved) emit failedOver(activeNodeId(), url, QStringLiteral("노드 %1 로 전환됨").arg(url.authority()));
  emit sessionRestored();
}

bool SessionManager::knownActive(const QUrl& url) const {
  for (const auto& n : info_.cluster.nodes)
    if (n.role == "active" && normalizeUrl(qs(n.url)) == url) return true;
  return false;
}

void SessionManager::setSessionEnded(bool ended) {
  if (session_ended_ == ended) return;
  session_ended_ = ended;
  emit sessionEndedChanged();
}

void SessionManager::unlockAttempt(std::vector<QUrl> candidates, size_t index, const QString& password,
                                   std::function<void(ApiError)> done, ApiError last) {
  if (index >= candidates.size()) return done(last);
  const QUrl url = candidates[index];
  if (!isSecure(url)) return unlockAttempt(std::move(candidates), index + 1, password, std::move(done), std::move(last));
  const quint64 g = gen_;
  auth_->setBaseUrl(url);
  auth_->setTimeoutMs(rest_->timeoutMs());
  auth_->post(QStringLiteral("/api/v1/auth/login"), json(nvr::dto::LoginRequest{ss(user_), ss(password)}),
              [this, g, candidates = std::move(candidates), index, url, password, done = std::move(done)](ApiResult r) mutable {
                if (g != gen_) return done(offlineError());
                if (r.ok) {
                  try {
                    auto resp = r.body.get<nvr::dto::LoginResponse>();
                    if (!resp.token.empty()) {
                      password_ = password;
                      resume_secret_ = QString::fromStdString(r.body.value("resume_secret", std::string()));
                      locked_ = false;
                      setSessionEnded(false);
                      onLoginOk(Purpose::Failover, url, resp);
                      return done({});
                    }
                  } catch (const json::exception&) {
                  }
                  r.error = {r.status, QStringLiteral("bad_json"), QStringLiteral("로그인 응답 형식이 틀렸다")};
                }
                if (r.error.code.startsWith(QLatin1String("tls_"))) recordTrustFailure(url, r.error.code);
                // 같은 사용자의 세션이 아직 살아 있다(세션 끝으로 잘못 봤다) — 확인을 다시 켜 같은 세션으로 잇는다(리뷰 M1)
                // 세션 노드가 내 토큰을 거절해 끝났으면(다른 단말의 force) 409 는 내 세션이 아니다 — 다시 잇지 않는다(재리뷰 N1)
                if (r.status == 409 && r.error.code == QLatin1String("session_exists") && !ended_by_home_) {
                  setSessionEnded(false);
                  home_lost_ms_ = 0;
                  backoff_->start(kBackoffMs[0]);
                  return done(r.error);
                }
                // 서버가 자격을 거절했으면 다른 노드도 같다. 연결 · 신뢰 실패 · 503 만 다음 노드로.
                if (r.status != 0 && r.status != 503) return done(r.error);
                unlockAttempt(std::move(candidates), index + 1, password, std::move(done), r.error);
              });
}

void SessionManager::setLocked(bool locked) {
  if (locked_ == locked) return;
  locked_ = locked;
  home_lost_ms_ = 0;
  if (!locked) return setSessionEnded(false);
  // 잠그기 전에 시작한 조용한 재로그인 · 장애 조치 로그인의 답은 버린다
  if (refreshing_) {
    ++gen_;
    refreshing_ = false;
    releaseHeld(offlineError());
  } else if (state_ == State::Reconnecting) {
    ++gen_;
    backoff_->stop();
    runFailover();
  }
}

void SessionManager::unlockWithLogin(const QString& password, std::function<void(ApiError)> done) {
  if (!locked_ || state_ != State::Reconnecting) return done(offlineError());
  ++gen_;  // 진행 중이던 확인(probe)의 답을 버린다
  backoff_->stop();
  // 실패하면 하던 대로 — 세션이 끝났으면 기다리고, 아니면 다시 확인한다
  unlockAttempt(failoverCandidates(), 0, password, [self = QPointer<SessionManager>(this), done = std::move(done)](ApiError e) {
    if (self && !e.code.isEmpty() && self->locked_ && self->state_ == State::Reconnecting && !self->session_ended_) self->backoff_->start(kBackoffMs[0]);
    done(e);
  }, offlineError());
}

void SessionManager::reportConnectionLost(const QString&) { startFailover(); }

std::vector<QUrl> SessionManager::failoverCandidates() const {
  std::vector<QUrl> out;
  for (const auto& n : info_.cluster.nodes)
    if (n.role == "active") appendUnique(out, normalizeUrl(qs(n.url)));
  for (const auto& n : info_.cluster.nodes) appendUnique(out, normalizeUrl(qs(n.url)));
  for (const QUrl& u : login_urls_) appendUnique(out, u);
  return out;
}

void SessionManager::releaseHeld(std::optional<ApiError> err) {
  auto held = std::move(held_);
  held_.clear();
  for (auto& resume : held) resume(err);
}

QList<nvr::dto::ClusterNode> SessionManager::nodes() const {
  return QList<nvr::dto::ClusterNode>(info_.cluster.nodes.begin(), info_.cluster.nodes.end());
}

QString SessionManager::activeNodeId() const {
  for (const auto& n : info_.cluster.nodes)
    if (normalizeUrl(qs(n.url)) == url_) return qs(n.id);
  // 노드가 알린 url 과 사용자가 쓴 주소가 다를 수 있다(이름 · IP) — 그때는 active 노드로 본다.
  for (const auto& n : info_.cluster.nodes)
    if (n.role == "active") return qs(n.id);
  return {};
}

bool SessionManager::hasGlobalPermission(const QString& perm) const {
  const std::string p = ss(perm);
  return std::find(info_.permissions.begin(), info_.permissions.end(), p) != info_.permissions.end();
}

void SessionManager::fetchMediaEndpoint(const QString& camera, const QString& mode, int64_t from_us, int64_t to_us,
                                        std::function<void(std::optional<MediaEndpoint>, ApiError)> done) {
  QString q = QStringLiteral("/api/v1/cameras/%1/media-endpoint?mode=%2")
                  .arg(QString::fromLatin1(QUrl::toPercentEncoding(camera)), mode);
  if (mode == QLatin1String("playback")) q += QStringLiteral("&from=%1&to=%2").arg(from_us).arg(to_us);
  rest_->get(q, [this, done = std::move(done)](ApiResult r) {
    MediaEndpoint ep;
    ep.token = rest_->token();
    if (r.ok && r.body.is_object()) {
      const json eps = r.body.value("endpoints", json::array());
      if (eps.is_array() && !eps.empty() && eps[0].is_object()) {
        const json& e = eps[0];
        const QString media = qs(e.value("url", std::string()));
        if (plainMediaUrl(media)) return done(std::nullopt, plainMediaError(r.status));
        auto hp = parseMediaUrl(media, url_);
        if (hp) {
          std::tie(ep.host, ep.port) = *hp;
          ep.node_id = qs(e.value("node_id", std::string()));
          if (e.contains("from_us") && e["from_us"].is_number_integer()) ep.from_us = e["from_us"].get<int64_t>();
          if (e.contains("to_us") && e["to_us"].is_number_integer()) ep.to_us = e["to_us"].get<int64_t>();
          ep.ticket = qs(r.body.value("ticket", std::string()));
          return done(ep, {});
        }
      }
      return done(std::nullopt, {r.status, QStringLiteral("bad_json"), QStringLiteral("media-endpoint 응답 형식이 틀렸다")});
    }
    if (r.status != 404 && r.status != 405 && r.status != 501) return done(std::nullopt, r.error);
    // 서버가 media-endpoint 를 모른다 — 로그인 노드의 Media 주소에 token HELLO 로 붙는다.
    ep.node_id = activeNodeId();
    std::optional<std::pair<QString, quint16>> hp;
    for (const auto& n : info_.cluster.nodes)
      if (qs(n.id) == ep.node_id) {
        if (plainMediaUrl(qs(n.media))) return done(std::nullopt, plainMediaError(r.status));
        hp = parseMediaUrl(qs(n.media), url_);
      }
    if (!hp) hp = parseMediaUrl(url_.host(), url_);  // REST 호스트:7081
    std::tie(ep.host, ep.port) = hp.value_or(std::make_pair(url_.host(), quint16(7081)));
    done(ep, {});
  });
}

void SessionManager::fetchPlaybackPlan(const QString& camera, int64_t from_us, int64_t to_us,
                                       std::function<void(std::vector<MediaEndpoint>, ApiError)> done) {
  const QString q = QStringLiteral("/api/v1/cameras/%1/media-endpoint?mode=playback&from=%2&to=%3")
                        .arg(QString::fromLatin1(QUrl::toPercentEncoding(camera)))
                        .arg(from_us)
                        .arg(to_us);
  rest_->get(q, [this, camera, from_us, to_us, done = std::move(done)](ApiResult r) mutable {
    const json eps = r.ok && r.body.is_object() ? r.body.value("endpoints", json::array()) : json();
    if (!eps.is_array() || eps.empty()) {
      // 옛 서버 · 오류 — 한 endpoint 규칙(폴백 · 오류 판정)을 그대로 쓴다
      return fetchMediaEndpoint(camera, QStringLiteral("playback"), from_us, to_us,
                                [done = std::move(done)](std::optional<MediaEndpoint> ep, ApiError err) {
                                  done(ep ? std::vector<MediaEndpoint>{*ep} : std::vector<MediaEndpoint>{}, err);
                                });
    }
    const auto parse = [this](const json& e, MediaEndpoint& out) {
      if (!e.is_object()) return false;
      const auto hp = parseMediaUrl(qs(e.value("url", std::string())), url_);
      if (!hp) return false;
      std::tie(out.host, out.port) = *hp;
      out.node_id = qs(e.value("node_id", std::string()));
      if (e.contains("from_us") && e["from_us"].is_number_integer()) out.from_us = e["from_us"].get<int64_t>();
      if (e.contains("to_us") && e["to_us"].is_number_integer()) out.to_us = e["to_us"].get<int64_t>();
      out.ticket = qs(e.value("ticket", std::string()));
      out.token = rest_->token();
      return true;
    };
    std::vector<MediaEndpoint> plan;
    for (const json& e : eps) {
      if (e.is_object() && plainMediaUrl(qs(e.value("url", std::string())))) return done({}, plainMediaError(r.status));
      MediaEndpoint ep;
      if (!parse(e, ep)) return done({}, {r.status, QStringLiteral("bad_json"), QStringLiteral("media-endpoint 응답 형식이 틀렸다")});
      for (const json& a : e.value("alternates", json::array())) {
        MediaEndpoint alt;
        if (parse(a, alt)) ep.alternates.push_back(std::move(alt));  // 평문 · 틀린 대안은 버린다
      }
      plan.push_back(std::move(ep));
    }
    if (plan.front().ticket.isEmpty()) plan.front().ticket = qs(r.body.value("ticket", std::string()));  // 옛 서버: 맨 위 ticket
    done(std::move(plan), {});
  });
}

void SessionManager::saveNodes() const {
  QSaveFile f(nodesPath());
  if (!f.open(QIODevice::WriteOnly)) return;
  f.write(toBytes(json{{"version", 2}, {"nodes", info_.cluster.nodes}}));
  f.commit();
}

std::vector<QUrl> SessionManager::loadNodes(const std::vector<QUrl>& site) {
  std::vector<QUrl> out;
  QFile f(nodesPath());
  if (!f.open(QIODevice::ReadOnly)) return out;
  auto j = parseJson(f.readAll());
  if (!j || !j->is_object() || !(*j)["nodes"].is_array()) return out;
  // 판 표시 없는 옛 파일 — 평문 시절 응답에 끼워 넣어진 노드가 있을 수 있어 쓰지 않는다(다음 로그인이 새로 쓴다)
  if (!(*j)["version"].is_number_integer() || (*j)["version"].get<int>() != 2) return out;
  for (const json& n : (*j)["nodes"])
    if (n.is_object()) appendUnique(out, normalizeUrl(qs(n.value("url", std::string()))));
  // 다른 사이트의 노드 — 적은 주소가 하나도 이 목록에 없으면 이 로그인의 후보가 아니다
  const bool same_site = std::any_of(site.begin(), site.end(), [&](const QUrl& u) { return std::find(out.begin(), out.end(), u) != out.end(); });
  if (!same_site) out.clear();
  return out;
}

}  // namespace nvr::client::net
