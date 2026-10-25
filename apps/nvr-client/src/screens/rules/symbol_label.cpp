#include "screens/rules/symbol_label.h"

#include <QHBoxLayout>
#include <QLabel>

#include "ui/icons.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::rules {

namespace m = ui::metrics;

SymbolLabel::SymbolLabel(QWidget* parent) : QWidget(parent) {
  auto* row = new QHBoxLayout(this);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpaceXs + 1);
  sym_ = new QLabel(this);
  sym_->setAccessibleName(QString());  // 장식 — 뜻은 옆 글자가 전한다
  sym_->hide();
  row->addWidget(sym_, 0, Qt::AlignVCenter);
  text_ = new QLabel(this);
  text_->setFont(ui::uiFont(m::kTextSm));
  row->addWidget(text_, 1, Qt::AlignVCenter);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this] { paint(); });
}

void SymbolLabel::set(const QString& icon, const QString& text, const QString& tone) {
  icon_ = icon;
  tone_ = tone;
  text_->setText(text);
  setAccessibleName(text);
  paint();
  relayout();
}

void SymbolLabel::setText(const QString& text) {
  text_->setText(text);
  setAccessibleName(text);
  relayout();
}

// 글자 · 아이콘이 바뀌면 크기 힌트를 바로 다시 계산해 부모 레이아웃에 알린다(다음 이벤트 차례까지 잘려 보이지 않게)
void SymbolLabel::relayout() {
  layout()->invalidate();
  layout()->activate();
  updateGeometry();
}

void SymbolLabel::setTextFont(const QFont& font) { text_->setFont(font); }

void SymbolLabel::setIconSize(int px) {
  px_ = px;
  paint();
}

void SymbolLabel::setTextTone(const QString& tone) {
  text_tone_ = tone;
  text_tone_set_ = true;
  paint();
}

QString SymbolLabel::text() const { return text_->text(); }

void SymbolLabel::paint() {
  const auto& theme = ui::ThemeManager::instance();
  const QString icon_tone = tone_.isEmpty() ? QStringLiteral("tx2") : tone_;
  if (icon_.isEmpty()) {
    sym_->hide();
  } else {
    sym_->setPixmap(ui::iconPixmap(icon_, px_, theme.color(icon_tone), devicePixelRatioF()));
    sym_->show();
  }
  layout()->invalidate();
  const QString t = text_tone_set_ ? text_tone_ : tone_;
  text_->setStyleSheet(t.isEmpty() ? QString() : QStringLiteral("color: %1;").arg(theme.color(t).name()));
}

}  // namespace nvr::client::screens::rules
