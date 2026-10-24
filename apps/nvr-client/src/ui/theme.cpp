#include "ui/theme.h"

#include <utility>

#include <QApplication>
#include <QRegularExpression>
#include <QSettings>

#include "common/paths.h"
#include "ui/focus_ring.h"
#include "ui/metrics.h"

namespace nvr::client::ui {

namespace {

struct Token {
  const char* name;
  const char* dark;
  const char* light;
};

// 디자인 시스템의 테마 토큰 표. 반투명 색은 #AARRGGBB 로 적는다. 코드 · QSS 의 색은 모두 이 표(와 kVideo)에서 나온다.
constexpr Token kTokens[] = {
    {"bg", "#0B0E12", "#EDF0F4"},     {"ch", "#080A0D", "#FFFFFF"},     {"pn", "#12161C", "#FFFFFF"},
    {"tb", "#161B22", "#F6F8FA"},     {"rs", "#1C2530", "#EEF2F6"},     {"sel", "#1B2533", "#E6EFFC"},
    {"acb", "#1E3A5F", "#DCE9FB"},    {"ln", "#232A34", "#DDE3E9"},     {"ln2", "#2C3440", "#CBD3DB"},
    {"ln3", "#5E6A7B", "#808B97"},    {"tx", "#E7EBF0", "#15202B"},     {"tx2", "#C5CDD8", "#34424F"},
    {"tx3", "#A3ADBA", "#55626F"},    {"tx4", "#87919F", "#5F6B78"},    {"ac", "#4D9BFF", "#1A66D1"},
    {"act", "#FFFFFF", "#0B3D91"},    {"inv", "#08111E", "#FFFFFF"},    {"rec", "#FF5B52", "#D93A32"},
    {"rect", "#FF8A82", "#C0362F"},   {"ev", "#FFA53D", "#BD7010"},     {"evt", "#FFC27A", "#9A5800"},
    {"ok", "#36D399", "#1A8F59"},     {"okt", "#8CF0C4", "#12704A"},    {"pu", "#B48CFF", "#7C4DDB"},
    {"okb", "#123326", "#E3F6EC"},    {"wb", "#2B2010", "#FFF4E0"},     {"bb", "#2A1515", "#FDECEC"},
    {"wl", "#7A5320", "#E9B66B"},     {"bl", "#6A2E2E", "#EBA3A0"},     {"lane", "#4A7DB8", "#2F6BC4"},
    {"laneev", "#E8912D", "#C2661C"}, {"hatch1", "#161B22", "#EEF2F6"}, {"hatch2", "#1C222B", "#DDE3E9"},
    {"sh", "#8C000000", "#2E101828"},
};

// 영상 위 고정색 — 영상은 두 테마 모두 어두우므로 테마를 따르지 않는다. vov = rgba(8,11,15,0.82).
constexpr std::pair<const char*, const char*> kVideo[] = {
    {"vbg", "#0E1218"},  {"vov", "#D1080B0F"}, {"vtx", "#E7EBF0"},   {"vtx2", "#C5CDD8"}, {"vtx3", "#A3ADBA"},
    {"vrec", "#FF8A82"}, {"vev", "#FFC27A"},   {"vok", "#8CF0C4"},   {"vac", "#4D9BFF"},  {"vact", "#A9CDFF"},
    {"vrecl", "#FF5B52"}, {"vevl", "#FFA53D"}, {"vbl", "#B04842"},   {"vwl", "#8A6A2E"},
};

const Token* findToken(QStringView name) {
  for (const auto& t : kTokens)
    if (name == QLatin1StringView(t.name)) return &t;
  return nullptr;
}

QColor mix(const QColor& fg, const QColor& bg, double a) {
  return QColor::fromRgbF(static_cast<float>(fg.redF() * a + bg.redF() * (1 - a)),
                          static_cast<float>(fg.greenF() * a + bg.greenF() * (1 - a)),
                          static_cast<float>(fg.blueF() * a + bg.blueF() * (1 - a)));
}

// QSS 에 넣을 크기 이름. QSS 의 min-height 는 내용 높이라 테두리(1px × 2)를 뺀 값을 둔다.
struct Metric {
  const char* name;
  int px;
};
constexpr Metric kMetrics[] = {
    {"r-xs", metrics::kRadiusXs},
    {"r-sm", metrics::kRadiusSm},
    {"r-md", metrics::kRadiusMd},
    {"r-lg", metrics::kRadiusLg},
    {"h-ctl", metrics::kControl - 2},
    {"h-ctl-focus", metrics::kControl - 4},  // 포커스 테두리 2px — 크기가 변하지 않게 내용을 줄인다
    {"h-tab", metrics::kTab - 2},
    {"h-status", metrics::kStatusBar},
    {"h-help", metrics::kHelpButton - 2},
    {"r-help", metrics::kHelpButton / 2},
    {"t-xs", metrics::kTextXs},
};

// 앱 QSS 템플릿 — {{토큰}} 자리에 색, {{크기}} 자리에 px 가 들어간다. 여기에 색 · 크기 숫자를 직접 쓰지 않는다.
// 버튼 변형은 동적 속성 kind(primary · ghost · danger), 입력 오류는 state="error".
// QToolButton 의 좌우 여백이 4px 인 것은 Fusion 이 도구 버튼에 자체 여백을 더하기 때문이다(합쳐서 문서의 8px 쯤).
constexpr char kStyleTemplate[] = R"(
QMainWindow, QDialog { background: {{bg}}; color: {{tx}}; }
QMainWindow::separator { background: {{ln}}; width: 1px; height: 1px; }
QDockWidget { color: {{tx2}}; }
QDockWidget::title { background: {{tb}}; color: {{tx2}}; padding: 5px 8px; border-bottom: 1px solid {{ln}}; text-align: left; }
QStatusBar { background: {{tb}}; color: {{tx3}}; border-top: 1px solid {{ln}}; min-height: {{h-status}}; }
QStatusBar::item { border: none; }
QToolTip { background: {{rs}}; color: {{tx}}; border: 1px solid {{ln3}}; padding: 4px 8px; }
QToolButton { background: transparent; color: {{tx2}}; border: 1px solid transparent; border-radius: {{r-md}}; padding: 0 4px; min-height: {{h-ctl}}; }
QToolButton:hover { background: {{rs}}; color: {{tx}}; }
QToolButton:pressed { background: {{sel}}; }
QToolButton:checked { background: {{acb}}; color: {{act}}; }
QToolButton:disabled { color: {{txd}}; }
QToolButton::menu-indicator { image: none; width: 0; }
QPushButton { background: {{pn}}; color: {{tx}}; border: 1px solid {{ln2}}; border-radius: {{r-md}}; padding: 0 12px; min-height: {{h-ctl}}; }
QPushButton:hover { background: {{rs}}; }
QPushButton:pressed { background: {{sel}}; }
QPushButton:disabled { color: {{txd}}; }
QPushButton[kind="primary"] { background: {{ac}}; border-color: {{ac}}; color: {{inv}}; font-weight: 600; }
QPushButton[kind="primary"]:hover { background: {{ach}}; border-color: {{ach}}; }
QPushButton[kind="ghost"] { background: transparent; border-color: transparent; color: {{tx2}}; }
QPushButton[kind="ghost"]:hover { background: {{rs}}; }
QPushButton[kind="danger"] { background: {{rec}}; border-color: {{rec}}; color: {{inv}}; font-weight: 600; }
QPushButton[kind="danger"]:hover { background: {{rech}}; border-color: {{rech}}; }
QPushButton[kind="primary"]:disabled, QPushButton[kind="danger"]:disabled { background: {{rs}}; border-color: {{ln2}}; color: {{txd}}; }
QLineEdit { background: {{bg}}; color: {{tx}}; border: 1px solid {{ln3}}; border-radius: {{r-md}}; padding: 0 8px; min-height: {{h-ctl}}; selection-background-color: {{ac}}; selection-color: {{inv}}; }
QLineEdit:focus { border: 2px solid {{ac}}; padding: 0 7px; min-height: {{h-ctl-focus}}; }
QLineEdit[state="error"] { border-color: {{rec}}; }
QLineEdit:read-only { background: {{rs}}; border-color: {{ln}}; }
QLineEdit:disabled { background: {{rs}}; color: {{txd}}; }
QLabel[state="error"] { color: {{rect}}; }
QMenu { background: {{pn}}; color: {{tx}}; border: 1px solid {{ln3}}; padding: 4px; }
QMenu::item { padding: 5px 24px 5px 12px; border-radius: {{r-sm}}; }
QMenu::item:selected { background: {{rs}}; color: {{tx}}; }
QMenu::item:disabled { color: {{txd}}; }
QMenu::separator { height: 1px; background: {{ln}}; margin: 4px 8px; }
QScrollBar:vertical { background: {{bg}}; width: 10px; margin: 0; }
QScrollBar:horizontal { background: {{bg}}; height: 10px; margin: 0; }
QScrollBar::handle:vertical { background: {{ln2}}; border-radius: {{r-sm}}; min-height: 24px; }
QScrollBar::handle:horizontal { background: {{ln2}}; border-radius: {{r-sm}}; min-width: 24px; }
QScrollBar::handle:hover { background: {{ln3}}; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: none; }
QTabBar::tab { background: {{tb}}; color: {{tx3}}; border: 1px solid {{ln}}; border-bottom: none; padding: 0 12px; min-height: {{h-tab}}; }
QTabBar::tab:selected { background: {{pn}}; color: {{tx}}; border-top: 2px solid {{ac}}; }
QTabBar::tab:hover:!selected { background: {{rs}}; color: {{tx2}}; }
QTabBar::tab:disabled { color: {{txd}}; }
QTableView, QTreeView, QListView { background: {{pn}}; color: {{tx}}; border: 1px solid {{ln}}; gridline-color: {{ln}}; selection-background-color: {{sel}}; selection-color: {{tx}}; }
QAbstractItemView::item:selected { background: {{sel}}; color: {{tx}}; }
QAbstractItemView::item:hover { background: {{rs}}; }
QHeaderView::section { background: {{tb}}; color: {{tx3}}; font-weight: 600; border: none; border-right: 1px solid {{ln}}; border-bottom: 1px solid {{ln}}; padding: 3px 6px; }
#appBar { background: {{ch}}; border-bottom: 1px solid {{ln}}; }
#appTitle { color: {{tx}}; }
QFrame#resourcePopup, QFrame#helpPopup { background: {{pn}}; border: 1px solid {{ln3}}; }
#popupTitle, #helpTitle { color: {{tx}}; font-weight: 600; }
#popupDetail, #helpBody { color: {{tx2}}; }
#helpDetail { color: {{tx3}}; }
QToolButton#helpButton { color: {{tx3}}; border: 1px solid {{ln3}}; border-radius: {{r-help}}; padding: 0; min-width: {{h-help}}; max-width: {{h-help}}; min-height: {{h-help}}; max-height: {{h-help}}; font-size: {{t-xs}}; font-weight: 600; }
QToolButton#helpButton:hover { color: {{ac}}; border-color: {{ac}}; }
)";

QString cssColor(const QColor& c) {
  if (c.alpha() == 255) return c.name();
  return QStringLiteral("rgba(%1, %2, %3, %4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alphaF(), 0, 'f', 2);
}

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
  if (const Token* t = findToken(token)) return QColor(QString::fromLatin1(theme == Theme::Dark ? t->dark : t->light));
  // 계산 토큰: 비활성 글자(45%) · 주 버튼 · 위험 버튼 hover(다크는 8% 밝게, 라이트는 8% 어둡게)
  if (token == u"txd") return mix(themeColor(theme, u"tx"), themeColor(theme, u"pn"), kDisabledOpacity);
  if (token == u"ach" || token == u"rech") {
    const QColor c = themeColor(theme, token == u"ach" ? u"ac" : u"rec");
    return theme == Theme::Dark ? c.lighter(108) : c.darker(108);
  }
  return {};
}

QStringList videoTokenNames() {
  QStringList names;
  for (const auto& [name, hex] : kVideo) names << QString::fromLatin1(name);
  return names;
}

QColor videoColor(QStringView token) {
  for (const auto& [name, hex] : kVideo)
    if (token == QLatin1StringView(name)) return QColor(QString::fromLatin1(hex));
  return {};
}

QPalette themePalette(Theme theme) {
  auto c = [theme](const char* token) { return themeColor(theme, QString::fromLatin1(token)); };
  // setColor(role, …) 는 모든 그룹에 넣는다 — Active = Inactive 라 다른 모니터의 비활성 창에서도 선택이 흐려지지 않는다.
  QPalette p;
  p.setColor(QPalette::Window, c("bg"));
  p.setColor(QPalette::WindowText, c("tx"));
  p.setColor(QPalette::Text, c("tx"));
  p.setColor(QPalette::ButtonText, c("tx"));
  p.setColor(QPalette::Base, c("pn"));
  p.setColor(QPalette::AlternateBase, c("tb"));
  p.setColor(QPalette::Button, c("pn"));
  p.setColor(QPalette::ToolTipBase, c("rs"));
  p.setColor(QPalette::ToolTipText, c("tx"));
  p.setColor(QPalette::PlaceholderText, c("tx4"));
  // Fusion 은 Highlight 를 진행 막대 · 체크 표시에도 쓴다 — 목록 선택 행만 QSS 로 sel 을 준다.
  p.setColor(QPalette::Highlight, c("ac"));
  p.setColor(QPalette::HighlightedText, c("inv"));
  p.setColor(QPalette::Accent, c("ac"));
  p.setColor(QPalette::Link, c("ac"));
  p.setColor(QPalette::LinkVisited, c("ac"));
  p.setColor(QPalette::BrightText, c("rect"));
  p.setColor(QPalette::Light, c("tb"));
  p.setColor(QPalette::Midlight, c("rs"));
  p.setColor(QPalette::Mid, c("ln2"));
  p.setColor(QPalette::Dark, c("ln3"));
  p.setColor(QPalette::Shadow, c("ch"));
  for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
    p.setColor(QPalette::Disabled, role, c("txd"));
  for (auto role : {QPalette::Base, QPalette::Button}) p.setColor(QPalette::Disabled, role, c("rs"));
  return p;
}

QString applyThemeTokens(const QString& tpl, Theme theme) {
  static const QRegularExpression re(QStringLiteral("\\{\\{([a-z0-9-]+)\\}\\}"));
  QString out;
  out.reserve(tpl.size());
  qsizetype last = 0;
  for (auto it = re.globalMatch(tpl); it.hasNext();) {
    const auto m = it.next();
    out += QStringView(tpl).mid(last, m.capturedStart() - last);
    const QStringView name = m.capturedView(1);
    QString value;
    if (const QColor c = themeColor(theme, name); c.isValid()) value = cssColor(c);
    for (const auto& metric : kMetrics)
      if (name == QLatin1StringView(metric.name)) value = QString::number(metric.px) + QStringLiteral("px");
    out += value.isEmpty() ? m.captured(0) : value;
    last = m.capturedEnd();
  }
  out += QStringView(tpl).mid(last);
  return out;
}

QString themeStyleSheet(Theme theme) { return applyThemeTokens(QString::fromLatin1(kStyleTemplate), theme); }

QFont uiFont(int px, QFont::Weight weight) {
  // 본문 글꼴은 시스템 글꼴(맑은 고딕 → Segoe UI)이다. Pretendard 를 번들하는 안을 100% 배율에서 맑은 고딕과
  // 나란히 렌더해 보니 12px 이하 한글 받침이 뭉개져("층" 이 "종" 처럼) 읽기 어려워 쓰지 않았다.
  // Linux 처럼 둘 다 없으면 Qt 가 시스템 기본 글꼴로 대체한다.
  QFont f;
  f.setFamilies({QStringLiteral("Malgun Gothic"), QStringLiteral("Segoe UI")});
  f.setPixelSize(px);
  f.setWeight(weight);
  return f;
}

void setTabularNumbers(QFont& font) { font.setFeature(QFont::Tag("tnum"), 1); }

ThemeManager& ThemeManager::instance() {
  static ThemeManager manager;
  return manager;
}

ThemeManager::ThemeManager() {
  // 기본 Windows 스타일은 팔레트 색 일부를 무시하므로 어디서나 같게 그리는 Fusion(+ 포커스 링)을 쓴다.
  QApplication::setStyle(new FocusRingStyle);
  installFocusRing();
  QApplication::setFont(uiFont(metrics::kTextBody));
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
