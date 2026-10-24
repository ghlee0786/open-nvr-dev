#pragma once
// 공용 부품(ui/kit)의 칠하기 도우미. 앱 QSS(ui/theme.cpp)에 없는 부품 고유 모양은 위젯마다 템플릿으로 준다.
#include <QString>

class QWidget;

namespace nvr::client::ui::kit {

// tpl 의 {{토큰}} 을 지금 테마 색으로 바꿔 w 의 styleSheet 로 두고, 테마가 바뀌면 다시 칠한다.
// 크기는 tpl 을 만들 때 metrics.h 상수로 .arg() 해 넣는다.
void setThemedStyle(QWidget* w, const QString& tpl);
// 동적 속성(kind · state)을 바꾼 뒤 QSS 선택자가 다시 맞게 한다.
void repolish(QWidget* w);

}  // namespace nvr::client::ui::kit
