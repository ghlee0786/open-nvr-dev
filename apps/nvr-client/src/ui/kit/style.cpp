#include "ui/kit/style.h"

#include <QStyle>
#include <QVariant>
#include <QWidget>

#include "ui/theme.h"

namespace nvr::client::ui::kit {

void setThemedStyle(QWidget* w, const QString& tpl) {
  auto& tm = ThemeManager::instance();
  // 템플릿은 속성에 두고 연결은 한 번만 — 같은 위젯에 다시 불러도 연결이 쌓이지 않는다.
  const bool connected = w->property("nvrStyleTpl").isValid();
  w->setProperty("nvrStyleTpl", tpl);
  w->setStyleSheet(applyThemeTokens(tpl, tm.theme()));
  if (!connected)
    QObject::connect(&tm, &ThemeManager::themeChanged, w, [w](Theme t) {
      w->setStyleSheet(applyThemeTokens(w->property("nvrStyleTpl").toString(), t));
    });
}

void repolish(QWidget* w) {
  w->style()->unpolish(w);
  w->style()->polish(w);
  w->update();
}

}  // namespace nvr::client::ui::kit
