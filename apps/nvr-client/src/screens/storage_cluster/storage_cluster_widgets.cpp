#include "screens/storage_cluster/storage_cluster_widgets.h"

#include <algorithm>

#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QToolButton>
#include <QVBoxLayout>

#include "net/rest_client.h"
#include "screens/camera_settings/settings_widgets.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::storage_cluster {

namespace m = ui::metrics;
using nlohmann::json;

QString failReason(const net::ApiResult& r, const QString& perm) {
  if (r.error.http_status == 0) return QStringLiteral("서버 응답 없음");
  if (r.error.http_status == 403) return QStringLiteral("권한 없음 · %1 필요").arg(perm);
  if (r.error.http_status == 401) return QStringLiteral("비밀번호가 맞지 않습니다");
  if (r.error.http_status == 404 || r.error.http_status == 405 || r.error.http_status == 501)
    return QStringLiteral("서버 준비 중 · 이 동작을 아직 받지 않습니다");
  return r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status) : r.error.message;
}

// "이름 · 값" 한 줄
QHBoxLayout* kv(const QString& key, QWidget* value, QWidget* parent) {
  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceMd);
  auto* k = camera_settings::fieldLabel(key, parent);
  k->setFixedWidth(64);
  row->addWidget(k);
  row->addWidget(value, 1);
  return row;
}

QGridLayout* kvGrid() {
  auto* g = new QGridLayout;
  g->setContentsMargins(0, 0, 0, 0);
  g->setHorizontalSpacing(m::kSpaceLg);
  g->setVerticalSpacing(m::kSpaceSm);
  g->setColumnStretch(1, 1);
  return g;
}

QLabel* addKv(QGridLayout* grid, const QString& key, const QString& object_name, QWidget* parent) {
  const int row = grid->rowCount();
  auto* k = new QLabel(key, parent);
  k->setProperty("muted", true);
  grid->addWidget(k, row, 0, Qt::AlignLeft | Qt::AlignTop);
  auto* v = valueLabel(object_name, parent);
  grid->addWidget(v, row, 1);
  return v;
}

QFont monoFont(int px) { return ui::monoFont(px); }

QLabel* monoLabel(const QString& text, const QString& object_name, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setObjectName(object_name);
  l->setFont(monoFont(m::kTextSm));
  return l;
}

QLabel* valueLabel(const QString& object_name, QWidget* parent) {
  auto* l = new QLabel(parent);
  l->setObjectName(object_name);
  l->setWordWrap(true);
  return l;
}

QWidget* pendingMark(const QString& object_name, const QString& body, const QString& detail, QWidget* parent) {
  auto* w = new QWidget(parent);
  w->setObjectName(object_name);
  w->setProperty("screenState", QStringLiteral("server_pending"));
  auto* row = new QHBoxLayout(w);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpaceXs);
  auto* l = new QLabel(QStringLiteral("▲ 서버 준비 중"), w);
  l->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
  setLabelTone(l, QStringLiteral("warn"));
  row->addWidget(l);
  row->addWidget(new ui::HelpButton(QStringLiteral("서버 준비 중"), body, detail, w));
  row->addStretch(1);
  return w;
}

void clearLayout(QLayout* layout) {
  while (QLayoutItem* it = layout->takeAt(0)) {
    delete it->widget();
    if (QLayout* sub = it->layout()) clearLayout(sub);
    delete it;
  }
}

void setLabelTone(QWidget* w, const QString& tone) {
  if (w->property("tone").toString() == tone) return;
  w->setProperty("tone", tone);
  ui::kit::repolish(w);
}

QString storageClusterStyle() {
  return QStringLiteral(
             " QLabel[tone=\"idle\"] { color: {{tx3}}; }"
             // 분할 버튼(.seg)
             " QFrame[seg=\"true\"] { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: %1px; }"
             " QFrame[seg=\"true\"] QToolButton { border: none; border-radius: %2px; padding: %3px %4px; background: transparent;"
             "   color: {{tx3}}; }"
             " QFrame[seg=\"true\"] QToolButton:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }"
             " QFrame[seg=\"true\"] QToolButton:hover:!checked { color: {{tx}}; }"
             // 대화 상자(.dlg)
             " QDialog[panel=\"true\"] { background: {{pn}}; }"
             " QLabel[step=\"todo\"] { border: 1px solid {{ln2}}; border-radius: %5px; padding: 1px 9px; color: {{tx3}}; }"
             " QLabel[step=\"on\"] { border: 1px solid {{ac}}; border-radius: %5px; padding: 1px 9px; color: {{act}};"
             "   background: {{acb}}; }"
             " QLabel[step=\"done\"] { border: 1px solid {{ln2}}; border-radius: %5px; padding: 1px 9px; color: {{okt}}; }"
             // 상자: 이름 · 상태 묶음(ln) · 주의(wl) · 알림(bb/bl) · 정상(okb/ok)
             " QFrame[box=\"plain\"] { border: 1px solid {{ln}}; border-radius: %2px; background: transparent; }"
             " QFrame[box=\"warn\"] { border: 1px solid {{wl}}; border-radius: %2px; background: transparent; }"
             " QFrame[box=\"bad\"] { border: 1px solid {{bl}}; border-radius: %2px; background: {{bb}}; }"
             " QFrame[box=\"ok\"] { border: 1px solid {{ok}}; border-radius: %2px; background: {{okb}}; }"
             " QFrame[box=\"dashed\"] { border: 1px dashed {{ln3}}; border-radius: %6px; background: transparent; }"
             " QFrame[box] QLabel { background: transparent; border: none; }"
             " QFrame[sep=\"top\"] { border: none; border-top: 1px solid {{ln}}; background: transparent; }"
             " QFrame[chipbox=\"true\"] { border: 1px solid {{ln2}}; border-radius: %5px; background: transparent; }")
      .arg(m::kRadiusMd + 1)
      .arg(m::kRadiusMd)
      .arg(m::kSpaceXs + 1)
      .arg(m::kButtonPadX)
      .arg(m::kBadge / 2)
      .arg(m::kRadiusLg);
}

// ---------------------------------------------------------------- 사용률 막대

UsageBar::UsageBar(QWidget* parent) : QWidget(parent) {
  setFixedHeight(m::kSpaceMd + m::kSpace2xs);  // 10
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, qOverload<>(&QWidget::update));
}

void UsageBar::setValue(double pct, int limit_pct) {
  pct_ = std::clamp(pct, 0.0, 100.0);
  limit_ = std::clamp(limit_pct, 0, 100);
  setProperty("pct", pct_);
  update();
}

QSize UsageBar::sizeHint() const { return {220, height()}; }

void UsageBar::paintEvent(QPaintEvent*) {
  auto& tm = ui::ThemeManager::instance();
  QPainter p(this);
  p.setRenderHint(QPainter::Antialiasing);
  const QRectF r = rect();
  const qreal radius = r.height() / 2;
  QPainterPath clip;
  clip.addRoundedRect(r, radius, radius);
  p.setClipPath(clip);
  p.fillRect(r, tm.color(u"rs"));
  const QColor fill = pct_ >= limit_ ? tm.color(u"rec") : pct_ > 85 ? tm.color(u"ev") : tm.color(u"ac");
  p.fillRect(QRectF(0, 0, r.width() * pct_ / 100.0, r.height()), fill);
  // 쓰기 상한 — 2px 세로선
  const qreal x = r.width() * limit_ / 100.0;
  p.fillRect(QRectF(x, 0, m::kSpace2xs, r.height()), tm.color(u"tx"));
}

// ---------------------------------------------------------------- 대화 상자

PanelDialog::PanelDialog(const QString& title, const QString& object_name, int width, QWidget* parent) : QDialog(parent) {
  setObjectName(object_name);
  setWindowTitle(title);
  setAttribute(Qt::WA_DeleteOnClose);
  setProperty("panel", true);
  setFixedWidth(width);
  ui::kit::setThemedStyle(this, camera_settings::settingsStyle() + storageClusterStyle());
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(m::kDialogPad, m::kDialogPad - m::kSpace2xs, m::kDialogPad, m::kDialogPad);
  col->setSpacing(m::kSpaceLg);
  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  title_ = new QLabel(title, this);
  title_->setObjectName(object_name + QStringLiteral("-title"));
  title_->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  head->addWidget(title_, 1);
  close_ = ui::kit::iconButton(QStringLiteral("x"), QStringLiteral("닫기"), this);
  close_->setObjectName(object_name + QStringLiteral("-close"));
  connect(close_, &QToolButton::clicked, this, &QDialog::reject);
  head->addWidget(close_);
  col->addLayout(head);
  body_ = new QVBoxLayout;
  body_->setSpacing(m::kSpaceLg);
  col->addLayout(body_);
}

void PanelDialog::showEvent(QShowEvent* event) {
  QDialog::showEvent(event);
  for (QLineEdit* e : findChildren<QLineEdit*>()) {
    if (e->isVisibleTo(this) && e->isEnabled() && !e->isReadOnly()) {
      e->setFocus(Qt::OtherFocusReason);
      return;
    }
  }
}

// ---------------------------------------------------------------- 분할 버튼

QFrame* segFrame(const QString& object_name, QWidget* parent) {
  auto* f = new QFrame(parent);
  f->setObjectName(object_name);
  f->setProperty("seg", true);
  f->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(f);
  row->setContentsMargins(m::kSpace2xs, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  row->setSpacing(m::kSpace2xs);
  return f;
}

QToolButton* segItem(QFrame* seg, const QString& text, const QString& object_name) {
  auto* b = new QToolButton(seg);
  b->setObjectName(object_name);
  b->setText(text);
  b->setCheckable(true);
  b->setAutoExclusive(true);
  b->setFont(ui::uiFont(m::kTextSm));
  b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  seg->layout()->addWidget(b);
  return b;
}

}  // namespace nvr::client::screens::storage_cluster
