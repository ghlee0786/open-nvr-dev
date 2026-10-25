#pragma once
// 알람 콘솔(S16) 안에서만 쓰는 작은 부품.
//   SymLabel — 상태 기호(SVG 아이콘, 의미 색 토큰) + 글자. 기호를 글꼴 글리프로 그리지 않는다(디자인 시스템 3절 끝).
//   MonitorDiagram — S16-05 알람 모니터 그림(왼쪽 = 주 창, 오른쪽 = 알람 모니터, 없으면 주 창 위 팝업).
//   speakerIcon — 소리 켜짐 · 꺼짐 아이콘(res/icons 에 없어 Phosphor 규칙 — 16 격자 · 1px 선 — 으로 직접 그린다).
#include <QIcon>
#include <QString>
#include <QWidget>

class QLabel;

namespace nvr::client::screens::alarm {

class SymLabel : public QWidget {
  Q_OBJECT
 public:
  // icon = res/icons 이름(비면 기호 없음), token = 기호 색 토큰(테마 · 영상 고정색 v* 모두)
  SymLabel(const QString& icon, const QString& token, const QString& text, int text_px, QWidget* parent = nullptr,
           int icon_px = 0);

  void setSymbol(const QString& icon, const QString& token);
  void setText(const QString& text);
  QString text() const;
  QString icon() const { return icon_name_; }
  QLabel* textLabel() const { return text_; }

 protected:
  bool event(QEvent* e) override;

 private:
  void repaintIcon();

  QString icon_name_, token_;
  int icon_px_;
  QLabel* icon_;
  QLabel* text_;
};

class MonitorDiagram : public QWidget {
  Q_OBJECT
 public:
  explicit MonitorDiagram(QWidget* parent = nullptr);
  void setAlarmMonitor(bool on);
  bool alarmMonitor() const { return on_; }
  QSize sizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* e) override;

 private:
  bool on_ = true;
};

QIcon speakerIcon(bool on);

// 테마 토큰이면 지금 테마 색, v* 면 영상 고정색
QColor tokenColor(const QString& token);

}  // namespace nvr::client::screens::alarm
