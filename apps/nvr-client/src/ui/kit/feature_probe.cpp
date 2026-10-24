#include "ui/kit/feature_probe.h"

#include <QObject>
#include <QPointer>

#include "ui/kit/screen_state.h"

namespace nvr::client::ui::kit {

Probe classifyProbe(const net::ApiResult& result) {
  if (result.ok) return Probe::Available;
  switch (result.error.http_status) {
    case 404:
    case 405:
    case 501: return Probe::ServerPending;
    case 403: return Probe::NoPermission;
    default: return Probe::Error;
  }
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
