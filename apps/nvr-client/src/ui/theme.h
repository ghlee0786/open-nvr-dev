#pragma once
// 다크/라이트 테마(계약 4). 위젯은 색을 하드코딩하지 않고 ThemeManager::color("토큰") 을 쓰며
// themeChanged 에 다시 칠한다. 토큰 표 · QPalette · QSS 는 순수 함수로도 공개해 시험한다.
#include <QColor>
#include <QObject>
#include <QPalette>
#include <QString>
#include <QStringList>
#include <QStringView>

namespace nvr::client::ui {

enum class Theme { Dark, Light };

// "dark" | "light" — client.ini 'ui/theme' 값
QString themeId(Theme theme);
// bg ch pn tb rs ln ln2 ln3 tx tx2 tx3 tx4 ac acb act sel rec ev evt ok okt pu vid
QStringList themeTokenNames();
// 모르는 토큰이면 잘못된(invalid) QColor
QColor themeColor(Theme theme, QStringView token);
QPalette themePalette(Theme theme);
// 템플릿의 @토큰(예: @bg · @ln2)을 그 테마의 #RRGGBB 로 바꾼다. 모르는 토큰은 그대로 둔다.
QString applyThemeTokens(const QString& tpl, Theme theme);
// 앱 전체 QSS(내장 템플릿에 applyThemeTokens)
QString themeStyleSheet(Theme theme);

class ThemeManager : public QObject {
  Q_OBJECT
 public:
  // 처음 부를 때 Fusion 스타일을 쓰고 client.ini 의 테마를 복원해 적용한다(QApplication 뒤에 부른다).
  static ThemeManager& instance();

  Theme theme() const { return theme_; }
  // QPalette + 앱 QSS 를 즉시 다시 적용하고 client.ini 에 저장한다. 같은 테마면 아무것도 하지 않는다.
  void setTheme(Theme theme);
  void toggle();
  // client.ini 에서 다시 읽어 적용한다(저장 값이 없으면 다크).
  void restore();
  QColor color(QStringView token) const { return themeColor(theme_, token); }

 signals:
  void themeChanged(nvr::client::ui::Theme theme);

 private:
  ThemeManager();
  void apply();

  Theme theme_ = Theme::Dark;
};

}  // namespace nvr::client::ui
