#include "actions/command_palette.h"

#include <algorithm>
#include <utility>
#include <vector>

#include <QAction>
#include <QEvent>
#include <QFrame>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QScreen>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "actions/action_registry.h"
#include "ui/metrics.h"

namespace nvr::client::actions {
namespace {

// 점수 단계. 단계 안의 가감(위치 · 간격 ≤ 99, boost ≤ 90)이 단계를 넘지 않게 간격을 1000 으로 둔다.
constexpr int kSubstring = 3000, kWordStart = 2000, kFuzzy = 1000, kSubtitle = 500;
constexpr int kLimit = 50;
constexpr int kRecentMax = 9;  // boost 90, 80, … 10

// 빈 입력일 때 최근 항목 뒤에 보이는 자주 쓰는 동작
constexpr const char* kFrequent[] = {"workspace.live", "workspace.playback", "workspace.events",
                                     "workspace.settings", "tree.search",       "app.fullscreen",
                                     "help.shortcuts",     "theme.toggle",      "app.lock"};

// 한글 음절이면 그 초성(호환 자모 ㄱ…ㅎ), 아니면 빈 QChar
QChar choseong(QChar c) {
  static constexpr char16_t kCho[19] = {0x3131, 0x3132, 0x3134, 0x3137, 0x3138, 0x3139, 0x3141,
                                        0x3142, 0x3143, 0x3145, 0x3146, 0x3147, 0x3148, 0x3149,
                                        0x314A, 0x314B, 0x314C, 0x314D, 0x314E};
  const char16_t u = c.unicode();
  if (u < 0xAC00 || u > 0xD7A3) return {};
  return QChar(kCho[(u - 0xAC00) / 588]);  // 588 = 중성 21 × 종성 28
}

// 검색어 글자 q 가 제목 글자 t 에 맞나 — 같은 글자이거나, q 가 자음 자모이고 t 의 초성일 때
bool same(QChar q, QChar t) { return q == t || (q.unicode() >= 0x3131 && q.unicode() <= 0x314E && choseong(t) == q); }

qsizetype findIn(const QString& t, const QString& q) {
  for (qsizetype i = 0; i + q.size() <= t.size(); ++i) {
    qsizetype k = 0;
    while (k < q.size() && same(q[k], t[i + k])) ++k;
    if (k == q.size()) return i;
  }
  return -1;
}

// q[qi..] 를 starts[wi..] 의 단어 머리들에 앞에서부터 나눠 맞출 수 있나(단어는 건너뛸 수 있다)
bool matchWordStarts(const QString& t, const QList<qsizetype>& starts, const QString& q, qsizetype qi, qsizetype wi) {
  if (qi == q.size()) return true;
  for (qsizetype w = wi; w < starts.size(); ++w)
    for (qsizetype k = 0; qi + k < q.size() && starts[w] + k < t.size() && same(q[qi + k], t[starts[w] + k]); ++k)
      if (matchWordStarts(t, starts, q, qi + k + 1, w + 1)) return true;
  return false;
}

// 순서 유지 부분열이면 맞은 글자 사이 간격의 합, 아니면 -1
int fuzzyGaps(const QString& t, const QString& q) {
  int gaps = 0;
  qsizetype ti = 0, last = -1;
  for (const QChar c : q) {
    while (ti < t.size() && !same(c, t[ti])) ++ti;
    if (ti == t.size()) return -1;
    if (last >= 0) gaps += int(ti - last - 1);
    last = ti++;
  }
  return gaps;
}

// q = 정리 · 대소문자 접은 검색어, compact = q 에서 공백을 뺀 것. 맞지 않으면 0.
int score(const PaletteItem& item, const QString& q, const QString& compact) {
  const QString t = item.title.toCaseFolded();
  if (const qsizetype p = findIn(t, q); p >= 0) return kSubstring - int(std::min<qsizetype>(p, 99));
  QList<qsizetype> starts;
  for (qsizetype i = 0; i < t.size(); ++i)
    if (t[i].isLetterOrNumber() && (i == 0 || !t[i - 1].isLetterOrNumber())) starts << i;
  if (matchWordStarts(t, starts, compact, 0, 0)) return kWordStart;
  if (const int gaps = fuzzyGaps(t, compact); gaps >= 0) return kFuzzy - std::min(gaps, 99);
  if (findIn(item.subtitle.toCaseFolded(), q) >= 0) return kSubtitle;
  return 0;
}

QString itemKey(const PaletteItem& item) { return QString::number(int(item.kind)) + u':' + item.id; }

QString kindLabel(PaletteItem::Kind kind) {
  switch (kind) {
    case PaletteItem::Kind::Action: return QStringLiteral("동작");
    case PaletteItem::Kind::Camera: return QStringLiteral("카메라");
    case PaletteItem::Kind::Tab: return QStringLiteral("탭");
    case PaletteItem::Kind::Screen: return QStringLiteral("화면");
  }
  return {};
}

namespace m = ui::metrics;

}  // namespace

QList<PaletteItem> search(const QString& query, const QList<PaletteItem>& items, int limit) {
  const QString q = query.simplified().toCaseFolded();
  const QString compact = QString(q).remove(u' ');
  std::vector<std::pair<int, qsizetype>> scored;  // (점수 + boost, 원래 위치)
  for (qsizetype i = 0; i < items.size(); ++i) {
    const int s = q.isEmpty() ? 1 : score(items[i], q, compact);
    if (s > 0) scored.emplace_back(s + items[i].boost, i);
  }
  std::stable_sort(scored.begin(), scored.end(), [&items](const auto& a, const auto& b) {
    if (items[a.second].enabled != items[b.second].enabled) return items[a.second].enabled;
    return a.first > b.first;
  });
  QList<PaletteItem> out;
  for (const auto& [s, i] : scored) {
    if (out.size() >= limit) break;
    out << items[i];
  }
  return out;
}

CommandPalette::CommandPalette(ActionRegistry* registry, QWidget* parent)
    : QWidget(parent, Qt::Popup), registry_(registry) {
  setObjectName(QStringLiteral("commandPalette"));
  auto* outer = new QVBoxLayout(this);
  outer->setContentsMargins(0, 0, 0, 0);
  // 색은 앱 QPalette · QSS 를 그대로 따른다(테두리는 StyledPanel)
  auto* frame = new QFrame(this);
  frame->setObjectName(QStringLiteral("paletteFrame"));
  frame->setFrameShape(QFrame::StyledPanel);
  outer->addWidget(frame);
  auto* box = new QVBoxLayout(frame);
  box->setContentsMargins(m::kSpaceMd, m::kSpaceMd, m::kSpaceMd, m::kSpaceMd);
  box->setSpacing(m::kSpaceSm);

  input_ = new QLineEdit(frame);
  input_->setObjectName(QStringLiteral("paletteInput"));
  input_->setPlaceholderText(QStringLiteral("동작 · 카메라 · 화면 · 탭 검색"));
  input_->installEventFilter(this);
  box->addWidget(input_);

  // 열: 종류 · 제목 · 부제 · 키 힌트
  list_ = new QTreeWidget(frame);
  list_->setObjectName(QStringLiteral("paletteList"));
  list_->setColumnCount(4);
  list_->setHeaderHidden(true);
  list_->setRootIsDecorated(false);
  list_->setUniformRowHeights(true);
  list_->setFocusPolicy(Qt::NoFocus);  // 입력 줄이 계속 키를 받는다
  list_->header()->setStretchLastSection(false);
  list_->header()->setSectionResizeMode(QHeaderView::ResizeToContents);
  list_->header()->setSectionResizeMode(1, QHeaderView::Stretch);
  box->addWidget(list_);

  empty_ = new QLabel(QStringLiteral("결과 없음 — 이름 · IP · 시각으로 찾아 보세요\n예: 정문 · 192.168.0.21 · 전체 화면 · ㅈㅁ(초성)"),
                      frame);
  empty_->setObjectName(QStringLiteral("paletteEmpty"));
  empty_->setAlignment(Qt::AlignCenter);
  empty_->setForegroundRole(QPalette::PlaceholderText);
  empty_->hide();
  box->addWidget(empty_, 1);
  hint_ = new QLabel(frame);
  hint_->setObjectName(QStringLiteral("paletteHint"));
  hint_->setWordWrap(true);
  hint_->setForegroundRole(QPalette::PlaceholderText);
  hint_->hide();
  box->addWidget(hint_);

  connect(input_, &QLineEdit::textChanged, this, &CommandPalette::refresh);
  connect(list_, &QTreeWidget::itemClicked, this,
          [this](QTreeWidgetItem* item) { activate(list_->indexOfTopLevelItem(item)); });
  if (registry_)
    if (QAction* a = registry_->action(QStringLiteral("app.palette")))
      connect(a, &QAction::triggered, this, &CommandPalette::popup);
}

void CommandPalette::setCameraSource(std::function<QList<PaletteItem>()> source) { cameras_ = std::move(source); }

void CommandPalette::setTabSource(std::function<QList<PaletteItem>()> source) { tabs_ = std::move(source); }

void CommandPalette::setScreenSource(std::function<QList<PaletteItem>()> source) { screens_ = std::move(source); }

void CommandPalette::popupWithQuery(const QString& query) {
  popup();
  input_->setText(query);
}

void CommandPalette::popup() {
  items_.clear();
  if (registry_) {
    for (const ActionDef& d : registry_->all()) {
      if (d.id == QLatin1StringView("app.palette")) continue;
      PaletteItem item{PaletteItem::Kind::Action, d.id, d.name, scopeName(d.scope),
                       registry_->key(d.id).toString(QKeySequence::NativeText)};
      item.enabled = registry_->action(d.id)->isEnabled();
      if (!item.enabled)
        item.disabled_reason = QStringLiteral("지금 화면에서는 쓸 수 없음 — %1 범위 동작").arg(scopeName(d.scope));
      items_ << item;
    }
  }
  if (cameras_) items_ << cameras_();
  if (screens_) items_ << screens_();
  if (tabs_) items_ << tabs_();

  const QWidget* host = parentWidget() ? parentWidget()->window() : nullptr;
  const QRect area = host ? QRect(host->mapToGlobal(QPoint(0, 0)), host->size()) : screen()->availableGeometry();
  const int w = std::clamp(area.width() / 2, 420, 640);
  setGeometry(area.x() + (area.width() - w) / 2, area.y() + area.height() / 8, w, 360);

  input_->clear();
  refresh();
  show();
  raise();
  activateWindow();
  input_->setFocus();
}

void CommandPalette::refresh() {
  QList<PaletteItem> pool = items_;
  for (PaletteItem& item : pool)
    if (const qsizetype r = recent_.indexOf(itemKey(item)); r >= 0) item.boost = int(90 - 10 * r);

  if (input_->text().trimmed().isEmpty()) {
    shown_.clear();
    for (const QString& key : std::as_const(recent_))
      for (const PaletteItem& item : std::as_const(pool))
        if (itemKey(item) == key) {
          shown_ << item;
          break;
        }
    for (const char* id : kFrequent)
      for (const PaletteItem& item : std::as_const(pool))
        if (item.kind == PaletteItem::Kind::Action && item.id == QLatin1StringView(id) &&
            !recent_.contains(itemKey(item)))
          shown_ << item;
  } else {
    shown_ = search(input_->text(), pool, kLimit);
  }

  list_->clear();
  hint_->hide();
  // 검색어가 있는데 맞는 것이 없을 때만 안내 — 빈 입력에서 후보가 없으면(로그인 전) 목록만 빈다
  const bool none = shown_.isEmpty() && !input_->text().trimmed().isEmpty();
  list_->setVisible(!none);
  empty_->setVisible(none);
  // 제목만 본문 색, 나머지는 흐린 색. 비활성 동작은 모두 비활성 색.
  const QColor text = palette().color(QPalette::Text);
  const QColor dim = palette().color(QPalette::PlaceholderText);
  const QColor disabled = palette().color(QPalette::Disabled, QPalette::Text);
  for (const PaletteItem& item : std::as_const(shown_)) {
    auto* row = new QTreeWidgetItem(list_, {kindLabel(item.kind), item.title, item.subtitle, item.key_hint});
    row->setTextAlignment(3, Qt::AlignRight | Qt::AlignVCenter);
    for (int c = 0; c < 4; ++c) {
      row->setForeground(c, !item.enabled ? disabled : c == 1 ? text : dim);
      if (!item.enabled) row->setToolTip(c, item.disabled_reason);
    }
  }
  if (list_->topLevelItemCount() > 0) list_->setCurrentItem(list_->topLevelItem(0));
}

void CommandPalette::activate(int row) {
  if (row < 0 || row >= shown_.size()) return;
  const PaletteItem item = shown_[row];
  if (!item.enabled) {
    // 실행하지 않고 닫지도 않는다 — 왜 안 되는지 보이고 다른 항목을 고를 수 있게 둔다
    hint_->setText(QStringLiteral("실행할 수 없음: %1 — %2")
                       .arg(item.title, item.disabled_reason.isEmpty() ? QStringLiteral("비활성") : item.disabled_reason));
    hint_->show();
    return;
  }
  recent_.removeAll(itemKey(item));
  recent_.prepend(itemKey(item));
  while (recent_.size() > kRecentMax) recent_.removeLast();
  // 동작이 대화 상자를 열 수 있으므로 먼저 닫는다.
  hide();
  switch (item.kind) {
    case PaletteItem::Kind::Action:
      if (QAction* a = registry_ ? registry_->action(item.id) : nullptr) a->trigger();
      break;
    case PaletteItem::Kind::Camera: emit cameraChosen(item.id); break;
    case PaletteItem::Kind::Tab: emit tabChosen(item.id); break;
    case PaletteItem::Kind::Screen: emit screenChosen(item.id); break;
  }
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event) {
  if (watched == input_ && event->type() == QEvent::KeyPress) {
    const int row = list_->indexOfTopLevelItem(list_->currentItem());
    const int n = list_->topLevelItemCount();
    switch (static_cast<QKeyEvent*>(event)->key()) {
      case Qt::Key_Down:
        if (n > 0) list_->setCurrentItem(list_->topLevelItem(std::min(row + 1, n - 1)));
        return true;
      case Qt::Key_Up:
        if (n > 0) list_->setCurrentItem(list_->topLevelItem(std::max(row - 1, 0)));
        return true;
      case Qt::Key_Return:
      case Qt::Key_Enter: activate(row); return true;
      case Qt::Key_Escape: hide(); return true;
      default: break;
    }
  }
  return QWidget::eventFilter(watched, event);
}

}  // namespace nvr::client::actions
