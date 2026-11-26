#include "screens/live/live_rotation.h"

#include <algorithm>

#include <QCoreApplication>
#include <QEvent>

#include "common/json_util.h"
#include "layout/layout_model.h"

namespace nvr::client::screens::live {
namespace {

// 그리드 편집(S2-06 "입력 30초 동안 멈춤")이 layout 의 live 절에 남긴다(grid_draft.cpp 와 같은 키 · 기본값)
bool pauseOnInput(const layout::Layout& l) {
  const auto live = l.extra.find("live");
  if (live == l.extra.end() || !live->is_object()) return true;
  const auto v = live->find("pause_on_input");
  return v == live->end() || !v->is_boolean() || v->get<bool>();
}

// 그리드 편집의 「분리 창도 각자 순환」(grid_draft.cpp 와 같은 키 · 기본값 끔)
bool rotateWindowsOf(const layout::Layout& l) {
  const auto live = l.extra.find("live");
  if (live == l.extra.end() || !live->is_object()) return false;
  const auto v = live->find("rotate_windows");
  return v != live->end() && v->is_boolean() && v->get<bool>();
}

}  // namespace

TabRotation::TabRotation(layout::LayoutModel* model, QObject* parent) : QObject(parent), model_(model) {
  timer_.setInterval(1000);
  connect(&timer_, &QTimer::timeout, this, &TabRotation::tick);
  timer_.start();
  was_enabled_ = enabled();
  // 탭이 바뀌면(사람이 바꿔도) 그 탭의 머무는 시간부터 다시 센다
  connect(model_, &layout::LayoutModel::activeTabChanged, this, [this] {
    cancelPrefetch();
    restart();
  });
  connect(model_, &layout::LayoutModel::changed, this, [this] {
    if (enabled() && !was_enabled_) {  // 순환을 켜는 입력이 곧바로 멈추지 않게
      input_hold_ = 0;
      event_hold_ = 0;
      after_alarm_ = false;
    }
    was_enabled_ = enabled();
    if (!enabled()) remaining_ = 0;
    else if (remaining_ <= 0) restart();
    if (!enabled() || prefetch_tab_ != nextTab()) cancelPrefetch();
    emitStatus();
  });
  if (qApp) qApp->installEventFilter(this);
  restart();
}

bool TabRotation::enabled() const { return model_->layout().rotation_enabled; }

bool TabRotation::held() const { return enabled() && alarm_pending_ && model_->layout().pause_on_event; }

bool TabRotation::inputHeld() const {
  return enabled() && input_hold_ > 0 && (after_alarm_ || pauseOnInput(model_->layout()));
}

bool TabRotation::eventHeld() const { return enabled() && event_hold_ > 0 && model_->layout().pause_on_event; }

bool TabRotation::rotateWindows() const { return rotateWindowsOf(model_->layout()) && windows_.tabs && windows_.retarget; }

QStringList TabRotation::windowTabs() const { return rotateWindows() ? windows_.tabs() : QStringList{}; }

QString TabRotation::statusText() const {
  if (!enabled()) return {};
  if (held()) return QStringLiteral("순환 멈춤 · 심각 알람 처리 대기");
  if (eventHeld()) return QStringLiteral("순환 멈춤 · 이벤트 · %1초 뒤 재개").arg(event_hold_);
  if (inputHeld()) return QStringLiteral("순환 멈춤 · 입력 없으면 %1초 뒤 재개").arg(input_hold_);
  return QStringLiteral("다음 탭까지 %1초").arg(std::max(0, remaining_));
}

void TabRotation::setAlarmPending(bool pending) {
  if (alarm_pending_ == pending) return;
  const bool was_held = held();
  alarm_pending_ = pending;
  if (held()) cancelPrefetch();
  if (was_held && !pending) {
    input_hold_ = kInputHoldS;
    after_alarm_ = true;
  }
  emitStatus();
}

void TabRotation::noteInput() {
  input_hold_ = kInputHoldS;
  if (!inputHeld()) return;
  cancelPrefetch();
  emitStatus();
}

bool TabRotation::onScreen(const QString& camera) const {
  if (camera.isEmpty()) return false;
  const std::string id = ss(camera);
  QStringList tabs = windowTabs();
  tabs << qs(model_->layout().active_tab);
  for (const QString& tab : tabs)
    if (const layout::Tab* t = model_->tab(tab))
      for (const layout::Cell& c : t->grid.cells)
        if (c.camera && *c.camera == id) return true;
  return false;
}

void TabRotation::noteEvent(const QString& camera) {
  if (!enabled() || !model_->layout().pause_on_event || event_hold_ > 0 || !onScreen(camera)) return;
  event_hold_ = kEventHoldS;
  cancelPrefetch();
  emitStatus();
}

void TabRotation::emitStatus() {
  const QString text = statusText();
  const bool held_now = held();
  if (text == shown_ && held_now == shown_held_) return;
  shown_ = text;
  shown_held_ = held_now;
  emit statusChanged();
}

bool TabRotation::eventFilter(QObject* watched, QEvent* event) {
  switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::Shortcut:  // 창 단축키로 잡힌 키에는 KeyPress 가 오지 않는다
    case QEvent::MouseButtonPress:
    case QEvent::Wheel: noteInput(); break;
    default: break;
  }
  return QObject::eventFilter(watched, event);
}

void TabRotation::restart() {
  const layout::Tab* t = model_->tab(qs(model_->layout().active_tab));
  remaining_ = enabled() && t ? std::max(1, t->dwell_s) : 0;
  maybePrefetch();
  emitStatus();
}

QString TabRotation::nextTab() const { return nextFreeTab(qs(model_->layout().active_tab), windowTabs()); }

QString TabRotation::nextFreeTab(const QString& from, const QStringList& used) const {
  const auto& tabs = model_->layout().tabs;
  const int n = static_cast<int>(tabs.size());
  int at = 0;
  while (at < n && qs(tabs[static_cast<size_t>(at)].id) != from) ++at;
  for (int step = 1; step < n; ++step) {
    const layout::Tab& next = tabs[static_cast<size_t>((at + step) % n)];
    if (next.in_rotation && !used.contains(qs(next.id))) return qs(next.id);
  }
  return {};
}

void TabRotation::tickWindows() {
  if (!rotateWindows()) {
    window_remaining_.clear();
    return;
  }
  QStringList used = windows_.tabs();
  const QStringList open = used;
  used << qs(model_->layout().active_tab);
  QHash<QString, int> left;
  for (const QString& from : open) {
    const layout::Tab* t = model_->tab(from);
    if (!t || !t->in_rotation) continue;  // 순환에서 뺀 탭을 띄운 창은 그대로
    const int now = window_remaining_.value(from, std::max(1, t->dwell_s)) - 1;
    if (now > 0) {
      left[from] = now;
      continue;
    }
    const QString to = nextFreeTab(from, used);
    if (to.isEmpty() || !windows_.retarget(from, to)) {
      left[from] = std::max(1, t->dwell_s);
      continue;
    }
    used.removeOne(from);
    used << to;
    left[to] = std::max(1, model_->tab(to)->dwell_s);
  }
  window_remaining_ = left;
}

void TabRotation::maybePrefetch() {
  if (!enabled() || held() || inputHeld() || eventHeld() || !prefetch_tab_.isEmpty() || remaining_ > kPrefetchLeadS) return;
  prefetch_tab_ = nextTab();
  if (!prefetch_tab_.isEmpty()) emit prefetchRequested(prefetch_tab_);
}

void TabRotation::cancelPrefetch() {
  if (prefetch_tab_.isEmpty() || prefetch_tab_ == qs(model_->layout().active_tab)) return;
  prefetch_tab_.clear();
  // 다시 셀 때 미리 연결할 시간을 남긴다
  if (enabled()) remaining_ = std::max(remaining_, kPrefetchLeadS + 1);
  emit prefetchEnded();
}

void TabRotation::tick() {
  if (!prefetch_tab_.isEmpty() && prefetch_tab_ == qs(model_->layout().active_tab)) {
    prefetch_tab_.clear();  // 넘어온 탭의 그리드가 다 이어받았다 — 쓰지 않은 것을 버린다
    emit prefetchEnded();
  }
  if (!enabled()) return;
  const bool input_held = inputHeld(), event_held = eventHeld();
  if (input_hold_ > 0 && --input_hold_ == 0) after_alarm_ = false;
  if (event_hold_ > 0) --event_hold_;
  if (held() || input_held || event_held) return emitStatus();
  tickWindows();  // 창이 먼저 — 메인은 그 뒤 창에 떠 있는 탭을 건너뛴다
  if (--remaining_ > 0) {
    maybePrefetch();
    emitStatus();
    return;
  }
  const QString next = nextTab();
  if (next.isEmpty()) return restart();  // 넘어갈 탭이 없으면 같은 탭에서 다시 센다
  model_->setActiveTab(next);            // → restart
}

}  // namespace nvr::client::screens::live
