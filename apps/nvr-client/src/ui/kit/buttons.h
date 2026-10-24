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

enum class IconSize { Normal, Small };  // 28×28 · 24×24(표 안 · 빽빽한 도구줄 — 최소 목표 크기)

// 아이콘만 있는 버튼 — name 은 접근 이름이자 툴팁(키가 있으면 "이름 (키)"). icon 은 res/icons 의 이름.
QToolButton* iconButton(const QString& icon, const QString& name, QWidget* parent = nullptr,
                        IconSize size = IconSize::Normal, const QKeySequence& key = {});

// "이름 (Ctrl+…)" — 키가 없으면 이름만
QString tooltipWithKey(const QString& name, const QKeySequence& key);

}  // namespace nvr::client::ui::kit
