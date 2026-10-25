#include "screens/shortcuts/palette_preview.h"

#include <algorithm>

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::shortcuts {

namespace m = ui::metrics;

namespace {

constexpr int kFrameMaxWidth = 500;
constexpr int kBackdropMinHeight = 380;
constexpr int kBackdropPadV = 28, kBackdropPadH = 18;
constexpr int kInputText = m::kTextMd;  // 팔레트 입력 15
constexpr int kCloseSize = 26;
constexpr int kPlaceholderRows = 3;
constexpr int kPlaceholderBar = 14;

// 영상 바탕(테마 무관 vbg) 위에 흐린 3×2 타일 — 팔레트가 라이브 위에 뜬 모습
class Backdrop : public QWidget {
 public:
  using QWidget::QWidget;

 protected:
  void paintEvent(QPaintEvent*) override {
    // 와이어프레임: 바탕(영상 바깥, vbg 보다 어둡다) 위에 2px 간격 3×2 타일을 35% 로 — 타일마다 밝기가 조금씩 다르다
    QPainter p(this);
    const QColor vbg = ui::videoColor(u"vbg");
    p.fillRect(rect(), vbg.darker(280));
    constexpr int cols = 3, rows = 2, gap = 2;
    constexpr int lift[rows][cols] = {{115, 142, 112}, {122, 130, 118}};  // 와이어프레임 타일 6개의 밝기 차
    constexpr double kTileOpacity = 0.35;
    const double w = (width() - gap * (cols + 1)) / double(cols), h = (height() - gap * (rows + 1)) / double(rows);
    p.setOpacity(kTileOpacity);
    for (int r = 0; r < rows; ++r)
      for (int c = 0; c < cols; ++c) p.fillRect(QRectF(gap + c * (w + gap), gap + r * (h + gap), w, h), vbg.lighter(lift[r][c]));
  }
};

// 바로 트리에서 떼어 낸다 — deleteLater 만 하면 지워지기 전까지 같은 objectName 으로 찾힌다
void dropWidget(QWidget* w) {
  w->hide();
  w->setParent(nullptr);
  w->deleteLater();
}

QLabel* label(const QString& text, const QString& name, int px, QFont::Weight weight, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setObjectName(name);
  l->setFont(ui::uiFont(px, weight));
  return l;
}

}  // namespace

QFont keyFont(int px) {
  QFont f = ui::uiFont(px);
  f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas"), QStringLiteral("Pretendard")});
  return f;
}

PalettePreview::PalettePreview(QWidget* parent) : QWidget(parent) {
  setObjectName(QStringLiteral("S15-01"));
  ui::kit::setThemedStyle(
      this, QStringLiteral(
                "#S15-01-head { border-bottom: 1px solid {{ln}}; }"
                " #S15-01-frame { background: {{pn}}; border: 1px solid {{ln3}}; border-radius: %1px; }"
                " #S15-01-search { border-bottom: 1px solid {{ln}}; }"
                " #S15-01-input, #S15-01-input:focus { background: transparent; border: none; padding: 0; color: {{tx}}; }"
                " QLabel[group=\"true\"] { color: {{tx4}}; }"
                " QFrame[paletteRow=\"true\"] { border-radius: %2px; background: transparent; }"
                " QFrame[paletteRow=\"true\"][sel=\"true\"] { background: {{acb}}; }"
                " QFrame[paletteRow=\"true\"] QLabel { color: {{tx}}; background: transparent; }"
                " QFrame[paletteRow=\"true\"][sel=\"true\"] QLabel { color: {{act}}; }"
                " QFrame[paletteRow=\"true\"][off=\"true\"] QLabel { color: {{txd}}; }"
                " QFrame[paletteRow=\"true\"] QLabel[meta=\"true\"] { color: {{tx3}}; }"
                " QFrame[paletteRow=\"true\"] QLabel[kbd=\"true\"] { color: {{tx2}}; background: {{bg}}; border: 1px solid {{ln3}};"
                "   border-radius: %3px; padding: 1px 6px; }"
                " QLabel[muted=\"true\"] { color: {{tx3}}; }"
                " #S15-01-examples { border-bottom: 1px solid {{ln}}; }"
                " QPushButton[small=\"true\"] { min-height: %4px; max-height: %4px; padding: 0 8px; }"
                " QPushButton[small=\"true\"][on=\"true\"] { background: {{acb}}; border-color: {{ac}}; color: {{act}}; font-weight: 600; }"
                " QLabel[sourceState=\"error\"] { color: {{rect}}; }"
                " QFrame[placeholder=\"true\"] { background: {{rs}}; border: none; border-radius: %3px; }")
                .arg(m::kRadiusXl)
                .arg(m::kRadiusMd)
                .arg(m::kRadiusSm)
                .arg(m::kControlSmall - 2));

  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  // 머리
  auto* head = new QWidget(this);
  head->setObjectName(QStringLiteral("S15-01-head"));
  head->setAttribute(Qt::WA_StyledBackground);
  auto* hrow = new QHBoxLayout(head);
  hrow->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  hrow->setSpacing(m::kSpaceMd);
  hrow->addWidget(label(QStringLiteral("명령 팔레트"), QStringLiteral("S15-01-title"), m::kTextBody, QFont::DemiBold, head));
  hrow->addStretch(1);
  hrow->addWidget(new ui::HelpButton(
      QStringLiteral("S15-01 명령 팔레트"),
      QStringLiteral("어느 화면에서든 Ctrl+K 로 열어, 동작 · 카메라 · 그룹 · 지역 · 탭 · 북마크 · 시각을 한 검색으로 찾습니다."),
      QStringLiteral("결과 옆에 그 동작의 단축키를 보여 주어 단축키를 몰라도 모든 기능에 닿고, 쓰다 보면 키를 익힙니다. 시각 표현 "
                     "인식: 어제 14:30 · -15m · 10/21 02:41. 권한이 없는 카메라는 서버가 걸러 결과에 나오지 않습니다. 위 · 아래 "
                     "화살표로 고르고 Enter 로 실행, Esc 로 닫습니다."),
      head));
  col->addWidget(head);

  // 영상 바탕 + 팔레트 틀
  auto* backdrop = new Backdrop(this);
  backdrop->setObjectName(QStringLiteral("S15-01-backdrop"));
  backdrop->setMinimumHeight(kBackdropMinHeight);
  auto* bbox = new QVBoxLayout(backdrop);
  bbox->setContentsMargins(kBackdropPadH, kBackdropPadV, kBackdropPadH, kBackdropPadV);
  auto* frame = new QFrame(backdrop);
  frame->setObjectName(QStringLiteral("S15-01-frame"));
  frame->setAccessibleName(QStringLiteral("명령 팔레트"));
  frame->setMaximumWidth(kFrameMaxWidth);
  // 가운데 · 최대 500 — 양쪽 늘림이 남는 폭을 나눠 갖고 틀은 최대 폭까지 넓어진다
  auto* center = new QHBoxLayout;
  center->setContentsMargins(0, 0, 0, 0);
  center->addStretch(1);
  center->addWidget(frame, 1000);
  center->addStretch(1);
  bbox->addLayout(center);
  bbox->addStretch(1);
  frame->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
  auto* fcol = new QVBoxLayout(frame);
  fcol->setContentsMargins(0, 0, 0, 0);
  fcol->setSpacing(0);

  auto* search = new QWidget(frame);
  search->setObjectName(QStringLiteral("S15-01-search"));
  search->setAttribute(Qt::WA_StyledBackground);
  auto* srow = new QHBoxLayout(search);
  srow->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  srow->setSpacing(m::kSpaceMd + 2);
  auto* glass = new QLabel(search);
  glass->setObjectName(QStringLiteral("S15-01-glass"));
  auto paintGlass = [glass] {
    glass->setPixmap(ui::iconPixmap(QStringLiteral("magnifying-glass"), m::kIcon, ui::ThemeManager::instance().color(u"tx3"),
                                    glass->devicePixelRatioF()));
  };
  paintGlass();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, glass, paintGlass);
  srow->addWidget(glass);
  input_ = new QLineEdit(search);
  input_->setObjectName(QStringLiteral("S15-01-input"));
  input_->setAccessibleName(QStringLiteral("명령 검색"));
  input_->setFont(ui::uiFont(kInputText));
  input_->installEventFilter(this);
  srow->addWidget(input_, 1);
  close_ = new QToolButton(search);
  close_->setObjectName(QStringLiteral("S15-01-close"));
  close_->setText(QStringLiteral("✕"));
  close_->setAccessibleName(QStringLiteral("닫기"));
  close_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("닫기"), QKeySequence(Qt::Key_Escape)));
  close_->setFixedSize(kCloseSize, kCloseSize);
  connect(close_, &QToolButton::clicked, this, [this] { setQuery({}); });
  srow->addWidget(close_);
  fcol->addWidget(search);

  results_ = new QWidget(frame);
  results_->setObjectName(QStringLiteral("S15-01-results"));
  results_box_ = new QVBoxLayout(results_);
  results_box_->setContentsMargins(m::kSpaceSm, m::kSpaceSm, m::kSpaceSm, m::kSpaceSm);
  results_box_->setSpacing(0);
  fcol->addWidget(results_);

  empty_ = new QWidget(frame);
  empty_->setObjectName(QStringLiteral("S15-01-empty"));
  empty_->setProperty("screenState", QStringLiteral("empty"));
  auto* ecol = new QVBoxLayout(empty_);
  ecol->setContentsMargins(m::kSpaceXl, 26, m::kSpaceXl, 26);
  ecol->setSpacing(m::kSpaceXs);
  auto* none = label(QStringLiteral("결과 없음"), QStringLiteral("S15-01-empty-title"), m::kTextBody, QFont::Normal, empty_);
  none->setAlignment(Qt::AlignCenter);
  ecol->addWidget(none);
  auto* hint = label(QStringLiteral("이름 · IP · 시각으로 찾아 보세요"), QStringLiteral("S15-01-empty-hint"), m::kTextSm,
                     QFont::Normal, empty_);
  hint->setProperty("muted", true);
  hint->setAlignment(Qt::AlignCenter);
  ecol->addWidget(hint);
  fcol->addWidget(empty_);

  // 불러오는 중 — 결과 자리에 회색 자리표시 막대(rs) 3줄(공통 규칙 · 디자인 시스템 표 "행 자리표시")
  loading_ = new QWidget(frame);
  loading_->setObjectName(QStringLiteral("S15-01-loading"));
  loading_->setProperty("screenState", QStringLiteral("loading"));
  loading_->setAccessibleName(QStringLiteral("카메라 불러오는 중"));
  auto* lcol = new QVBoxLayout(loading_);
  lcol->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd + 2, m::kSpaceMd + 2, m::kSpaceMd + 2);
  lcol->setSpacing(m::kSpaceMd + 2);
  for (int i = 0; i < kPlaceholderRows; ++i) {
    auto* bar = new QFrame(loading_);
    bar->setObjectName(QStringLiteral("S15-01-loading-%1").arg(i));
    bar->setProperty("placeholder", true);
    bar->setFixedHeight(kPlaceholderBar);
    bar->setMaximumWidth(i == kPlaceholderRows - 1 ? kFrameMaxWidth / 2 : QWIDGETSIZE_MAX);
    lcol->addWidget(bar);
  }
  loading_->hide();
  fcol->addWidget(loading_);
  col->addWidget(backdrop);

  // 예시 줄
  examples_row_ = new QWidget(this);
  examples_row_->setObjectName(QStringLiteral("S15-01-examples"));
  examples_row_->setAttribute(Qt::WA_StyledBackground);
  auto* xrow = new QHBoxLayout(examples_row_);
  xrow->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  xrow->setSpacing(m::kSpaceSm);
  auto* ex = label(QStringLiteral("예시"), QStringLiteral("S15-01-examples-title"), m::kTextSm, QFont::Normal, examples_row_);
  ex->setProperty("muted", true);
  xrow->addWidget(ex);
  xrow->addStretch(1);
  source_ = label({}, QStringLiteral("S15-01-source"), m::kTextSm, QFont::Normal, examples_row_);
  source_->setProperty("muted", true);
  source_->setProperty("sourceState", QString());
  source_->hide();
  xrow->addWidget(source_);
  retry_ = ui::kit::ghostButton(QStringLiteral("다시 시도"), examples_row_);
  retry_->setObjectName(QStringLiteral("S15-01-retry"));
  retry_->setProperty("small", true);
  retry_->hide();
  connect(retry_, &QPushButton::clicked, this, &PalettePreview::retryRequested);
  xrow->addWidget(retry_);
  col->addWidget(examples_row_);

  connect(input_, &QLineEdit::textChanged, this, [this] {
    example_ = int(examples_.indexOf(input_->text()));
    for (int i = 0; i < example_buttons_.size(); ++i) {
      example_buttons_[i]->setProperty("on", i == example_);
      ui::kit::repolish(example_buttons_[i]);
    }
    rebuild();
  });
  rebuild();
}

void PalettePreview::setSources(const PaletteSources& src) {
  src_ = src;
  rebuild();
}

void PalettePreview::setExamples(const QStringList& examples) {
  examples_ = examples;
  for (QPushButton* b : std::as_const(example_buttons_)) dropWidget(b);
  example_buttons_.clear();
  auto* row = static_cast<QHBoxLayout*>(examples_row_->layout());
  for (int i = 0; i < examples_.size(); ++i) {
    auto* b = ui::kit::secondaryButton(examples_[i], examples_row_);
    b->setObjectName(QStringLiteral("S15-01-example-%1").arg(i));
    b->setProperty("small", true);
    b->setFont(ui::uiFont(m::kTextSm));
    connect(b, &QPushButton::clicked, this, [this, i] { pickExample(i); });
    row->insertWidget(1 + i, b);
    example_buttons_ << b;
  }
  example_ = int(examples_.indexOf(input_->text()));
  for (int i = 0; i < example_buttons_.size(); ++i) example_buttons_[i]->setProperty("on", i == example_);
}

void PalettePreview::pickExample(int index) {
  if (index < 0 || index >= examples_.size()) return;
  setQuery(examples_[index]);
}

void PalettePreview::setQuery(const QString& q) {
  if (input_->text() == q) return rebuild();
  input_->setText(q);
}

QString PalettePreview::query() const { return input_->text(); }

int PalettePreview::entryCount() const {
  int n = 0;
  for (const PaletteGroup& g : groups_) n += int(g.entries.size());
  return n;
}

const PaletteEntry* PalettePreview::entryAt(int index) const {
  for (const PaletteGroup& g : groups_) {
    if (index < g.entries.size()) return &g.entries[index];
    index -= int(g.entries.size());
  }
  return nullptr;
}

void PalettePreview::select(int index) {
  const int n = entryCount();
  selected_ = n == 0 ? -1 : std::clamp(index, 0, n - 1);
  restyleRows();
}

void PalettePreview::activate() {
  if (const PaletteEntry* e = entryAt(selected_)) emit activated(*e);
}

void PalettePreview::setSourceState(const QString& state, const QString& text) {
  source_state_ = state;
  source_->setProperty("sourceState", state);
  source_->setText(text);
  source_->setVisible(!text.isEmpty());
  retry_->setVisible(state == QLatin1String("error"));
  ui::kit::repolish(source_);
  showResultArea();
}

void PalettePreview::showResultArea() {
  const bool loading = source_state_ == QLatin1String("loading");
  loading_->setVisible(loading);
  results_->setVisible(!loading && !groups_.isEmpty());
  empty_->setVisible(!loading && groups_.isEmpty());
}

void PalettePreview::rebuild() {
  groups_ = paletteGroups(input_->text(), src_);
  rows_.clear();
  keys_.clear();
  while (QLayoutItem* item = results_box_->takeAt(0)) {
    if (QWidget* w = item->widget()) {
      dropWidget(w);
    }
    delete item;
  }
  int index = 0;
  for (int gi = 0; gi < groups_.size(); ++gi) {
    const PaletteGroup& g = groups_[gi];
    auto* title = label(g.title, QStringLiteral("S15-01-group-%1").arg(gi), m::kTextXs, QFont::Normal, results_);
    title->setProperty("group", true);
    title->setContentsMargins(m::kSpaceMd + 2, m::kSpaceSm, m::kSpaceMd + 2, m::kSpaceXs);
    results_box_->addWidget(title);
    for (const PaletteEntry& e : g.entries) {
      auto* row = new QFrame(results_);
      row->setObjectName(QStringLiteral("S15-01-row-%1").arg(index));
      row->setProperty("paletteRow", true);
      row->setProperty("off", !e.enabled);
      row->setAttribute(Qt::WA_StyledBackground);
      row->installEventFilter(this);
      if (!e.enabled) row->setToolTip(QStringLiteral("지금 화면에서는 쓸 수 없음 · %1 범위").arg(e.meta));
      auto* r = new QHBoxLayout(row);
      r->setContentsMargins(m::kSpaceMd + 2, m::kSpaceMd, m::kSpaceMd + 2, m::kSpaceMd);
      r->setSpacing(m::kSpaceMd + 2);
      auto* text = label(e.label, QStringLiteral("S15-01-row-%1-label").arg(index), m::kTextBody, QFont::Normal, row);
      text->setMinimumWidth(0);
      text->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
      r->addWidget(text, 1);
      auto* meta = label(e.meta, QStringLiteral("S15-01-row-%1-meta").arg(index), m::kTextSm, QFont::Normal, row);
      meta->setProperty("meta", true);
      r->addWidget(meta);
      auto* key = new QLabel(row);
      key->setObjectName(QStringLiteral("S15-01-row-%1-key").arg(index));
      key->setProperty("kbd", true);
      key->setFont(keyFont(m::kTextXs));
      r->addWidget(key);
      results_box_->addWidget(row);
      rows_ << row;
      keys_ << key;
      ++index;
    }
  }
  showResultArea();
  selected_ = groups_.isEmpty() ? -1 : 0;
  restyleRows();
}

void PalettePreview::restyleRows() {
  for (int i = 0; i < rows_.size(); ++i) {
    const PaletteEntry* e = entryAt(i);
    const bool sel = i == selected_;
    rows_[i]->setProperty("sel", sel);
    // 고른 항목에 키가 없으면 Enter 를 보인다
    const QString key = e && !e->key.isEmpty() ? keyLabel(e->key) : sel ? QStringLiteral("Enter") : QString();
    keys_[i]->setText(key);
    keys_[i]->setVisible(!key.isEmpty());
    ui::kit::repolish(rows_[i]);
    for (QLabel* l : rows_[i]->findChildren<QLabel*>()) ui::kit::repolish(l);
  }
}

bool PalettePreview::eventFilter(QObject* watched, QEvent* event) {
  if (watched == input_ && event->type() == QEvent::KeyPress) {
    switch (static_cast<QKeyEvent*>(event)->key()) {
      case Qt::Key_Down: select(selected_ + 1); return true;
      case Qt::Key_Up: select(selected_ - 1); return true;
      case Qt::Key_Return:
      case Qt::Key_Enter: activate(); return true;
      case Qt::Key_Escape: setQuery({}); return true;
      default: break;
    }
  }
  if (event->type() == QEvent::MouseButtonPress && rows_.contains(static_cast<QWidget*>(watched))) return true;
  if (event->type() == QEvent::MouseButtonRelease)
    if (const qsizetype i = rows_.indexOf(static_cast<QWidget*>(watched)); i >= 0) {
      select(int(i));
      activate();
      return true;
    }
  return QWidget::eventFilter(watched, event);
}

}  // namespace nvr::client::screens::shortcuts
