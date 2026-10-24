#include "net/rest_layout_remote.h"

#include "net/session_manager.h"

namespace nvr::client::net {

using nlohmann::json;
using Status = LayoutRemoteResult::Status;

namespace {

const QString kPath = QStringLiteral("/api/v1/me/layout");

LayoutRemoteResult offline() {
  return {Status::Offline, {}, QStringLiteral("offline"), QStringLiteral("서버에 연결되어 있지 않다")};
}

LayoutRemoteResult toLayoutResult(const ApiResult& r) {
  if (r.ok) return {Status::Ok, r.body, {}, {}};
  // 503 not_active 는 SessionManager 가 장애 조치를 시작했다는 뜻 — 재접속 뒤 다시 올리도록 Offline 으로 본다.
  if (r.error.http_status == 0 || (r.status == 503 && r.error.code == QLatin1String("not_active")))
    return {Status::Offline, {}, r.error.code, r.error.message};
  if (r.status == 409)
    return {Status::Conflict, r.body.is_object() ? r.body.value("layout", json()) : json(), r.error.code,
            r.error.message};
  return {Status::Error, {}, r.error.code, r.error.message};
}

}  // namespace

RestLayoutRemote::RestLayoutRemote(SessionManager* session, QObject* parent)
    : ILayoutRemote(parent), session_(session), online_(session->state() == SessionManager::State::Online) {
  connect(session_, &SessionManager::stateChanged, this, [this](SessionManager::State s) {
    const bool on = s == SessionManager::State::Online;
    if (on == online_) return;
    online_ = on;
    emit onlineChanged(on);
  });
}

bool RestLayoutRemote::online() const { return online_; }

void RestLayoutRemote::fetch(std::function<void(LayoutRemoteResult)> done) {
  if (!online_) return done(offline());
  session_->rest()->get(kPath, [done = std::move(done)](ApiResult r) { done(toLayoutResult(r)); });
}

void RestLayoutRemote::put(const json& layout, int64_t if_match, std::function<void(LayoutRemoteResult)> done) {
  if (!online_) return done(offline());
  session_->rest()->put(kPath, layout, [done = std::move(done)](ApiResult r) { done(toLayoutResult(r)); },
                        {{"If-Match", QByteArray::number(static_cast<qlonglong>(if_match))}});
}

}  // namespace nvr::client::net
