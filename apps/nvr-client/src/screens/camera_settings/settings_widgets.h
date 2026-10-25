#pragma once
// 카메라 설정 · 프라이버시 페이지가 함께 쓰는 작은 부품 — 카드 · 색조는 스트림 진단 화면의 것(health_widgets)을 그대로 쓰고,
// 여기에는 저장 상태 칩 · 카드 머리(제목 · ● 변경됨 · ?) · 칸 이름표 · 페이지 QSS 만 둔다.
#include <functional>
#include <utility>

#include <QAbstractButton>
#include <QIcon>
#include <QVariantMap>
#include <QString>
#include <QStringList>

#include "screens/health/health_widgets.h"

class QButtonGroup;
class QFrame;
class QHBoxLayout;
class QLabel;
class QSpinBox;
class QComboBox;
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

// 카드 머리줄: 제목(13/600) · [변경됨] · ? · 늘림 — 와이어프레임 .ch 처럼 ? 는 제목 바로 뒤.
// 돌려준 줄의 마지막 항목이 늘림이다(? 뒤에 넣으려면 count()-1 자리에, 오른쪽 끝에 붙이려면 addWidget).
QHBoxLayout* cardHead(Card* card, const QString& title, QLabel* changed, const QString& help_title,
                      const QString& help_body, const QString& help_detail = {});

// 세그먼트 묶음(와이어프레임 .seg) — 단추들을 bg 바탕 · ln2 테두리 틀 하나에 담는다(단추의 부모가 틀로 바뀐다)
QFrame* segFrame(QButtonGroup* group, QWidget* parent, const QString& accessible_name = {});

// 경로 줄의 평평한 카메라 칸(QComboBox[flat=true]) — 너비를 지금 고른 이름에 맞춘다(가장 긴 항목만큼 벌어지지 않게).
// 펼친 목록은 가장 긴 이름이 보이게 넓힌다. 항목 · 고른 것이 바뀐 뒤 부른다.
void fitFlatCombo(QComboBox* combo);

// 각도 칸(팬 · 틸트) — 화살표 없는 64px 글자 칸, 양수는 "+75". ° 는 칸 밖에 둔다.
QSpinBox* degreeBox(const QString& object_name, int limit, QWidget* parent);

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

// 아이콘이 붙은 칩(녹음 "자물쇠 잠김") — 글자색과 같은 색으로 왼쪽에 아이콘을 그린다. 글은 setChip 으로.
QLabel* glyphChipLabel(const QString& object_name, Glyph g, QWidget* parent);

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
  // 다른 화면으로 가는 항목 — 그 화면(설정 페이지 · 의도)이 등록돼 있지 않으면 비활성 + 툴팁(서버 준비 중 항목은 그대로)
  void setLinkAvailable(const QString& id, bool available, const QString& tooltip);
  // 다른 화면으로 가는 항목 모두를 can_open(의도, 인자)으로 다시 판정한다(can_open 이 없으면 모두 연다)
  using LinkCheck = std::function<bool(const QString& intent, const QVariantMap& args)>;
  void refreshLinks(const LinkCheck& can_open);
  // 항목 → 여는 의도 · 인자(진단 = camera.diagnose{camera}, 이벤트 · 저장소 · 이중화 · 역할 · 단축키 = settings.open{page}).
  // 페이지 안 묶음 · PTZ · 마스킹 · 영상은 빈 의도.
  static std::pair<QString, QVariantMap> link(const QString& id, const QString& camera);
  static QString unavailableTip(const QString& intent, const QVariantMap& args);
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
