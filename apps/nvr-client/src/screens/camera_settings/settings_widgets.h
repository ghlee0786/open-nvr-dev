#pragma once
// 카메라 설정 · 프라이버시 페이지가 함께 쓰는 작은 부품 — 카드 · 색조는 스트림 진단 화면의 것(health_widgets)을 그대로 쓰고,
// 여기에는 저장 상태 칩 · 카드 머리(제목 · ● 변경됨 · ?) · 칸 이름표 · 페이지 QSS 만 둔다.
#include <QAbstractButton>
#include <QIcon>
#include <QString>
#include <QStringList>

#include "screens/health/health_widgets.h"

class QHBoxLayout;
class QLabel;
class QToolButton;
class QWidget;

namespace nvr::client::screens::camera_settings {

using health::Card;
using health::Tone;

// 페이지 최상위에 setThemedStyle 로 거는 QSS(healthStyle + 칩 · 이름표 · 변경됨 · 띠)
QString settingsStyle();

// 칩 — 둥근 테두리 글자. 색조에 따라 배경 · 테두리도 칠한다.
QLabel* chipLabel(const QString& object_name, QWidget* parent);
void setChip(QLabel* chip, const QString& text, Tone tone);

// 칸 이름(tx2)
QLabel* fieldLabel(const QString& text, QWidget* parent);
// "● 변경됨"(처음엔 숨김)
QLabel* changedLabel(const QString& object_name, QWidget* parent);

// 카드 머리줄: 제목(13/600) · [변경됨] · 늘림 · ? — 돌려준 줄에 버튼을 더 넣을 수 있다(늘림 뒤)
QHBoxLayout* cardHead(Card* card, const QString& title, QLabel* changed, const QString& help_title,
                      const QString& help_body, const QString& help_detail = {});

// 켜기 · 끄기 스위치(34×20, role=switch) — 켜짐 = ac 바탕 · inv 손잡이, 꺼짐 = rs 바탕 · ln3 테두리 · tx3 손잡이.
// 체크되는 단추라 clicked · toggled 를 그대로 쓴다. 접근 이름은 setAccessibleName 으로 준다.
class SwitchButton : public QAbstractButton {
  Q_OBJECT
 public:
  explicit SwitchButton(const QString& object_name, const QString& accessible_name, QWidget* parent = nullptr);
  QSize sizeHint() const override { return {34, 20}; }

 protected:
  void paintEvent(QPaintEvent*) override;
};

// 공용 아이콘 세트(res/icons)에 없는 작은 선 아이콘 — 지금 테마의 tx2 로 그린다(테마가 바뀌면 다시 받는다).
enum class Glyph { Trash, Lock, Swap };
QIcon glyphIcon(Glyph g, const QColor& color, int px = 14);

// 고를 수 있는 칩(허용 프리셋 등) — QToolButton[chip=true], 켜짐 = acb 바탕 · ac 테두리 · act 글자
QToolButton* chipButton(const QString& text, const QString& object_name, QWidget* parent);

// 카메라 설정 메뉴(S10-01) — 카메라 한 대의 설정 묶음 + 시스템 설정 바로 가기. 너비 200(180~220).
//   카메라: 일반 · 장치 · 스트림 · 녹화 · 이벤트 · PTZ · 마스킹 · 영상 · 보안 · 계정 · 진단
//   시스템: 저장소 · 키 · 이중화 · 역할 · 권한 · 단축키
// 항목 objectName = <prefix>-nav-<id>. 누르면 picked(id). 고른 항목은 왼쪽 3px ac 막대 · sel 바탕 · 600.
class CameraNav : public QFrame {
  Q_OBJECT
 public:
  CameraNav(const QString& prefix, QWidget* parent = nullptr);
  void setCurrent(const QString& id);
  QString current() const { return current_; }
  // 서버에 아직 없는 묶음 — 비활성 + 툴팁
  void setPending(const QString& id, const QString& tooltip);
  QAbstractButton* item(const QString& id) const;

  static const QStringList& cameraIds();
  static const QStringList& systemIds();

 signals:
  void picked(const QString& id);

 private:
  QString prefix_;
  QString current_;
};

}  // namespace nvr::client::screens::camera_settings
