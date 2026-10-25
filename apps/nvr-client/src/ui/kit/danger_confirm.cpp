#include "ui/kit/danger_confirm.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

#include "ui/kit/form_row.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::ui::kit {

namespace {
constexpr int kDialogWidth = 400;
constexpr int kDialogPadding = 20;
}  // namespace

DangerConfirm::DangerConfirm(const QString& title, const QString& impact, const QString& target,
                             const QString& action, QWidget* parent)
    : QDialog(parent), target_(target), reason_(new QLineEdit(this)), name_(new QLineEdit(this)) {
  setObjectName(QStringLiteral("dangerConfirm"));
  setWindowTitle(title);
  setModal(true);
  setFixedWidth(kDialogWidth);
  auto* box = new QVBoxLayout(this);
  box->setContentsMargins(kDialogPadding, kDialogPadding, kDialogPadding, kDialogPadding);
  box->setSpacing(metrics::kSpaceLg);

  auto* head = new QLabel(title, this);
  head->setObjectName(QStringLiteral("dangerTitle"));
  head->setFont(uiFont(metrics::kTextMd, QFont::DemiBold));
  box->addWidget(head);
  auto* impact_label = new QLabel(impact, this);
  impact_label->setObjectName(QStringLiteral("dangerImpact"));
  impact_label->setWordWrap(true);
  box->addWidget(impact_label);

  reason_->setObjectName(QStringLiteral("dangerReason"));
  reason_row_ = new FormRow(QStringLiteral("사유"), reason_, this, true);
  box->addWidget(reason_row_);
  name_->setObjectName(QStringLiteral("dangerName"));
  name_->setPlaceholderText(target_);
  box->addWidget(new FormRow(QStringLiteral("확인을 위해 '%1' 을(를) 입력하세요").arg(target_), name_, this, true));

  auto* buttons = new QDialogButtonBox(this);
  execute_ = buttons->addButton(action, QDialogButtonBox::AcceptRole);
  execute_->setObjectName(QStringLiteral("dangerExecute"));
  execute_->setProperty("kind", QStringLiteral("danger"));
  execute_->setAutoDefault(false);
  cancel_ = buttons->addButton(QStringLiteral("취소"), QDialogButtonBox::RejectRole);
  cancel_->setObjectName(QStringLiteral("dangerCancel"));
  cancel_->setDefault(true);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  box->addWidget(buttons);

  connect(reason_, &QLineEdit::textChanged, this, &DangerConfirm::refresh);
  connect(name_, &QLineEdit::textChanged, this, &DangerConfirm::refresh);
  refresh();
}

void DangerConfirm::setReasonRequired(bool required) {
  reason_required_ = required;
  reason_row_->setVisible(required);
  refresh();
}

QString DangerConfirm::reason() const { return reason_->text().trimmed(); }

void DangerConfirm::refresh() {
  // 대상 이름은 정확히 같아야 한다(앞뒤 공백 · 대소문자도) — 비슷한 이름의 다른 대상을 지우지 않게
  const bool ok = name_->text() == target_ && (!reason_required_ || !reason().isEmpty());
  execute_->setEnabled(ok);
  execute_->setToolTip(ok ? QString()
                          : reason_required_ && reason().isEmpty() ? QStringLiteral("사유를 입력해야 실행할 수 있습니다")
                                                                   : QStringLiteral("대상 이름이 같아야 실행할 수 있습니다"));
}

}  // namespace nvr::client::ui::kit
