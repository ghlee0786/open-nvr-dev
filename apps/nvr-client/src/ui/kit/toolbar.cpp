#include "ui/kit/toolbar.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>

#include "ui/help_button.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::ui::kit {

namespace {

HelpButton* putHelp(QHBoxLayout* box, QWidget* owner, HelpButton*& slot, const QString& title, const QString& body,
                    const QString& detail) {
  delete slot;
  slot = new HelpButton(title, body, detail, owner);
  slot->setAccessibleName(title + QStringLiteral(" 도움말"));
  box->addSpacing(metrics::kSpaceSm);  // ? 둘레 24px 원이 이웃 대상과 겹치지 않게
  box->addWidget(slot);
  return slot;
}

}  // namespace

Toolbar::Toolbar(QWidget* parent) : QWidget(parent), box_(new QHBoxLayout(this)) {
  setObjectName(QStringLiteral("toolbar"));
  setAttribute(Qt::WA_StyledBackground);
  setFixedHeight(metrics::kToolbar);
  setThemedStyle(this, QStringLiteral("#toolbar { background: {{tb}}; border-bottom: 1px solid {{ln}}; }"
                                      " #toolbarSeparator { background: {{ln2}}; }"));
  box_->setContentsMargins(metrics::kSpaceMd, 0, metrics::kSpaceMd, 0);
  box_->setSpacing(metrics::kSpaceMd);
}

void Toolbar::addWidget(QWidget* w) { box_->addWidget(w); }

void Toolbar::addSeparator() {
  auto* line = new QFrame(this);
  line->setObjectName(QStringLiteral("toolbarSeparator"));
  line->setFixedSize(1, metrics::kControlSmall - metrics::kSpaceXs);
  box_->addWidget(line);
}

void Toolbar::addStretch() { box_->addStretch(1); }

HelpButton* Toolbar::setHelp(const QString& title, const QString& body, const QString& detail) {
  return putHelp(box_, this, help_, title, body, detail);
}

SectionHeader::SectionHeader(const QString& title, Level level, QWidget* parent)
    : QWidget(parent), box_(new QHBoxLayout(this)), title_(new QLabel(title, this)) {
  setObjectName(QStringLiteral("sectionHeader"));
  title_->setObjectName(QStringLiteral("sectionTitle"));
  switch (level) {
    case Level::Screen: title_->setFont(uiFont(metrics::kTextLg, QFont::DemiBold)); break;
    case Level::Panel: title_->setFont(uiFont(metrics::kTextMd, QFont::DemiBold)); break;
    case Level::Group: title_->setFont(uiFont(metrics::kTextSm, QFont::DemiBold)); break;
  }
  setThemedStyle(this, level == Level::Group ? QStringLiteral("#sectionTitle { color: {{tx3}}; }")
                                             : QStringLiteral("#sectionTitle { color: {{tx}}; }"));
  box_->setContentsMargins(0, 0, 0, 0);
  box_->setSpacing(metrics::kSpaceMd);
  box_->addWidget(title_);
  box_->addStretch(1);
}

void SectionHeader::setTitle(const QString& title) { title_->setText(title); }

QString SectionHeader::title() const { return title_->text(); }

void SectionHeader::addWidget(QWidget* w) {
  // ? 가 있으면 그 앞에 — ? 는 늘 오른쪽 끝
  const int at = help_ ? box_->indexOf(help_) - 1 : box_->count();
  box_->insertWidget(at, w);
}

HelpButton* SectionHeader::setHelp(const QString& title, const QString& body, const QString& detail) {
  return putHelp(box_, this, help_, title, body, detail);
}

}  // namespace nvr::client::ui::kit
