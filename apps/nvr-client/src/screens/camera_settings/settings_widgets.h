#pragma once
// 카메라 설정 · 프라이버시 페이지가 함께 쓰는 작은 부품 — 카드 · 색조는 스트림 진단 화면의 것(health_widgets)을 그대로 쓰고,
// 여기에는 저장 상태 칩 · 카드 머리(제목 · ● 변경됨 · ?) · 칸 이름표 · 페이지 QSS 만 둔다.
#include <QString>

#include "screens/health/health_widgets.h"

class QHBoxLayout;
class QLabel;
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

}  // namespace nvr::client::screens::camera_settings
