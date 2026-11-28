#include "ui/kit/feature_probe.h"

#include <QObject>
#include <QPointer>
#include <nlohmann/json.hpp>

#include "ui/kit/screen_state.h"

namespace nvr::client::ui::kit {

namespace {

// 서버 오류 형식 {"error":{"code","message","details":{"reason"}}} 에 reason 이 있나 — 핸들러가 항목 없음을 알린 404
bool hasReason(const nlohmann::json& body) {
  if (!body.is_object()) return false;
  const auto e = body.find("error");
  if (e == body.end() || !e->is_object()) return false;
  const auto d = e->find("details");
  if (d == e->end() || !d->is_object()) return false;
  const auto r = d->find("reason");
  return r != d->end() && r->is_string() && !r->get<std::string>().empty();
}

Probe byStatus(int status, const nlohmann::json& body) {
  switch (status) {
    case 404: return hasReason(body) ? Probe::Error : Probe::ServerPending;
    case 405:
    case 501: return Probe::ServerPending;
    case 403: return Probe::NoPermission;
    default: return status >= 200 && status < 300 ? Probe::Available : Probe::Error;
  }
}

}  // namespace

Probe classifyProbe(const net::ApiResult& result) {
  if (result.ok) return Probe::Available;
  return byStatus(result.error.http_status, result.body);
}

Probe classifyStatus(int http_status, const QByteArray& body) {
  if (http_status >= 200 && http_status < 300) return Probe::Available;
  return byStatus(http_status, nlohmann::json::parse(body.constData(), body.constData() + body.size(), nullptr, false));
}

void featureProbe(net::RestClient* rest, const QString& path, QObject* context,
                  std::function<void(Probe, const net::ApiResult&)> done) {
  QPointer<QObject> alive(context);
  rest->get(path, [alive, done = std::move(done)](net::ApiResult r) {
    if (alive) done(classifyProbe(r), r);
  });
}

bool applyProbe(ScreenState* state, Probe probe, const net::ApiResult& result, const QStringList& endpoints,
                const QString& permission) {
  switch (probe) {
    case Probe::Available: return true;
    case Probe::ServerPending: state->showServerPending(endpoints); break;
    case Probe::NoPermission: state->showNoPermission(permission); break;
    case Probe::Error:
      state->showError(result.error.http_status == 0
                           ? QStringLiteral("서버에 연결하지 못했습니다")
                           : (result.error.message.isEmpty() ? QStringLiteral("불러오지 못했습니다") : result.error.message));
      break;
  }
  return false;
}

}  // namespace nvr::client::ui::kit
