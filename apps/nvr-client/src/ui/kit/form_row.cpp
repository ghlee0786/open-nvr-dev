#include "ui/kit/form_row.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QVBoxLayout>

#include "ui/icons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::ui::kit {

FormRow::FormRow(const QString& label, QWidget* field, QWidget* parent, bool required)
    : QWidget(parent), field_(field), help_(new QLabel(this)), error_row_(new QWidget(this)),
      error_icon_(new QLabel(error_row_)), error_(new QLabel(error_row_)) {
  setObjectName(QStringLiteral("formRow"));
  setThemedStyle(this, QStringLiteral("#formLabel { color: {{tx2}}; } #formHelp { color: {{tx3}}; }"
                                      " #formError { color: {{rect}}; }"));
  auto* box = new QVBoxLayout(this);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(metrics::kSpaceXs);

  auto* title = new QLabel(required ? label + QStringLiteral(" *") : label, this);
  title->setObjectName(QStringLiteral("formLabel"));
  title->setFont(uiFont(metrics::kTextSm, QFont::Medium));
  title->setBuddy(field_);
  box->addWidget(title);
  field_->setParent(this);
  field_->setAccessibleName(required ? label + QStringLiteral(" 필수") : label);
  box->addWidget(field_);

  help_->setObjectName(QStringLiteral("formHelp"));
  help_->setFont(uiFont(metrics::kTextSm));
  help_->setWordWrap(true);
  help_->hide();
  box->addWidget(help_);

  auto* erow = new QHBoxLayout(error_row_);
  erow->setContentsMargins(0, 0, 0, 0);
  erow->setSpacing(metrics::kSpaceXs);
  error_icon_->setFixedSize(metrics::kIconXs, metrics::kIconXs);
  error_->setObjectName(QStringLiteral("formError"));
  error_->setFont(uiFont(metrics::kTextSm));
  error_->setWordWrap(true);
  erow->addWidget(error_icon_, 0, Qt::AlignTop);
  erow->addWidget(error_, 1);
  error_row_->hide();
  box->addWidget(error_row_);
  connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
    if (hasError()) setError(error());
  });
}

void FormRow::setHelpText(const QString& text) {
  help_->setText(text);
  help_->setVisible(!text.isEmpty());
}

QString FormRow::error() const { return error_->text(); }

void FormRow::setError(const QString& text) {
  error_->setText(text);
  error_row_->setVisible(!text.isEmpty());
  error_icon_->setPixmap(iconPixmap(QStringLiteral("x-circle-fill"), metrics::kIconXs,
                                    ThemeManager::instance().color(u"rec"), devicePixelRatioF()));
  // 앱 QSS 의 QLineEdit[state="error"] 가 테두리를 rec 로 칠한다
  field_->setProperty("state", text.isEmpty() ? QVariant() : QVariant(QStringLiteral("error")));
  repolish(field_);
}

}  // namespace nvr::client::ui::kit
