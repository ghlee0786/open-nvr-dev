#include "net/session_manager.h"

#include <algorithm>

#include <QFile>
#include <QSaveFile>
#include <QTimer>

#include "common/json_util.h"
#include "common/paths.h"
#include "net/tls_trust.h"

namespace nvr::client::net {

using nlohmann::json;

namespace {

constexpr int kBackoffMs[] = {1000, 2000, 5000};

QString nodesPath() { return appDataDir() + QStringLiteral("/nodes.json"); }

// "host:port" 처럼 scheme 이 없으면 http 로 본다.
QUrl normalizeUrl(const QString& s) {
  QString t = s.trimmed();
  if (t.isEmpty()) return {};
  if (!t.contains(QLatin1String("://"))) t.prepend(QLatin1String("http://"));
  QUrl u(t);
  return u.isValid() && !u.host().isEmpty() ? normalizedBaseUrl(u) : QUrl();
}

void appendUnique(std::vector<QUrl>& out, const QUrl& u) {
  if (u.isValid() && !u.isEmpty() && std::find(out.begin(), out.end(), u) == out.end()) out.push_back(u);
}

// "tls://host:port" · "tcp://host:port" · "host:port" · "host" → (host, port). 0.0.0.0 · :: 같은 '모든 주소' 는 REST 호스트로
// 바꾼다. TLS 여부는 scheme 이 정하고(tls · ssl · tcps = TLS, tcp = 평문), 없으면 REST 를 따른다(https 면 TLS).
// MediaConnection 이 주소만 받고도 TLS 로 붙도록 TlsTrust 에 적어 둔다.
std::optional<std::pair<QString, quint16>> parseMediaUrl(const QString& s, const QUrl& rest) {
  QString t = s.trimmed();
  if (t.isEmpty()) return std::nullopt;
  const bool has_scheme = t.contains(QLatin1String("://"));
  if (!has_scheme) t.prepend(QLatin1String("tcp://"));
  const QUrl u(t);
  QString host = u.host();
  if (!u.isValid() || host.isEmpty()) return std::nullopt;
  if (host == QLatin1String("0.0.0.0") || host == QLatin1String("::")) host = rest.host();
  const quint16 port = static_cast<quint16>(u.port(7081));
  const QString scheme = u.scheme().toLower();
  const bool tls = has_scheme ? scheme == QLatin1String("tls") || scheme == QLatin1String("ssl") || scheme == QLatin1String("tcps")
                              : rest.scheme() == QLatin1String("https");
  // 이 주소를 알린 REST 서버 — 로그인 때 확인한 지문을 같은 호스트의 Media 에도 쓴다(R17.4)
  TlsTrust::instance().setMediaTls(host, port, tls,
                                   rest.scheme() == QLatin1String("https")
                                       ? TlsTrust::hostPort(rest.host(), static_cast<quint16>(rest.port(443)))
                                       : QString());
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
    if (state_ == State::Reconnecting) attempt(Purpose::Failover, failoverCandidates(), 0, {});
  });
  connect(rest_, &RestClient::connectionLost, this, [this] { startFailover(); });
  connect(rest_, &RestClient::notActive, this, [this] { startFailover(); });
  connect(sse_, &SseClient::disconnected, this, &SessionManager::startFailover);
  connect(sse_, &SseClient::event, this, &SessionManager::sseEvent);
  // 401(토큰 만료) — 같은 자격 증명으로 조용히 다시 로그인하고 원래 요청을 한 번 다시 보낸다.
  rest_->setAuthRecovery([this](RestClient::Resume resume) {
    if (state_ != State::Online) return false;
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
  user_ = user;
  password_ = password;
  for (const QString& s : server_urls) appendUnique(login_urls_, normalizeUrl(s));
  std::vector<QUrl> candidates = login_urls_;
  for (const QUrl& u : loadNodes()) appendUnique(candidates, u);
  setState(State::LoggingIn);
  attempt(Purpose::Login, std::move(candidates), 0,
          {0, QStringLiteral("no_server"), QStringLiteral("서버 주소가 없다")});
}

void SessionManager::logout() {
  if (state_ == State::Online) rest_->post(QStringLiteral("/api/v1/auth/logout"), json::object(), {});
  clearSession();
  setState(State::LoggedOut);
}

void SessionManager::clearSession() {
  ++gen_;
  backoff_->stop();
  sse_->stop();
  refreshing_ = false;
  releaseHeld(offlineError());
  password_.fill(QChar(0));
  password_.clear();
  user_.clear();
  login_urls_.clear();
  info_ = {};
  url_ = QUrl();
  rest_->setToken({});
  rounds_ = 0;
}

void SessionManager::setState(State s) {
  if (state_ == s) return;
  state_ = s;
  emit stateChanged(s);
}

void SessionManager::attempt(Purpose purpose, std::vector<QUrl> candidates, size_t index, ApiError last) {
  if (index >= candidates.size()) {
    if (purpose == Purpose::Login) {
      clearSession();
      setState(State::LoggedOut);
      emit loginFailed(last);
    } else if (purpose == Purpose::Refresh) {
      refreshing_ = false;
      startFailover();
    } else {
      backoff_->start(kBackoffMs[std::min<int>(rounds_++, static_cast<int>(std::size(kBackoffMs)) - 1)]);
    }
    return;
  }
  const QUrl url = candidates[index];
  const quint64 g = gen_;
  auth_->setBaseUrl(url);
  auth_->setTimeoutMs(rest_->timeoutMs());
  json body = nvr::dto::LoginRequest{ss(user_), ss(password_)};
  auth_->post(QStringLiteral("/api/v1/auth/login"), body,
              [this, g, purpose, candidates = std::move(candidates), index, url](ApiResult r) mutable {
                if (g != gen_) return;
                if (r.ok) {
                  try {
                    auto resp = r.body.get<nvr::dto::LoginResponse>();
                    if (!resp.token.empty()) return onLoginOk(purpose, url, resp);
                  } catch (const json::exception&) {
                  }
                  r.error = {r.status, QStringLiteral("bad_json"), QStringLiteral("로그인 응답 형식이 틀렸다")};
                }
                // 처음 로그인은 401 · 403 이면 바로 실패(다른 노드도 같은 답을 한다). 장애 조치 · 재로그인 중에는
                // 401(자격 증명이 더는 맞지 않음)만 로그아웃으로 보고, 나머지는 다음 노드로 넘어간다.
                const int st = r.error.http_status;
                if (st == 401 || (purpose == Purpose::Login && st == 403)) {
                  clearSession();
                  setState(State::LoggedOut);
                  emit loginFailed(r.error);
                  return;
                }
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
  if (state_ == State::Reconnecting) attempt(Purpose::Failover, failoverCandidates(), 0, {});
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
        auto hp = parseMediaUrl(qs(e.value("url", std::string())), url_);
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
      if (qs(n.id) == ep.node_id) hp = parseMediaUrl(qs(n.media), url_);
    if (!hp) hp = parseMediaUrl(url_.host(), url_);  // REST 호스트:7081 — TLS 여부는 REST 를 따른다
    std::tie(ep.host, ep.port) = hp.value_or(std::make_pair(url_.host(), quint16(7081)));
    done(ep, {});
  });
}

void SessionManager::saveNodes() const {
  QSaveFile f(nodesPath());
  if (!f.open(QIODevice::WriteOnly)) return;
  f.write(toBytes(json{{"nodes", info_.cluster.nodes}}));
  f.commit();
}

std::vector<QUrl> SessionManager::loadNodes() {
  std::vector<QUrl> out;
  QFile f(nodesPath());
  if (!f.open(QIODevice::ReadOnly)) return out;
  auto j = parseJson(f.readAll());
  if (!j || !j->is_object() || !(*j)["nodes"].is_array()) return out;
  for (const json& n : (*j)["nodes"])
    if (n.is_object()) appendUnique(out, normalizeUrl(qs(n.value("url", std::string()))));
  return out;
}

}  // namespace nvr::client::net
