#include "screens/multimonitor/window_actions.h"

#include <QAction>
#include <QEvent>
#include <QKeySequence>
#include <QSettings>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "common/paths.h"
#include "layout/layout_model.h"
#include "monitors/window_manager.h"
#include "screens/multimonitor/arrange_logic.h"
#include "screens/screen_host.h"
#include "ui/main_window.h"

namespace nvr::client::screens::multimonitor {

namespace {

const QString kFullscreenKey = QStringLiteral("monitors/send_fullscreen");
const QString kAlarmKey = QStringLiteral("monitors/alarm_monitor");

QSettings clientIni() { return QSettings(appDataDir() + QStringLiteral("/client.ini"), QSettings::IniFormat); }

const QString kMainKey = QStringLiteral("monitors/main_monitor");

std::vector<MonitorItem> currentItems(monitors::WindowManager* windows) {
  if (!windows || !windows->screenSource()) return {};
  const monitors::ScreenSource* src = windows->screenSource();
  return monitorItems(src->screens(), src->primary(), windows->windows(), rememberedScreens());
}

std::optional<monitors::ScreenRef> loadRef(const QString& key) {
  const QString text = clientIni().value(key).toString();
  if (text.isEmpty()) return std::nullopt;
  const auto j = nlohmann::json::parse(text.toStdString(), nullptr, false);
  if (j.is_discarded() || !j.is_object()) return std::nullopt;
  const monitors::ScreenRef ref = portableRef(monitors::screenRefFromJson(j));
  if (isEmptyRef(ref)) return std::nullopt;
  return ref;
}

}  // namespace

std::optional<monitors::ScreenRef> loadAlarmMonitor() { return loadRef(kAlarmKey); }

std::optional<monitors::ScreenRef> loadMainMonitor() { return loadRef(kMainKey); }

void saveMainMonitor(const std::optional<monitors::ScreenRef>& ref) {
  QSettings ini = clientIni();
  if (ref && !isEmptyRef(*ref))
    ini.setValue(kMainKey, QString::fromStdString(monitors::toJson(portableRef(*ref)).dump()));
  else
    ini.remove(kMainKey);
}

std::vector<monitors::ScreenRef> rememberedScreens() {
  std::vector<monitors::ScreenRef> out;
  if (auto alarm = loadAlarmMonitor()) out.push_back(*alarm);
  if (auto main = loadMainMonitor()) out.push_back(*main);
  return out;
}

void WindowActions::forgetMainMonitor() {
  main_forgot_ = true;
  saveMainMonitor(std::nullopt);
}

bool WindowActions::eventFilter(QObject* watched, QEvent* event) {
  if (watched == ctx_.window && event->type() == QEvent::Close && !main_forgot_ && ctx_.windows &&
      ctx_.windows->screenSource()) {
    const auto now = ctx_.windows->screenSource()->screens();
    const QPoint c = ctx_.window->frameGeometry().center();
    for (const monitors::ScreenRef& s : now)
      if (s.geometry.contains(c)) {
        saveMainMonitor(s);
        break;
      }
  }
  return QObject::eventFilter(watched, event);
}

void WindowActions::setAlarmMonitor(const std::optional<monitors::ScreenRef>& ref) {
  std::optional<monitors::ScreenRef> next;
  if (ref && !isEmptyRef(*ref)) next = portableRef(*ref);
  if (next == alarm_) return;
  alarm_ = next;
  QSettings ini = clientIni();
  if (alarm_)
    ini.setValue(kAlarmKey, QString::fromStdString(monitors::toJson(*alarm_).dump()));
  else
    ini.remove(kAlarmKey);
  emit alarmMonitorChanged();
}

QString sendActionId(int number) { return QStringLiteral("window.send.%1").arg(number); }

WindowActions::WindowActions(const ScreenContext& ctx, QObject* parent) : QObject(parent), ctx_(ctx) {
  alarm_ = loadAlarmMonitor();
  if (ctx_.window) ctx_.window->installEventFilter(this);
  if (!ctx_.actions) return;
  const auto add = [this](const QString& id, const QString& name, const char* key, actions::Scope scope) {
    return ctx_.actions->add({id, name, QKeySequence::fromString(QLatin1StringView(key)), scope});
  };

  QAction* detach = add(kDetachNewId, QStringLiteral("현재 탭을 새 창으로 분리"), "Ctrl+Shift+N", actions::Scope::Grid);
  connect(detach, &QAction::triggered, this, [this, detach] { detachNew(targetTab(detach)); });
  for (int n = 1; n <= kSendSlots; ++n) {
    QAction* a = add(sendActionId(n), QStringLiteral("현재 탭을 모니터 %1 로 보내기").arg(n), "", actions::Scope::Grid);
    connect(a, &QAction::triggered, this, [this, a, n] { send(targetTab(a), n); });
  }
  fullscreen_ = add(kSendFullscreenId, QStringLiteral("보낸 뒤 전체 화면"), "", actions::Scope::Global);
  fullscreen_->setCheckable(true);
  // 처음 쓰는 PC 는 켜 둔다 — 관제 모니터로 보내는 창은 대개 전체 화면으로 쓴다
  fullscreen_->setChecked(clientIni().value(kFullscreenKey, true).toBool());
  connect(fullscreen_, &QAction::toggled, this, [this](bool on) {
    clientIni().setValue(kFullscreenKey, on);
    emit sendFullscreenChanged(on);
  });

  QAction* arrange = add(kArrangeId, QStringLiteral("창 배치"), "Ctrl+Shift+W", actions::Scope::Global);
  connect(arrange, &QAction::triggered, this, [this] {
    if (ctx_.host) ctx_.host->invoke(kArrangeId);
  });

  if (ctx_.windows) {
    connect(ctx_.windows, &monitors::WindowManager::windowsChanged, this, &WindowActions::refresh);
    if (ctx_.windows->screenSource())
      connect(ctx_.windows->screenSource(), &monitors::ScreenSource::changed, this, &WindowActions::refresh);
  }
  connect(this, &WindowActions::alarmMonitorChanged, this, &WindowActions::refresh);  // 기억만 하는 알람 모니터가 번호를 받는다
  refresh();
}

bool WindowActions::sendFullscreen() const { return fullscreen_ && fullscreen_->isChecked(); }

void WindowActions::setSendFullscreen(bool on) {
  if (fullscreen_) fullscreen_->setChecked(on);
}

QString WindowActions::targetTab(QAction* action) const {
  QString tab = action->data().toString();
  action->setData({});
  if (tab.isEmpty() && ctx_.model) tab = qs(ctx_.model->layout().active_tab);
  return tab;
}

void WindowActions::detachNew(const QString& tab) {
  if (!ctx_.windows || tab.isEmpty()) return;
  ctx_.windows->detachTab(tab, 0);
}

void WindowActions::send(const QString& tab, int number) {
  if (!ctx_.windows || tab.isEmpty()) return;
  const auto items = currentItems(ctx_.windows);
  if (number < 1 || number > static_cast<int>(items.size()) || !items[number - 1].connected()) {
    if (ctx_.window) ctx_.window->showNotice(QStringLiteral("모니터 %1 연결 안 됨").arg(number));
    return;
  }
  ctx_.windows->sendTab(tab, items[number - 1].screen, sendFullscreen());
}

void WindowActions::refresh() {
  if (!ctx_.actions) return;
  const auto items = currentItems(ctx_.windows);
  for (int n = 1; n <= kSendSlots; ++n) {
    QAction* a = ctx_.actions->action(sendActionId(n));
    if (!a) continue;
    const bool known = n <= static_cast<int>(items.size());
    a->setProperty("connected", known && items[n - 1].connected());
    a->setProperty("monitorName", known ? qs(items[n - 1].ref.name) : QString());
  }
}

}  // namespace nvr::client::screens::multimonitor
