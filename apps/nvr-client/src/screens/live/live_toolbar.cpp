#include "screens/live/live_toolbar.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "layout/layout_model.h"
#include "screens/live/live_presets.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::live {

namespace m = ui::metrics;

namespace {

constexpr int kThumbW = 22, kThumbH = 14;

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

// 프리셋 썸네일 — 칸마다 글자색 55% 사각형(캔버스와 같은 모양)
QPixmap presetThumb(const GridPreset& p, const QColor& color, qreal dpr) {
  QPixmap pm(QSize(kThumbW, kThumbH) * dpr);
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter g(&pm);
  g.setRenderHint(QPainter::Antialiasing);
  QColor fill = color;
  fill.setAlphaF(0.55f);
  const layout::Grid grid = presetGrid(p.id);
  const double cw = (kThumbW + 1.0) / grid.cols, ch = (kThumbH + 1.0) / grid.rows;
  for (const layout::Cell& c : grid.cells)
    g.fillRect(QRectF(c.c * cw, c.r * ch, c.cs * cw - 1, c.rs * ch - 1), fill);
  return pm;
}

// 모니터 + 옆 창 모양(분리). 아이콘 모음에 아직 없는 모양이라 직접 그린다 — 24 격자 좌표.
QPixmap detachGlyph(const QColor& color, qreal dpr) {
  const int px = m::kIcon;
  QPixmap pm(QSize(px, px) * dpr);
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter g(&pm);
  g.setRenderHint(QPainter::Antialiasing);
  g.scale(px / 24.0, px / 24.0);
  g.setPen(QPen(color, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  g.drawRoundedRect(QRectF(2, 4, 14, 10), 1, 1);
  QPainterPath path;
  path.moveTo(9, 18);
  path.lineTo(15, 18);
  path.moveTo(12, 14);
  path.lineTo(12, 18);
  path.moveTo(18, 9);
  path.lineTo(22, 9);
  path.lineTo(22, 17);
  path.lineTo(16, 17);
  g.drawPath(path);
  return pm;
}

}  // namespace

LiveToolbar::LiveToolbar(layout::LayoutModel* model, QWidget* parent)
    : QWidget(parent), model_(model), rotation_(ui::kit::secondaryButton(QStringLiteral("순환"))),
      detach_(new QToolButton) {
  setObjectName(QStringLiteral("S1-toolbar"));
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  auto* bar = new ui::kit::Toolbar(this);
  outer->addWidget(bar);

  auto* group = new QWidget(bar);
  group->setObjectName(QStringLiteral("S1-03"));
  auto* gbox = new QHBoxLayout(group);
  gbox->setContentsMargins(0, 0, 0, 0);
  gbox->setSpacing(m::kSpaceSm);
  for (const GridPreset& p : gridPresets()) {
    auto* b = new QToolButton(group);
    b->setObjectName(QStringLiteral("S1-03-") + p.id);
    b->setProperty("preset", true);
    b->setCheckable(true);
    b->setAccessibleName(p.name);
    b->setToolTip(p.name);
    b->setIconSize(QSize(kThumbW, kThumbH));
    b->setFixedHeight(m::kControl);
    connect(b, &QToolButton::clicked, this, [this, id = p.id] {
      const QString tab = qs(model_->layout().active_tab);
      if (tab.isEmpty()) return sync();
      emit presetApplied(id, applyGridPreset(model_, tab, id));
      sync();  // 같은 모양을 다시 눌러도 checked 를 되돌린다
    });
    gbox->addWidget(b);
    presets_ << b;
  }
  bar->addWidget(group);

  QPushButton* edit = ui::kit::ghostButton(QStringLiteral("편집"), bar);
  edit->setObjectName(QStringLiteral("S1-04"));
  edit->setToolTip(QStringLiteral("그리드 편집 — 칸 병합 · 탭 순환 설정"));
  connect(edit, &QPushButton::clicked, this, &LiveToolbar::editRequested);
  bar->addWidget(edit);
  bar->addSeparator();

  rotation_->setParent(bar);
  rotation_->setObjectName(QStringLiteral("S1-05"));
  rotation_->setCheckable(true);
  rotation_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("탭 순환 켜기/끄기"), QKeySequence::fromString(QStringLiteral("Ctrl+R"))));
  connect(rotation_, &QPushButton::clicked, this, [this] {
    emit rotationToggleRequested();
    sync();
  });
  bar->addWidget(rotation_);

  detach_->setParent(bar);
  detach_->setObjectName(QStringLiteral("S1-06"));
  detach_->setAutoRaise(true);
  detach_->setFixedSize(m::kControl, m::kControl);
  detach_->setIconSize(QSize(m::kIcon, m::kIcon));
  detach_->setAccessibleName(QStringLiteral("다른 모니터로 분리"));
  detach_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("다른 모니터로 분리"), QKeySequence::fromString(QStringLiteral("Ctrl+Shift+Right"))));
  connect(detach_, &QToolButton::clicked, this, &LiveToolbar::detachRequested);
  bar->addWidget(detach_);
  bar->addWidget(new ui::HelpButton(
      QStringLiteral("분할 · 탭 순환"),
      QStringLiteral("분할 버튼으로 그리드를 바꾸고, 편집에서 칸을 합칩니다. 순환을 켜면 탭이 정해진 시간마다 넘어가고 "
                     "이벤트가 오면 멈춥니다."),
      QStringLiteral("분할을 바꾸면 카메라를 순서대로 다시 채우고, 칸이 모자라 빠진 카메라는 알립니다. 순환 Ctrl+R · 분리 "
                     "Ctrl+Shift+→. 처리 안 된 심각 알람이 있으면 순환을 다시 시작하지 않습니다. 탭 닫기는 바로 저장되고, "
                     "10초 동안 되돌리기(Ctrl+Z)가 뜹니다."),
      bar));
  bar->addStretch();

  // 검색 · 명령 상자 — 글자 입력은 명령 팔레트가 받는다(누르면 연다)
  auto* search = new QPushButton(bar);
  search->setObjectName(QStringLiteral("S1-07"));
  search->setAccessibleName(QStringLiteral("검색 · 명령"));
  search->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("검색 · 명령"), QKeySequence::fromString(QStringLiteral("Ctrl+K"))));
  search->setMinimumWidth(220);
  search->setFixedHeight(m::kControl);
  auto* sbox = new QHBoxLayout(search);
  sbox->setContentsMargins(m::kSpaceMd, 0, m::kSpaceMd, 0);
  sbox->setSpacing(m::kSpaceSm);
  auto* icon = new QLabel(search);
  icon->setObjectName(QStringLiteral("S1-07-icon"));
  auto* text = new QLabel(QStringLiteral("검색 · 명령"), search);
  text->setObjectName(QStringLiteral("S1-07-text"));
  auto* key = new QLabel(QStringLiteral("Ctrl+K"), search);
  key->setObjectName(QStringLiteral("S1-07-key"));
  key->setFont(ui::uiFont(m::kTextXs));
  for (QLabel* l : {icon, text, key}) l->setAttribute(Qt::WA_TransparentForMouseEvents);
  sbox->addWidget(icon);
  sbox->addWidget(text, 1);
  sbox->addWidget(key);
  connect(search, &QPushButton::clicked, this, &LiveToolbar::paletteRequested);
  bar->addWidget(search);

  ui::kit::setThemedStyle(
      this, QStringLiteral("QToolButton[preset=\"true\"] { border: 1px solid {{ln2}}; background: {{pn}}; border-radius: %1px;"
                           " padding: 0 7px; }"
                           " QToolButton[preset=\"true\"]:checked { background: {{acb}}; border-color: {{ac}}; }"
                           " QToolButton[preset=\"true\"]:hover:!checked { background: {{rs}}; }"
                           " #S1-07 { text-align: left; color: {{tx4}}; }"
                           " #S1-07-text, #S1-07-key { color: {{tx4}}; }"
                           " #S1-05:checked { background: {{acb}}; border-color: {{ac}}; color: {{act}}; font-weight: 600; }")
                .arg(m::kRadiusMd));
  repaintIcons();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &LiveToolbar::repaintIcons);
  connect(model_, &layout::LayoutModel::changed, this, &LiveToolbar::sync);
  sync();
}

QToolButton* LiveToolbar::presetButton(const QString& id) const {
  for (QToolButton* b : presets_)
    if (b->objectName() == QStringLiteral("S1-03-") + id) return b;
  return nullptr;
}

void LiveToolbar::repaintIcons() {
  const qreal dpr = devicePixelRatioF();
  for (int i = 0; i < presets_.size(); ++i) {
    QIcon icon;
    icon.addPixmap(presetThumb(gridPresets()[i], token("tx2"), dpr), QIcon::Normal, QIcon::Off);
    icon.addPixmap(presetThumb(gridPresets()[i], token("act"), dpr), QIcon::Normal, QIcon::On);
    presets_[i]->setIcon(icon);
  }
  detach_->setIcon(QIcon(detachGlyph(token("tx2"), dpr)));
  rotation_->setIcon(ui::themedIcon(QStringLiteral("arrows-clockwise")));
  if (auto* icon = findChild<QLabel*>(QStringLiteral("S1-07-icon")))
    icon->setPixmap(ui::iconPixmap(QStringLiteral("magnifying-glass"), m::kIcon - 2, token("tx4"), dpr));
}

void LiveToolbar::sync() {
  const layout::Tab* t = model_->tab(qs(model_->layout().active_tab));
  const QString current = t ? presetOf(t->grid) : QString();
  for (int i = 0; i < presets_.size(); ++i) {
    presets_[i]->setChecked(gridPresets()[i].id == current);
    presets_[i]->setEnabled(t != nullptr);
  }
  const bool on = model_->layout().rotation_enabled;
  rotation_->setChecked(on);
  rotation_->setText(on ? QStringLiteral("순환 중") : QStringLiteral("순환"));
}

}  // namespace nvr::client::screens::live
