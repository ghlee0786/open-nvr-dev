#pragma once
// 버튼 세 종류(주 · 보조 · 고스트)와 아이콘 버튼. 모양은 앱 QSS 의 QPushButton[kind=…] 가 준다.
//   주: 화면 · 대화 상자마다 1개. 보조: 그 밖의 동작. 고스트: 도구줄 · 덜 중요한 동작.
//   위험 버튼(kind=danger)은 2차 확인 대화 상자(DangerConfirm) 안에만 둔다.
// 단축키는 버튼 글자에 쓰지 않고 툴팁 "이름 (Ctrl+…)" 에 쓴다.
#include <QKeySequence>
#include <QString>

class QPushButton;
class QToolButton;
class QWidget;

namespace nvr::client::ui::kit {

QPushButton* primaryButton(const QString& text, QWidget* parent = nullptr);
QPushButton* secondaryButton(const QString& text, QWidget* parent = nullptr);
QPushButton* ghostButton(const QString& text, QWidget* parent = nullptr);
// 위험 버튼(kind=danger — rec 바탕 · inv 글자). 2차 확인 대화 상자의 실행 버튼에만, 다른 버튼과 16 이상 떼어 둔다.
QPushButton* dangerButton(const QString& text, QWidget* parent = nullptr);
// 작은 버튼(높이 24 · 좌우 8 — 표 안 · 빽빽한 도구줄). 종류는 그대로 둔다.
void setButtonSmall(QPushButton* button, bool on = true);
// 진행 중(11절): 글자는 그대로, 앞에 16px 스피너(1초에 한 바퀴) + 비활성. 높이는 그대로다(너비는 레이아웃이 정한다 —
// 좁게 고정한 버튼이면 아이콘 자리만큼 넓혀 둔다). 끄면 원래 아이콘 · 활성 상태로 돌아간다.
// 움직임 줄이기면 스피너를 돌리지 않는다(정지 표시).
void setButtonBusy(QPushButton* button, bool busy);

enum class IconSize { Normal, Small };  // 28×28 · 24×24(표 안 · 빽빽한 도구줄 — 최소 목표 크기)

// 아이콘만 있는 버튼 — name 은 접근 이름이자 툴팁(키가 있으면 "이름 (키)"). icon 은 res/icons 의 이름.
QToolButton* iconButton(const QString& icon, const QString& name, QWidget* parent = nullptr,
                        IconSize size = IconSize::Normal, const QKeySequence& key = {});

// "이름 (Ctrl+…)" — 키가 없으면 이름만
QString tooltipWithKey(const QString& name, const QKeySequence& key);

}  // namespace nvr::client::ui::kit
