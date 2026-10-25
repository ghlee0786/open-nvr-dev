#pragma once
// 다크/라이트 테마(계약 4 · 디자인 시스템). 위젯은 색을 하드코딩하지 않고 ThemeManager::color("토큰") 을 쓰며
// themeChanged 에 다시 칠한다. 영상 위 표기는 테마와 무관한 videoColor("v…") 표를 쓴다.
// 토큰 표 · QPalette · QSS · 글꼴은 순수 함수로도 공개해 시험한다.
#include <QColor>
#include <QFont>
#include <QObject>
#include <QPalette>
#include <QString>
#include <QStringList>
#include <QStringView>

namespace nvr::client::ui {

enum class Theme { Dark, Light };

// "dark" | "light" — client.ini 'ui/theme' 값
QString themeId(Theme theme);
// 테마 토큰 이름(bg ch pn tb rs sel acb ln ln2 ln3 tx tx2 tx3 tx4 ac act inv rec rect ev evt ok okt pu okb wb bb wl bl
// lane laneev hatch1 hatch2 sh). 계산 토큰 txd(비활성 글자 = tx 를 pn 위 45% 로 섞은 값)는 목록에 없지만 읽을 수 있다.
QStringList themeTokenNames();
// 모르는 토큰이면 잘못된(invalid) QColor
QColor themeColor(Theme theme, QStringView token);
// 영상 위 고정색(vbg vov vtx vtx2 vtx3 vrec vev vok vac vact vrecl vevl vbl vwl) — 두 테마 공통. vov 는 반투명.
QStringList videoTokenNames();
QColor videoColor(QStringView token);
// 비활성 표시 불투명도(글자 · 아이콘)
constexpr double kDisabledOpacity = 0.45;
QPalette themePalette(Theme theme);
// 템플릿의 {{이름}} 을 바꾼다: 테마 토큰 → #RRGGBB(sh 처럼 반투명이면 rgba()), 크기 이름(metrics.h) → Npx.
// 모르는 이름은 그대로 둔다.
QString applyThemeTokens(const QString& tpl, Theme theme);
// 앱 전체 QSS(내장 템플릿에 applyThemeTokens)
QString themeStyleSheet(Theme theme);

// 앱 글꼴(본문 글꼴 대체 순서 + 논리 px 크기). weight 는 400 · 500 · 600 만 쓴다.
QFont uiFont(int px, QFont::Weight weight = QFont::Normal);
// 반 px 크기(t-help 12.5 — metrics::kTextHelp)용
QFont uiFontF(double px, QFont::Weight weight = QFont::Normal);
// 코드성 값(요소 ID · IP · 키 · OSD 시각) 글꼴 — IBM Plex Mono → Consolas → 맑은 고딕
QFont monoFont(int px, QFont::Weight weight = QFont::Normal);
// 바뀌는 숫자(시각 · 경과 초 · % · fps)의 폭을 고정한다(OpenType tnum).
void setTabularNumbers(QFont& font);
// 시스템 고대비 테마가 켜졌나(Windows SPI_GETHIGHCONTRAST, 다른 OS 는 false)
bool systemHighContrast();

class ThemeManager : public QObject {
  Q_OBJECT
 public:
  // 처음 부를 때 Fusion 스타일(+ 포커스 링) · 앱 글꼴을 쓰고 client.ini 의 테마를 복원해 적용한다(QApplication 뒤에 부른다).
  static ThemeManager& instance();

  Theme theme() const { return theme_; }
  // QPalette + 앱 QSS 를 즉시 다시 적용하고 client.ini 에 저장한다. 같은 테마면 아무것도 하지 않는다.
  void setTheme(Theme theme);
  void toggle();
  // client.ini 에서 다시 읽어 적용한다(저장 값이 없으면 다크).
  void restore();
  QColor color(QStringView token) const { return themeColor(theme_, token); }
  // Windows 고대비(SPI_GETHIGHCONTRAST)가 켜졌으면 사용자 팔레트 · QSS 대신 시스템 팔레트를 쓴다(K11 — 영상 고정색 ·
  // 의미 아이콘은 그대로). 처음과 시스템 테마가 바뀔 때 스스로 읽는다. setHighContrast 는 그 판단을 덮어쓴다(시험).
  bool highContrast() const { return high_contrast_; }
  void setHighContrast(bool on);

 signals:
  void themeChanged(nvr::client::ui::Theme theme);

 private:
  ThemeManager();
  void apply();
  bool eventFilter(QObject* watched, QEvent* event) override;

  Theme theme_ = Theme::Dark;
  bool high_contrast_ = false;
};

}  // namespace nvr::client::ui
