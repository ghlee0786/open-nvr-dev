#pragma once
// 라이브 도구줄 — 분할 프리셋(S1-03) · [편집](S1-04) · [순환](S1-05) · 모니터로 분리(S1-06) · ? · 오른쪽 [검색 · 명령](S1-07).
// 프리셋은 활성 탭에 바로 적용한다(넘친 카메라는 presetApplied 로 알린다). 나머지는 신호로 내보낸다 — 화면 모듈이 동작 · 의도로 잇는다.
// 지금 탭의 칸 모양과 같은 프리셋 · 순환 켬 여부는 단추의 checked 로 보인다.
#include <QStringList>
#include <QWidget>

class QPushButton;
class QToolButton;

namespace nvr::client::layout {
class LayoutModel;
}

namespace nvr::client::screens::live {

class LiveToolbar : public QWidget {
  Q_OBJECT
 public:
  explicit LiveToolbar(layout::LayoutModel* model, QWidget* parent = nullptr);

  QToolButton* presetButton(const QString& id) const;

 signals:
  void presetApplied(const QString& id, const QStringList& overflow);
  void editRequested();
  void rotationToggleRequested();
  void detachRequested();
  void paletteRequested();

 private:
  void sync();
  void repaintIcons();

  layout::LayoutModel* model_;
  QList<QToolButton*> presets_;
  QPushButton* rotation_;
  QToolButton* detach_;
};

}  // namespace nvr::client::screens::live
