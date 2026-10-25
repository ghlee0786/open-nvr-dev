#pragma once
// 알람 콘솔(S16) 안에서만 쓰는 작은 부품.
//   SymLabel — 상태 기호(SVG 아이콘, 의미 색 토큰) + 글자. 기호를 글꼴 글리프로 그리지 않는다(디자인 시스템 3절 끝).
//              아이콘 이름 "dot" 은 캔버스 ● (보통) 와 같은 채운 원을 직접 그린다.
//   SopRow — S16-03 대응 절차 한 줄(캔버스 sp: role=checkbox 버튼). 상자는 직접 그린다 — 빈 상자 tx3, 체크 okt(☐ · ☑).
//   MonitorDiagram — S16-05 알람 모니터 그림(왼쪽 = 주 창, 오른쪽 = 알람 모니터, 없으면 주 창 위 팝업).
//   speakerIcon — 소리 켜짐 · 꺼짐 아이콘. res/icons 에 없어 캔버스 SVG(24 격자 · 선 2 → 16px)를 그대로 그린다.
#include <QAbstractButton>
#include <QIcon>
#include <QImage>
#include <QString>
#include <QWidget>

class QLabel;

namespace nvr::client::screens::alarm {

class SymLabel : public QWidget {
  Q_OBJECT
 public:
  // icon = res/icons 이름 또는 "dot"(비면 기호 없음), token = 기호 색 토큰(테마 · 영상 고정색 v* 모두)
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

class SopRow : public QAbstractButton {
  Q_OBJECT
 public:
  explicit SopRow(const QString& label, QWidget* parent = nullptr);
  QSize sizeHint() const override;
  QSize minimumSizeHint() const override;

 protected:
  void paintEvent(QPaintEvent* e) override;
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

// 캔버스 soundOn · soundOff SVG(stroke 2) — Normal tx2 · Active tx · Disabled txd
QIcon speakerIcon(bool on);
// 한 장(시험 · 비교용) — color 로 칠한 px 크기
QImage speakerImage(bool on, int px, const QColor& color);

// 테마 토큰이면 지금 테마 색, v* 면 영상 고정색
QColor tokenColor(const QString& token);

}  // namespace nvr::client::screens::alarm
