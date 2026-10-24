#pragma once
// 화면 목록의 얇은 추상 — WindowManager 는 QGuiApplication 대신 이것만 본다(시험은 가짜 목록을 넣는다).
#include <vector>

#include <QObject>

#include "monitors/screen_ref.h"

namespace nvr::client::monitors {

class ScreenSource : public QObject {
  Q_OBJECT
 public:
  using QObject::QObject;
  // 지금 화면들(순서 = 목록 위치, 각 index 도 그 위치)
  virtual std::vector<ScreenRef> screens() const = 0;
  // screens() 안에서 주 모니터의 위치
  virtual int primary() const = 0;

 signals:
  void changed();  // 화면이 더해지거나 빠졌다
};

// QGuiApplication::screens() · screenAdded · screenRemoved
class QtScreenSource : public ScreenSource {
  Q_OBJECT
 public:
  explicit QtScreenSource(QObject* parent = nullptr);
  std::vector<ScreenRef> screens() const override;
  int primary() const override;
};

}  // namespace nvr::client::monitors
