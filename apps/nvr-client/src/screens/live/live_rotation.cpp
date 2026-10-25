#include "screens/live/live_rotation.h"

#include <algorithm>

#include "common/json_util.h"
#include "layout/layout_model.h"

namespace nvr::client::screens::live {

TabRotation::TabRotation(layout::LayoutModel* model, QObject* parent) : QObject(parent), model_(model) {
  timer_.setInterval(1000);
  connect(&timer_, &QTimer::timeout, this, &TabRotation::tick);
  timer_.start();
  // 탭이 바뀌면(사람이 바꿔도) 그 탭의 머무는 시간부터 다시 센다
  connect(model_, &layout::LayoutModel::activeTabChanged, this, &TabRotation::restart);
  connect(model_, &layout::LayoutModel::changed, this, [this] {
    if (!enabled()) remaining_ = 0;
    else if (remaining_ <= 0) restart();
    emit statusChanged();
  });
  restart();
}

bool TabRotation::enabled() const { return model_->layout().rotation_enabled; }

bool TabRotation::held() const { return enabled() && alarm_pending_ && model_->layout().pause_on_event; }

QString TabRotation::statusText() const {
  if (!enabled()) return {};
  if (held()) return QStringLiteral("순환 멈춤 · 심각 알람 처리 대기");
  return QStringLiteral("다음 탭까지 %1초").arg(std::max(0, remaining_));
}

void TabRotation::setAlarmPending(bool pending) {
  if (alarm_pending_ == pending) return;
  alarm_pending_ = pending;
  emit statusChanged();
}

void TabRotation::restart() {
  const layout::Tab* t = model_->tab(qs(model_->layout().active_tab));
  remaining_ = enabled() && t ? std::max(1, t->dwell_s) : 0;
  emit statusChanged();
}

void TabRotation::tick() {
  if (!enabled() || held()) return;
  if (--remaining_ > 0) {
    emit statusChanged();
    return;
  }
  const auto& tabs = model_->layout().tabs;
  const int n = static_cast<int>(tabs.size());
  int at = 0;
  while (at < n && tabs[static_cast<size_t>(at)].id != model_->layout().active_tab) ++at;
  for (int step = 1; step < n; ++step) {
    const layout::Tab& next = tabs[static_cast<size_t>((at + step) % n)];
    if (!next.in_rotation) continue;
    model_->setActiveTab(qs(next.id));  // → restart
    return;
  }
  restart();  // 넘어갈 탭이 없으면 같은 탭에서 다시 센다
}

}  // namespace nvr::client::screens::live
