#include "ui/theme.h"

#include <QApplication>
#include <QRegularExpression>
#include <QSettings>
#include <QStyleFactory>

#include "common/paths.h"

namespace nvr::client::ui {

namespace {

struct Token {
  const char* name;
  const char* dark;
  const char* light;
};

// 요청의 토큰 표 그대로. vid(영상 영역)는 두 테마 모두 어둡게 둔다.
constexpr Token kTokens[] = {
    {"bg", "#0B0E12", "#EDF0F4"},  {"ch", "#080A0D", "#FFFFFF"},  {"pn", "#12161C", "#FFFFFF"},
    {"tb", "#161B22", "#F6F8FA"},  {"rs", "#1C2530", "#EEF2F6"},  {"ln", "#232A34", "#DDE3E9"},
    {"ln2", "#2C3440", "#CBD3DB"}, {"ln3", "#34404F", "#B4BEC9"}, {"tx", "#E7EBF0", "#15202B"},
    {"tx2", "#C5CDD8", "#34424F"}, {"tx3", "#A3ADBA", "#55626F"}, {"tx4", "#7D8796", "#66727F"},
    {"ac", "#4D9BFF", "#1F6FE0"},  {"acb", "#1E3A5F", "#DCE9FB"}, {"act", "#FFFFFF", "#0B3D91"},
    {"sel", "#1B2533", "#E6EFFC"}, {"rec", "#FF5B52", "#D93A32"}, {"ev", "#FFA53D", "#E08A1E"},
    {"evt", "#FFC27A", "#9A5800"}, {"ok", "#36D399", "#1E9E63"},  {"okt", "#8CF0C4", "#12704A"},
    {"pu", "#B48CFF", "#7C4DDB"},  {"vid", "#080A0D", "#080A0D"},
};

const Token* findToken(QStringView name) {
  for (const auto& t : kTokens)
    if (name == QLatin1StringView(t.name)) return &t;
  return nullptr;
}

const char* tokenHex(Theme theme, QStringView name) {
  const Token* t = findToken(name);
  if (!t) return nullptr;
  return theme == Theme::Dark ? t->dark : t->light;
}

// 앱 QSS 템플릿 — @토큰 자리에 색이 들어간다.
constexpr char kStyleTemplate[] = R"(
QMainWindow, QDialog { background: @bg; color: @tx; }
QMainWindow::separator { background: @ln; width: 1px; height: 1px; }
QDockWidget { color: @tx2; }
QDockWidget::title { background: @tb; color: @tx2; padding: 4px 8px; border-bottom: 1px solid @ln; text-align: left; }
QStatusBar { background: @tb; color: @tx3; border-top: 1px solid @ln; }
QStatusBar::item { border: none; }
QToolTip { background: @tb; color: @tx; border: 1px solid @ln3; }
QToolButton { background: transparent; color: @tx2; border: 1px solid transparent; border-radius: 3px; padding: 3px 6px; }
QToolButton:hover { background: @rs; border-color: @ln2; }
QToolButton:pressed { background: @sel; }
QToolButton:checked { background: @acb; color: @act; border-color: @ac; }
QToolButton:disabled { color: @tx4; }
QToolButton::menu-indicator { image: none; width: 0; }
QPushButton { background: @tb; color: @tx2; border: 1px solid @ln2; border-radius: 3px; padding: 4px 12px; }
QPushButton:hover { background: @rs; border-color: @ln3; }
QPushButton:pressed { background: @sel; }
QPushButton:default { border-color: @ac; }
QPushButton:disabled { color: @tx4; border-color: @ln; }
QLineEdit { background: @ch; color: @tx; border: 1px solid @ln2; border-radius: 3px; padding: 3px 6px; selection-background-color: @ac; selection-color: @act; }
QLineEdit:focus { border-color: @ac; }
QLineEdit:disabled { background: @tb; color: @tx4; }
QMenu { background: @pn; color: @tx; border: 1px solid @ln3; padding: 4px 0; }
QMenu::item { padding: 4px 24px 4px 16px; }
QMenu::item:selected { background: @sel; color: @tx; }
QMenu::item:disabled { color: @tx4; }
QMenu::separator { height: 1px; background: @ln; margin: 4px 8px; }
QScrollBar:vertical { background: @bg; width: 10px; margin: 0; }
QScrollBar:horizontal { background: @bg; height: 10px; margin: 0; }
QScrollBar::handle:vertical { background: @ln2; border-radius: 4px; min-height: 24px; }
QScrollBar::handle:horizontal { background: @ln2; border-radius: 4px; min-width: 24px; }
QScrollBar::handle:hover { background: @ln3; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: none; }
QTabBar::tab { background: @tb; color: @tx3; border: 1px solid @ln; border-bottom: none; padding: 5px 12px; }
QTabBar::tab:selected { background: @pn; color: @tx; border-top: 2px solid @ac; }
QTabBar::tab:hover:!selected { background: @rs; color: @tx2; }
QTableView, QTreeView, QListView { background: @pn; alternate-background-color: @rs; color: @tx; border: 1px solid @ln; gridline-color: @ln; selection-background-color: @sel; selection-color: @tx; }
QHeaderView::section { background: @tb; color: @tx3; border: none; border-right: 1px solid @ln; border-bottom: 1px solid @ln; padding: 3px 6px; }
#appBar { background: @tb; border-bottom: 1px solid @ln; }
#appTitle { color: @tx; font-weight: 600; padding: 0 8px; }
QFrame#resourcePopup, QFrame#helpPopup { background: @pn; border: 1px solid @ln3; }
#popupTitle, #helpTitle { color: @tx; font-weight: 600; }
#popupDetail, #helpBody { color: @tx2; }
#helpDetail { color: @tx3; }
QToolButton#helpButton { color: @tx3; border: 1px solid @ln2; border-radius: 9px; padding: 0; min-width: 16px; min-height: 16px; }
QToolButton#helpButton:hover { color: @ac; border-color: @ac; }
)";

}  // namespace

QString themeId(Theme theme) {
  return theme == Theme::Dark ? QStringLiteral("dark") : QStringLiteral("light");
}

QStringList themeTokenNames() {
  QStringList names;
  for (const auto& t : kTokens) names << QString::fromLatin1(t.name);
  return names;
}

QColor themeColor(Theme theme, QStringView token) {
  const char* hex = tokenHex(theme, token);
  return hex ? QColor(QString::fromLatin1(hex)) : QColor();
}

QPalette themePalette(Theme theme) {
  auto c = [theme](const char* token) { return themeColor(theme, QString::fromLatin1(token)); };
  QPalette p;
  p.setColor(QPalette::Window, c("bg"));
  p.setColor(QPalette::WindowText, c("tx"));
  p.setColor(QPalette::Base, c("pn"));
  p.setColor(QPalette::AlternateBase, c("rs"));
  p.setColor(QPalette::Text, c("tx"));
  p.setColor(QPalette::PlaceholderText, c("tx4"));
  p.setColor(QPalette::Button, c("tb"));
  p.setColor(QPalette::ButtonText, c("tx2"));
  p.setColor(QPalette::BrightText, c("rec"));
  p.setColor(QPalette::Highlight, c("ac"));
  p.setColor(QPalette::HighlightedText, c("act"));
  p.setColor(QPalette::ToolTipBase, c("tb"));
  p.setColor(QPalette::ToolTipText, c("tx"));
  p.setColor(QPalette::Link, c("ac"));
  p.setColor(QPalette::LinkVisited, c("pu"));
  // Fusion 이 테두리 · 그림자를 그릴 때 쓰는 역할
  p.setColor(QPalette::Light, c("ln3"));
  p.setColor(QPalette::Midlight, c("ln2"));
  p.setColor(QPalette::Mid, c("ln"));
  p.setColor(QPalette::Dark, c("ch"));
  p.setColor(QPalette::Shadow, c("ch"));
  for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::HighlightedText,
                    QPalette::PlaceholderText})
    p.setColor(QPalette::Disabled, role, c("tx4"));
  p.setColor(QPalette::Disabled, QPalette::Highlight, c("ln2"));
  return p;
}

QString applyThemeTokens(const QString& tpl, Theme theme) {
  // 가장 긴 이름으로 맞춘다(@ln2 가 @ln 으로 잘리지 않게).
  static const QRegularExpression re(QStringLiteral("@([a-z][a-z0-9]*)"));
  QString out;
  out.reserve(tpl.size());
  qsizetype last = 0;
  for (auto it = re.globalMatch(tpl); it.hasNext();) {
    const auto m = it.next();
    out += QStringView(tpl).mid(last, m.capturedStart() - last);
    const char* hex = tokenHex(theme, m.capturedView(1));
    out += hex ? QString::fromLatin1(hex) : m.captured(0);
    last = m.capturedEnd();
  }
  out += QStringView(tpl).mid(last);
  return out;
}

QString themeStyleSheet(Theme theme) { return applyThemeTokens(QString::fromLatin1(kStyleTemplate), theme); }

ThemeManager& ThemeManager::instance() {
  static ThemeManager manager;
  return manager;
}

ThemeManager::ThemeManager() {
  // 기본 Windows 스타일은 팔레트 색 일부를 무시하므로 어디서나 같게 그리는 Fusion 을 쓴다.
  QApplication::setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
  restore();
}

static QString clientIni() { return appDataDir() + QStringLiteral("/client.ini"); }

void ThemeManager::setTheme(Theme theme) {
  if (theme == theme_) return;
  theme_ = theme;
  apply();
  QSettings(clientIni(), QSettings::IniFormat).setValue(QStringLiteral("ui/theme"), themeId(theme));
  emit themeChanged(theme);
}

void ThemeManager::toggle() { setTheme(theme_ == Theme::Dark ? Theme::Light : Theme::Dark); }

void ThemeManager::restore() {
  const QString id = QSettings(clientIni(), QSettings::IniFormat).value(QStringLiteral("ui/theme")).toString();
  const Theme saved = id == themeId(Theme::Light) ? Theme::Light : Theme::Dark;
  const bool changed = saved != theme_;
  theme_ = saved;
  apply();
  if (changed) emit themeChanged(theme_);
}

void ThemeManager::apply() {
  QApplication::setPalette(themePalette(theme_));
  qApp->setStyleSheet(themeStyleSheet(theme_));
}

}  // namespace nvr::client::ui
