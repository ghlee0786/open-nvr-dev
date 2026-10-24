#include "monitors/window_manager.h"

#include <algorithm>

#include <QEvent>
#include <QRandomGenerator>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "common/product.h"

namespace nvr::client::monitors {
namespace {

// 창 중심이 들어 있는 화면의 위치(없으면 -1)
int screenOf(const QWidget* w, const std::vector<ScreenRef>& screens) {
  const QPoint c = w->frameGeometry().center();
  for (size_t i = 0; i < screens.size(); ++i)
    if (screens[i].geometry.contains(c)) return static_cast<int>(i);
  return -1;
}

int primaryOf(const ScreenSource& src, int n) {
  const int p = src.primary();
  return p >= 0 && p < n ? p : 0;
}

// rect(from 화면 기준으로 기억한 창 자리)를 to 화면으로 옮긴다 — 화면 안 같은 오프셋 · 크기, 넘치면 화면 안으로 줄이고 당긴다.
// rect 가 없으면 화면의 80% 크기로 가운데.
QRect fitRect(const std::optional<QRect>& rect, const QRect& from, const QRect& to) {
  const bool have = rect && !rect->isEmpty();
  const QSize size = (have ? rect->size() : to.size() * 0.8).boundedTo(to.size());
  QPoint off = have && !from.isNull() ? rect->topLeft() - from.topLeft()
                                      : QPoint((to.width() - size.width()) / 2, (to.height() - size.height()) / 2);
  QRect r(to.topLeft() + off, size);
  r.moveLeft(std::clamp(r.left(), to.left(), to.left() + to.width() - size.width()));
  r.moveTop(std::clamp(r.top(), to.top(), to.top() + to.height() - size.height()));
  return r;
}

}  // namespace

WindowManager::WindowManager(ScreenSource* screens, QWidget* main_window, ContentFactory factory, QObject* parent)
    : QObject(parent), screens_(screens), main_(main_window), factory_(std::move(factory)) {
  debounce_.setSingleShot(true);
  debounce_.setInterval(300);
  connect(&debounce_, &QTimer::timeout, this, [this] {
    refresh();
    emit windowsChanged();
  });
  if (screens_) connect(screens_, &ScreenSource::changed, this, &WindowManager::onScreensChanged);
}

WindowManager::~WindowManager() {
  for (Entry& e : entries_)
    if (e.window) {
      e.window->removeEventFilter(this);
      delete e.window;
    }
}

QString WindowManager::detachTab(const QString& tab, int step) {
  if (!screens_) return {};
  const auto scr = screens_->screens();
  const int n = static_cast<int>(scr.size());
  if (n == 0) return {};
  const int prim = primaryOf(*screens_, n);
  auto next = [&](int from) { return ((from + step) % n + n) % n; };

  const std::string id = ss(tab);
  auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.window && e.spec.tab == id; });
  if (it != entries_.end()) {
    QWidget* w = it->window;
    int cur = screenOf(w, scr);
    if (cur < 0) cur = prim;
    const int to = next(cur);
    // 전체 화면이면 지금 geometry 는 화면 전체 — 기억해 둔 창 모드 자리를 옮긴다
    const bool fs = w->isFullScreen();
    const std::optional<QRect> rect = fs ? it->spec.rect : std::optional<QRect>(w->geometry());
    const QRect from = fs ? it->spec.screen.geometry : scr[cur].geometry;
    it->displaced = false;
    it->spec.screen = scr[to];
    place(w, scr[to], rect, from, fs);
    debounce_.start();
    return qs(it->spec.id);
  }

  int cur = main_ ? screenOf(main_, scr) : -1;
  if (cur < 0) cur = prim;
  const int to = next(cur);
  QWidget* w = createWindow(tab);
  if (!w) return {};
  Entry e;
  e.spec.id = newWindowId();
  e.spec.tab = id;
  e.spec.screen = scr[to];
  e.window = w;
  entries_.push_back(e);
  place(w, scr[to], std::nullopt, QRect(), false);
  debounce_.start();
  return qs(e.spec.id);
}

void WindowManager::reattach(const QString& tab) {
  const std::string id = ss(tab);
  auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.window && e.spec.tab == id; });
  if (it == entries_.end()) return;
  QPointer<QWidget> w = it->window;
  entries_.erase(it);
  if (w) {
    w->removeEventFilter(this);
    w->hide();
    // 닫기 이벤트 처리 중에 불릴 수 있으므로 바로 지우지 않는다
    w->deleteLater();
  }
  emit tabReattached(tab);
  debounce_.start();
}

void WindowManager::restore(const nlohmann::json& windows) {
  std::vector<QString> open;
  for (const Entry& e : entries_)
    if (e.window) open.push_back(qs(e.spec.tab));
  for (const QString& t : open) reattach(t);
  entries_.clear();
  if (!windows.is_array() || !screens_) return;

  const auto scr = screens_->screens();
  const int n = static_cast<int>(scr.size());
  for (const nlohmann::json& j : windows) {
    Entry e;
    e.spec = windowSpecFromJson(j);
    const bool dup_id = std::any_of(entries_.begin(), entries_.end(), [&](const Entry& o) { return o.spec.id == e.spec.id; });
    if (e.spec.id.empty() || dup_id) e.spec.id = newWindowId();
    if (e.spec.kind != "tab") {
      entries_.push_back(std::move(e));
      continue;
    }
    // 한 탭에 창은 하나 — 같은 탭의 뒤 spec 은 버린다
    if (e.spec.tab.empty() || windowForTab(qs(e.spec.tab))) continue;
    if (n == 0) continue;
    QWidget* w = createWindow(qs(e.spec.tab));
    if (!w) continue;
    e.window = w;
    const ScreenResolution r = resolveScreen(e.spec.screen, scr, primaryOf(*screens_, n));
    e.displaced = r.match == ScreenMatch::Primary;
    const WindowSpec spec = e.spec;
    entries_.push_back(std::move(e));
    place(w, scr[r.index], spec.rect, spec.screen.geometry, spec.fullscreen && r.match != ScreenMatch::Primary);
  }
  debounce_.start();
}

nlohmann::json WindowManager::toJson() const {
  nlohmann::json out = nlohmann::json::array();
  for (const Entry& e : entries_) out.push_back(monitors::toJson(e.spec));
  return out;
}

QWidget* WindowManager::windowForTab(const QString& tab) const {
  const std::string id = ss(tab);
  for (const Entry& e : entries_)
    if (e.window && e.spec.tab == id) return e.window;
  return nullptr;
}

bool WindowManager::eventFilter(QObject* watched, QEvent* event) {
  switch (event->type()) {
    case QEvent::Move:
    case QEvent::Resize:
    case QEvent::WindowStateChange:
      debounce_.start();
      break;
    case QEvent::Close:
      for (const Entry& e : entries_)
        if (e.window == watched) {
          reattach(qs(e.spec.tab));
          break;
        }
      break;
    default:
      break;
  }
  return QObject::eventFilter(watched, event);
}

QWidget* WindowManager::createWindow(const QString& tab) {
  TabContent c = factory_ ? factory_(tab) : TabContent{};
  if (!c.widget) return nullptr;
  auto* w = new QWidget(nullptr, Qt::Window);
  // 분리 창이 남아 있어도 메인 창을 닫으면 앱이 끝나야 한다
  w->setAttribute(Qt::WA_QuitOnClose, false);
  w->setWindowTitle(QStringLiteral("%1 — %2").arg(c.name.isEmpty() ? tab : c.name, QLatin1StringView(kProductName)));
  auto* lay = new QVBoxLayout(w);
  lay->setContentsMargins(0, 0, 0, 0);
  lay->addWidget(c.widget);
  w->installEventFilter(this);
  return w;
}

void WindowManager::place(QWidget* w, const ScreenRef& target, const std::optional<QRect>& rect, const QRect& from,
                          bool fullscreen) {
  // 전체 화면인 채로는 다른 모니터로 옮겨지지 않으므로 창 모드로 돌린 뒤 옮기고 다시 전체 화면
  if (w->isFullScreen()) w->showNormal();
  w->setGeometry(fitRect(rect, from, target.geometry));
  if (fullscreen)
    w->showFullScreen();
  else
    w->show();
  w->raise();
}

void WindowManager::onScreensChanged() {
  if (!screens_) return;
  const auto scr = screens_->screens();
  const int n = static_cast<int>(scr.size());
  if (n == 0) return;
  const int prim = primaryOf(*screens_, n);
  // refresh() 를 먼저 하지 않는다 — OS 가 빠진 모니터의 창을 이미 옮겼다면 그 자리를 기억해 버린다
  for (Entry& e : entries_) {
    if (!e.window) continue;
    const ScreenResolution r = resolveScreen(e.spec.screen, scr, prim);
    if (r.match == ScreenMatch::Primary && !e.displaced) {
      e.displaced = true;
      place(e.window, scr[r.index], e.spec.rect, e.spec.screen.geometry, false);
    } else if (r.match != ScreenMatch::Primary && e.displaced) {
      e.displaced = false;
      place(e.window, scr[r.index], e.spec.rect, e.spec.screen.geometry, e.spec.fullscreen);
    }
  }
  debounce_.start();
}

void WindowManager::refresh() {
  if (!screens_) return;
  const auto scr = screens_->screens();
  const int prim = primaryOf(*screens_, static_cast<int>(scr.size()));
  for (Entry& e : entries_) {
    if (!e.window) continue;
    const int idx = screenOf(e.window, scr);
    if (idx < 0) continue;
    if (e.displaced) {
      if (idx == prim) continue;  // 임시 자리 — 원래 화면을 계속 기억
      e.displaced = false;
    }
    e.spec.screen = scr[idx];
    e.spec.fullscreen = e.window->isFullScreen();
    if (!e.spec.fullscreen) e.spec.rect = e.window->geometry();
  }
}

std::string WindowManager::newWindowId() const {
  for (;;) {
    const quint32 v = QRandomGenerator::global()->generate() & 0xFFFFFFu;
    std::string id = "w" + QStringLiteral("%1").arg(v, 6, 16, QLatin1Char('0')).toStdString();
    if (std::none_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.spec.id == id; })) return id;
  }
}

}  // namespace nvr::client::monitors
