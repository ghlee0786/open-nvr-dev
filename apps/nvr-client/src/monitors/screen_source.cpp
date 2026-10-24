#include "monitors/screen_source.h"

#include <QGuiApplication>
#include <QScreen>

namespace nvr::client::monitors {

QtScreenSource::QtScreenSource(QObject* parent) : ScreenSource(parent) {
  // screenRemoved 는 목록에서 뺀 뒤에 온다 — 받는 쪽이 screens() 를 다시 읽으면 빠진 화면은 없다.
  connect(qGuiApp, &QGuiApplication::screenAdded, this, &ScreenSource::changed);
  connect(qGuiApp, &QGuiApplication::screenRemoved, this, &ScreenSource::changed);
}

std::vector<ScreenRef> QtScreenSource::screens() const {
  std::vector<ScreenRef> out;
  for (QScreen* s : QGuiApplication::screens()) out.push_back(describe(s));
  return out;
}

int QtScreenSource::primary() const {
  return static_cast<int>(QGuiApplication::screens().indexOf(QGuiApplication::primaryScreen()));
}

}  // namespace nvr::client::monitors
