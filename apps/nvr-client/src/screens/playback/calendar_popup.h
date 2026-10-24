#pragma once
// 날짜 달력(S4-02) — 달 이동(‹ ›) · 요일 머리 · 날 단추(녹화 있는 날 밑줄 · 그날 이벤트 수 · 오늘 테두리 · 고른 날 강조
// · 오지 않은 날 비활성). 녹화 여부 · 이벤트 수는 화면이 서버 달력으로 채운다(setDays).
// objectName: 틀 "S4-02-calendar" · 날 단추 "S4-02-day-<일>" · 이전/다음 달 "S4-02-prev" · "S4-02-next".
#include <QDate>
#include <QFrame>
#include <QList>
#include <QMap>

#include "screens/playback/playback_logic.h"

class QAbstractButton;
class QGridLayout;
class QLabel;

namespace nvr::client::screens::playback {

class CalendarPopup : public QFrame {
  Q_OBJECT
 public:
  explicit CalendarPopup(QWidget* parent = nullptr);

  // month 는 그달의 아무 날
  void setMonth(QDate month);
  QDate month() const { return month_; }
  void setToday(QDate today);
  void setSelected(QDate day);
  void setDays(const QMap<QDate, CalendarDay>& days);
  const QMap<QDate, CalendarDay>& days() const { return days_; }
  // 그달 날 단추(1일부터)
  QAbstractButton* dayButton(int day) const;

 signals:
  void dayPicked(QDate day);
  void monthChanged(QDate month);

 private:
  void rebuild();

  QDate month_, today_, selected_;
  QMap<QDate, CalendarDay> days_;
  QLabel* title_;
  QGridLayout* grid_;
  QList<QAbstractButton*> buttons_;
};

}  // namespace nvr::client::screens::playback
