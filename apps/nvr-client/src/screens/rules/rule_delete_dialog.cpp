#include "screens/rules/rule_delete_dialog.h"

#include <QEvent>
#include <QFrame>
#include <QGraphicsDropShadowEffect>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::rules {

namespace m = ui::metrics;

namespace {
constexpr int kCardWidth = 420;  // 캔버스 max-width 420
constexpr int kCardPad = 18;     // 캔버스 padding 18 · gap 12
}  // namespace

RuleDeleteDialog::RuleDeleteDialog(QWidget* host, const QString& name, const QString& impact, bool can_turn_off)
    : QDialog(host) {
  // 주 창 안의 자식 판(창 틀 없음) — 덮는 판이 주 창과 같은 크기로 따라간다
  setWindowFlags(Qt::Widget);
  setObjectName(QStringLiteral("S19-06-dialog"));
  setAccessibleName(QStringLiteral("규칙 삭제 확인"));
  setAttribute(Qt::WA_NoSystemBackground);
  setAutoFillBackground(false);
  if (host) {
    setGeometry(host->rect());
    host->installEventFilter(this);
  }

  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(m::kSpaceXl, m::kSpaceXl, m::kSpaceXl, m::kSpaceXl);
  auto* card = new QFrame(this);
  card->setObjectName(QStringLiteral("S19-06-dialog-card"));
  card->setAttribute(Qt::WA_StyledBackground);
  card->setFixedWidth(kCardWidth);
  auto* shadow = new QGraphicsDropShadowEffect(card);
  shadow->setBlurRadius(48);
  shadow->setOffset(0, 20);
  shadow->setColor(ui::ThemeManager::instance().color(u"sh"));
  card->setGraphicsEffect(shadow);
  outer->addStretch(1);
  outer->addWidget(card, 0, Qt::AlignHCenter);
  outer->addStretch(1);

  auto* col = new QVBoxLayout(card);
  col->setContentsMargins(kCardPad, kCardPad, kCardPad, kCardPad);
  col->setSpacing(m::kSpaceLg);
  auto text = [card](const QString& t, int px, QFont::Weight w, const QString& role = {}) {
    auto* l = new QLabel(t, card);
    l->setFont(ui::uiFont(px, w));
    l->setWordWrap(true);
    if (!role.isEmpty()) l->setProperty("role", role);
    return l;
  };
  auto* title = text(QStringLiteral("규칙 삭제"), m::kTextMd, QFont::DemiBold);
  title->setObjectName(QStringLiteral("S19-06-dialog-title"));
  col->addWidget(title);
  auto* body = text(QStringLiteral("'%1' 규칙을 삭제합니다.").arg(name), m::kTextBody, QFont::Normal);
  body->setObjectName(QStringLiteral("S19-06-dialog-body"));
  col->addWidget(body);

  auto* box = new QFrame(card);
  box->setObjectName(QStringLiteral("S19-06-dialog-impact"));
  box->setAttribute(Qt::WA_StyledBackground);
  auto* bcol = new QVBoxLayout(box);
  bcol->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd, m::kSpaceMd + 2, m::kSpaceMd);
  bcol->setSpacing(m::kSpaceXs);
  auto* first = new QLabel(impact, box);
  first->setObjectName(QStringLiteral("S19-06-dialog-impact-text"));
  first->setFont(ui::uiFontF(12.5));
  first->setWordWrap(true);
  bcol->addWidget(first);
  auto* kept = new QLabel(QStringLiteral("지난 이벤트 · 알람 기록은 남습니다."), box);
  kept->setFont(ui::uiFontF(12.5));
  kept->setProperty("role", QStringLiteral("muted"));
  bcol->addWidget(kept);
  col->addWidget(box);

  auto* hint = text(QStringLiteral("잠시 멈추려면 삭제 대신 끄기를 쓰세요."), m::kTextSm, QFont::Normal, QStringLiteral("muted"));
  hint->setObjectName(QStringLiteral("S19-06-dialog-hint"));
  col->addWidget(hint);

  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceMd);
  delete_ = ui::kit::dangerButton(QStringLiteral("삭제"), card);
  delete_->setObjectName(QStringLiteral("S19-06-doDelete"));
  delete_->setAutoDefault(false);
  connect(delete_, &QPushButton::clicked, this, &QDialog::accept);
  row->addWidget(delete_);
  off_ = ui::kit::secondaryButton(QStringLiteral("끄기만"), card);
  off_->setObjectName(QStringLiteral("S19-06-offInstead"));
  off_->setAutoDefault(false);
  off_->setEnabled(can_turn_off);
  off_->setToolTip(can_turn_off ? QStringLiteral("규칙은 두고 끕니다(저장하면 적용)") : QStringLiteral("이미 꺼진 규칙입니다"));
  connect(off_, &QPushButton::clicked, this, [this] {
    reject();
    emit offRequested();
  });
  row->addWidget(off_);
  row->addStretch(1);
  cancel_ = ui::kit::ghostButton(QStringLiteral("취소"), card);
  cancel_->setObjectName(QStringLiteral("S19-06-cancel"));
  cancel_->setAutoDefault(false);
  connect(cancel_, &QPushButton::clicked, this, &QDialog::reject);
  row->addWidget(cancel_);
  col->addLayout(row);

  // 판 자체는 투명(앱 QSS 의 QDialog 배경을 덮어씀) — paintEvent 가 sh 로 흐리게만 칠해 뒤 화면이 비친다
  ui::kit::setThemedStyle(this, QStringLiteral("QDialog#S19-06-dialog { background: transparent; }"
                                               " #S19-06-dialog-card { background: {{pn}}; border: 1px solid {{ln3}}; border-radius: %1px; }"
                                               " #S19-06-dialog-impact { background: {{bb}}; border: 1px solid {{bl}}; border-radius: %2px; }"
                                               " QLabel { color: {{tx}}; background: transparent; }"
                                               " QLabel[role=\"muted\"] { color: {{tx3}}; }")
                                    .arg(m::kRadiusXl)
                                    .arg(m::kRadiusMd));
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, [this, shadow] {
    shadow->setColor(ui::ThemeManager::instance().color(u"sh"));
    update();
  });
  // 끝나면 판을 치운다(자식 위젯이라 WA_DeleteOnClose 대신)
  connect(this, &QDialog::finished, this, &QObject::deleteLater);
  cancel_->setFocus();
}

bool RuleDeleteDialog::eventFilter(QObject* watched, QEvent* event) {
  if (watched == parentWidget() && event->type() == QEvent::Resize) setGeometry(parentWidget()->rect());
  return QDialog::eventFilter(watched, event);
}

void RuleDeleteDialog::paintEvent(QPaintEvent*) {
  QPainter p(this);
  p.fillRect(rect(), ui::ThemeManager::instance().color(u"sh"));  // 캔버스 background: var(--sh)
}

}  // namespace nvr::client::screens::rules
