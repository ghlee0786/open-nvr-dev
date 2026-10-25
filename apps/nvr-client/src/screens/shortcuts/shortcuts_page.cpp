#include "screens/shortcuts/shortcuts_page.h"

#include <climits>
#include <functional>
#include <utility>

#include <QButtonGroup>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "actions/command_palette.h"
#include "layout/layout_sync.h"
#include "ui/kit/buttons.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::shortcuts {

namespace m = ui::metrics;
using actions::ActionDef;
using actions::Scope;

namespace {

constexpr Scope kScopes[] = {Scope::Global, Scope::Grid, Scope::Live, Scope::Playback, Scope::Ptz, Scope::Alarm};

// 범위 칩 objectName 꼬리(S15-02-scope-<꼬리>)
QString scopeTag(Scope s) {
  switch (s) {
    case Scope::Global: return QStringLiteral("global");
    case Scope::Grid: return QStringLiteral("grid");
    case Scope::Live: return QStringLiteral("live");
    case Scope::Playback: return QStringLiteral("playback");
    case Scope::Ptz: return QStringLiteral("ptz");
    case Scope::Alarm: return QStringLiteral("alarm");
  }
  return {};
}

QString keyText(const QKeySequence& key) {
  return key.isEmpty() ? QStringLiteral("—") : key.toString(QKeySequence::NativeText);
}

QFont monoFont() {
  QFont f = ui::uiFont(m::kTextSm);
  f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
  return f;
}

}  // namespace

// 키 하나(수식키 + 키)를 받는 칸. 앱 단축키보다 먼저 받아야(ShortcutOverride 수락) Ctrl+K 같은 전역 키도 새 키로 고를 수 있다.
// Esc 단독 = 취소. 수식키만 누른 것은 무시한다.
class KeyCapture : public QLineEdit {
 public:
  explicit KeyCapture(QWidget* parent) : QLineEdit(parent) {
    setReadOnly(true);
    setPlaceholderText(QStringLiteral("키를 누르세요 · Esc = 취소"));
  }
  std::function<void(const QKeySequence&)> onKey;
  std::function<void()> onCancel;

 protected:
  bool event(QEvent* e) override {
    if (e->type() == QEvent::ShortcutOverride) {
      e->accept();
      return true;
    }
    // Tab · Shift+Tab 도 포커스 이동이 아니라 키로 받는다
    if (e->type() == QEvent::KeyPress) {
      handle(static_cast<QKeyEvent*>(e));
      return true;
    }
    return QLineEdit::event(e);
  }

 private:
  void handle(QKeyEvent* e) {
    int key = e->key();
    Qt::KeyboardModifiers mods = e->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier |
                                                   Qt::MetaModifier | Qt::KeypadModifier);
    switch (key) {
      case Qt::Key_Control:
      case Qt::Key_Shift:
      case Qt::Key_Alt:
      case Qt::Key_Meta:
      case Qt::Key_AltGr:
      case Qt::Key_unknown: return;
      case Qt::Key_Escape:
        if (mods == Qt::NoModifier) {
          if (onCancel) onCancel();
          return;
        }
        break;
      case Qt::Key_Backtab:
        key = Qt::Key_Tab;
        mods |= Qt::ShiftModifier;
        break;
      default: break;
    }
    const QKeySequence seq(QKeyCombination(mods, Qt::Key(key)));
    setText(seq.toString(QKeySequence::NativeText));
    if (onKey) onKey(seq);
  }
};

ShortcutsPage::ShortcutsPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S15"));
  ui::kit::setThemedStyle(
      this, QStringLiteral("#S15 { background: {{bg}}; }"
                           " #S15-02 { background: {{pn}}; border: none; border-top: 1px solid {{ln}}; }"
                           " QPushButton[keycap] { border: 1px solid {{ln3}}; border-radius: %1px; background: {{bg}};"
                           "   color: {{tx}}; padding: 0 %2px; text-align: left; }"
                           " QPushButton[keycap=\"changed\"] { border-color: {{ac}}; color: {{ac}}; }"
                           " QPushButton[keycap=\"editing\"] { border-color: {{ac}}; background: {{acb}}; color: {{act}}; }"
                           " QPushButton[keycap=\"conflict\"] { border-color: {{bl}}; background: {{pn}}; color: {{rect}}; }"
                           " QPushButton[keycap]:focus { border: 2px solid {{ac}}; }"
                           " QPushButton[chip] { border: 1px solid {{ln2}}; border-radius: %3px; background: transparent;"
                           "   color: {{tx2}}; padding: 2px %4px; min-height: %5px; }"
                           " QPushButton[chip]:checked { background: {{acb}}; border-color: {{ac}}; color: {{act}}; font-weight: 600; }"
                           " #S15-03 { background: {{pn}}; border: none; border-bottom: 1px solid {{ln}}; }"
                           " #S15-03[conflict=\"true\"] { background: {{bb}}; border-bottom: 1px solid {{bl}}; }"
                           " #S15-03-resetAsk { background: {{wb}}; border: none; border-bottom: 1px solid {{wl}}; }"
                           " #S15-02-edit { background: {{pn}}; border: 1px solid {{ac}}; border-radius: %6px; }"
                           " QLabel[tone=\"bad\"] { color: {{rect}}; } QLabel[tone=\"ok\"] { color: {{okt}}; }"
                           " QLabel[tone=\"warn\"] { color: {{evt}}; } QLabel[tone=\"muted\"] { color: {{tx3}}; }")
                .arg(m::kRadiusSm)
                .arg(m::kSpaceMd)
                .arg(m::kBadge / 2)
                .arg(m::kSpaceMd)
                .arg(m::kBadge)
                .arg(m::kRadiusMd));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar());

  reset_ask_ = new QFrame(this);
  reset_ask_->setObjectName(QStringLiteral("S15-03-resetAsk"));
  {
    auto* row = new QHBoxLayout(reset_ask_);
    row->setContentsMargins(m::kSpaceLg, m::kSpaceSm, m::kSpaceLg, m::kSpaceSm);
    reset_text_ = new QLabel(reset_ask_);
    reset_text_->setProperty("tone", QStringLiteral("warn"));
    row->addWidget(reset_text_, 1);
    // 기본 = 취소(Enter 로 되돌리지 않게) — 2차 확인
    auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), reset_ask_);
    cancel->setObjectName(QStringLiteral("S15-03-resetCancel"));
    auto* confirm = ui::kit::primaryButton(QStringLiteral("되돌리기"), reset_ask_);
    confirm->setObjectName(QStringLiteral("S15-03-resetConfirm"));
    row->addWidget(cancel);
    row->addWidget(confirm);
    connect(cancel, &QPushButton::clicked, reset_ask_, &QWidget::hide);
    connect(confirm, &QPushButton::clicked, this, [this] {
      reset_ask_->hide();
      closeEdit();
      if (!deps_.registry) return;
      deps_.registry->applyUserOverrides({});
      emit notice(QStringLiteral("단축키를 모두 기본값으로 되돌렸다"));
    });
  }
  reset_ask_->hide();
  col->addWidget(reset_ask_);

  conflicts_ = new QFrame(this);
  conflicts_->setObjectName(QStringLiteral("S15-03"));
  conflict_rows_ = new QVBoxLayout(conflicts_);
  conflict_rows_->setContentsMargins(m::kSpaceLg, m::kSpaceSm, m::kSpaceLg, m::kSpaceSm);
  conflict_rows_->setSpacing(m::kSpaceXs);
  col->addWidget(conflicts_);

  col->addWidget(buildFilter());
  col->addWidget(buildEdit());

  table_ = new QTreeWidget(this);
  table_->setObjectName(QStringLiteral("S15-02"));
  table_->setColumnCount(4);
  table_->setHeaderLabels({QStringLiteral("동작"), QStringLiteral("키"), QStringLiteral("id"), QString()});
  table_->setRootIsDecorated(false);
  table_->setUniformRowHeights(true);
  table_->setSelectionMode(QAbstractItemView::SingleSelection);
  table_->header()->setStretchLastSection(false);
  table_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
  table_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  table_->header()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
  table_->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  connect(table_, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem* item) {
    const QString id = item->data(0, Qt::UserRole).toString();
    if (!id.isEmpty()) editAction(id);
  });
  col->addWidget(table_, 1);
  empty_ = new QLabel(QStringLiteral("맞는 동작이 없음 — 다른 이름 · 키 · id 로 찾아 보세요"), this);
  empty_->setObjectName(QStringLiteral("S15-02-empty"));
  empty_->setAlignment(Qt::AlignCenter);
  empty_->setProperty("tone", QStringLiteral("muted"));
  empty_->hide();
  col->addWidget(empty_, 1);

  if (deps_.registry) connect(deps_.registry, &actions::ActionRegistry::keysChanged, this, &ShortcutsPage::rebuild);
  if (deps_.sync) connect(deps_.sync, &layout::LayoutSync::pendingChanged, this, &ShortcutsPage::refreshSave);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &ShortcutsPage::rebuild);
  rebuild();
  refreshSave();
}

QWidget* ShortcutsPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  auto* title = new QLabel(QStringLiteral("단축키"), bar);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  bar->addWidget(title);
  count_ = new QLabel(bar);
  count_->setObjectName(QStringLiteral("S15-02-count"));
  count_->setProperty("tone", QStringLiteral("muted"));
  bar->addWidget(count_);
  bar->addStretch();
  save_ = new QLabel(bar);
  save_->setObjectName(QStringLiteral("S15-02-save"));
  bar->addWidget(save_);
  auto* help = ui::kit::ghostButton(QStringLiteral("단축키 도움말"), bar);
  help->setObjectName(QStringLiteral("S15-help"));
  help->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("단축키 도움말"),
                                           deps_.registry ? deps_.registry->key(QStringLiteral("help.shortcuts")) : QKeySequence()));
  connect(help, &QPushButton::clicked, this, &ShortcutsPage::helpRequested);
  bar->addWidget(help);
  reset_ = ui::kit::secondaryButton(QStringLiteral("기본값으로"), bar);
  reset_->setObjectName(QStringLiteral("S15-03-reset"));
  connect(reset_, &QPushButton::clicked, this, [this] {
    reset_ask_->show();
    if (auto* cancel = reset_ask_->findChild<QPushButton*>(QStringLiteral("S15-03-resetCancel"))) cancel->setFocus();
  });
  bar->addWidget(reset_);
  bar->setHelp(QStringLiteral("단축키"),
               QStringLiteral("키 칸을 누르고 새 키를 누르면 바로 바뀐다. 바꾼 키는 사용자 화면 구성으로 서버에 저장된다."),
               QStringLiteral("충돌: 같은 범위이거나 한쪽이 전역이면 같은 키를 쓸 수 없다. 다른 범위끼리(그리드 Ctrl+1 · PTZ 프리셋 Ctrl+1)는 "
                              "된다. 충돌하면 상대 동작을 보이고 [덮어쓰기] 로 상대 키를 비운 뒤 준다. 서버에 저장하지 못하면 이 PC 에 "
                              "임시로 적용하고 연결되면 다시 올린다."));
  return bar;
}

QWidget* ShortcutsPage::buildFilter() {
  auto* w = new QWidget(this);
  auto* row = new QHBoxLayout(w);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  row->setSpacing(m::kSpaceSm);
  search_ = new QLineEdit(w);
  search_->setObjectName(QStringLiteral("S15-02-search"));
  search_->setPlaceholderText(QStringLiteral("동작 · 키 · id 검색"));
  search_->setClearButtonEnabled(true);
  search_->setMaximumWidth(280);
  connect(search_, &QLineEdit::textChanged, this, &ShortcutsPage::rebuild);
  row->addWidget(search_);
  scopes_ = new QButtonGroup(w);
  auto chip = [&](const QString& tag, const QString& text, const QString& scope) {
    auto* b = new QPushButton(text, w);
    b->setObjectName(QStringLiteral("S15-02-scope-") + tag);
    b->setProperty("chip", true);
    b->setCheckable(true);
    b->setChecked(scope.isEmpty());
    scopes_->addButton(b);
    connect(b, &QPushButton::clicked, this, [this, scope] {
      filter_scope_ = scope;
      rebuild();
    });
    row->addWidget(b);
  };
  chip(QStringLiteral("all"), QStringLiteral("전체"), {});
  for (const Scope s : kScopes) chip(scopeTag(s), actions::scopeName(s), actions::scopeName(s));
  row->addStretch(1);
  return w;
}

QWidget* ShortcutsPage::buildEdit() {
  auto* wrap = new QWidget(this);
  auto* outer = new QVBoxLayout(wrap);
  outer->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, m::kSpaceMd);
  edit_ = new QFrame(wrap);
  edit_->setObjectName(QStringLiteral("S15-02-edit"));
  outer->addWidget(edit_);
  auto* box = new QVBoxLayout(edit_);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  box->setSpacing(m::kSpaceSm);
  auto* top = new QHBoxLayout;
  top->setSpacing(m::kSpaceMd);
  edit_title_ = new QLabel(edit_);
  edit_title_->setObjectName(QStringLiteral("S15-02-editTitle"));
  edit_title_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  top->addWidget(edit_title_);
  capture_ = new KeyCapture(edit_);
  capture_->setObjectName(QStringLiteral("S15-02-capture"));
  capture_->setFont(monoFont());
  capture_->setFixedWidth(220);
  capture_->onKey = [this](const QKeySequence& k) { captured(k); };
  capture_->onCancel = [this] { closeEdit(); };
  top->addWidget(capture_);
  top->addStretch(1);
  auto* clear = ui::kit::ghostButton(QStringLiteral("키 없음"), edit_);
  clear->setObjectName(QStringLiteral("S15-02-clear"));
  connect(clear, &QPushButton::clicked, this, [this] {
    if (deps_.registry) deps_.registry->setUserKey(editing_, QKeySequence());  // 빈 키는 충돌하지 않는다
    closeEdit();
  });
  top->addWidget(clear);
  default_ = ui::kit::secondaryButton(QStringLiteral("기본값으로"), edit_);
  default_->setObjectName(QStringLiteral("S15-02-default"));
  connect(default_, &QPushButton::clicked, this, [this] {
    if (!deps_.registry) return;
    // 기본 키를 그사이 다른 동작이 가져갔으면 resetUserKey 가 실패한다 — 그때는 새 키처럼 충돌을 보이고 덮어쓰기를 묻는다
    deps_.registry->resetUserKey(editing_);
    if (deps_.registry->isCustomized(editing_))
      captured(deps_.registry->def(editing_).default_key);
    else
      closeEdit();
  });
  top->addWidget(default_);
  auto* close = ui::kit::ghostButton(QStringLiteral("닫기"), edit_);
  close->setObjectName(QStringLiteral("S15-02-close"));
  connect(close, &QPushButton::clicked, this, &ShortcutsPage::closeEdit);
  top->addWidget(close);
  box->addLayout(top);

  auto* bottom = new QHBoxLayout;
  conflict_ = new QLabel(edit_);
  conflict_->setObjectName(QStringLiteral("S15-02-conflict"));
  conflict_->setProperty("tone", QStringLiteral("bad"));
  conflict_->setWordWrap(true);
  bottom->addWidget(conflict_, 1);
  overwrite_ = ui::kit::primaryButton(QStringLiteral("덮어쓰기"), edit_);
  overwrite_->setObjectName(QStringLiteral("S15-02-overwrite"));
  connect(overwrite_, &QPushButton::clicked, this, &ShortcutsPage::overwrite);
  bottom->addWidget(overwrite_);
  box->addLayout(bottom);
  conflict_->hide();
  overwrite_->hide();
  edit_->hide();
  return wrap;
}

QString ShortcutsPage::label(const QString& id) const {
  const ActionDef d = deps_.registry ? deps_.registry->def(id) : ActionDef{};
  return actions::scopeName(d.scope) + QStringLiteral(" · ") + d.name;
}

void ShortcutsPage::editAction(const QString& id) {
  if (!deps_.registry || deps_.registry->def(id).id.isEmpty()) {
    closeEdit();
    return;
  }
  editing_ = id;
  pending_ = QKeySequence();
  const ActionDef d = deps_.registry->def(id);
  edit_title_->setText(label(id) + QStringLiteral(" — 지금 ") + keyText(deps_.registry->key(id)));
  default_->setText(QStringLiteral("기본값으로(%1)").arg(keyText(d.default_key)));
  default_->setEnabled(deps_.registry->isCustomized(id));
  capture_->clear();
  conflict_->hide();
  overwrite_->hide();
  edit_->show();
  capture_->setFocus();
  rebuild();
}

void ShortcutsPage::captured(const QKeySequence& key) {
  if (!deps_.registry || editing_.isEmpty()) return;
  capture_->setText(keyText(key));
  if (key == deps_.registry->key(editing_)) {
    closeEdit();
    return;
  }
  QString other;
  if (deps_.registry->setUserKey(editing_, key, &other)) {
    emit notice(QStringLiteral("%1 → %2").arg(label(editing_), keyText(key)));
    closeEdit();
    return;
  }
  // 충돌 — 바로 바꾸지 않고 상대를 보인 뒤 [덮어쓰기]로 확인받는다
  pending_ = key;
  conflict_->setText(QStringLiteral("⚠ %1 은(는) '%2' 이(가) 쓰고 있다. 덮어쓰면 그 동작은 키가 없어진다.")
                         .arg(keyText(key), label(other)));
  conflict_->show();
  overwrite_->show();
  rebuild();
}

void ShortcutsPage::overwrite() {
  if (!deps_.registry || editing_.isEmpty() || pending_.isEmpty()) return;
  const QString id = editing_;
  const QKeySequence key = pending_;
  const QStringList cleared = deps_.registry->forceUserKey(id, key);
  QStringList names;
  for (const QString& c : cleared) names << label(c);
  emit notice(QStringLiteral("%1 → %2 · 키를 비운 동작: %3").arg(label(id), keyText(key), names.join(QStringLiteral(", "))));
  closeEdit();
}

void ShortcutsPage::closeEdit() {
  const bool was = !editing_.isEmpty();
  editing_.clear();
  pending_ = QKeySequence();
  edit_->hide();
  if (was) rebuild();
}

void ShortcutsPage::rebuild() {
  // 키 칸을 누를 때마다 다시 만드므로 스크롤 위치를 지킨다(편집 행은 setCurrentItem 이 보이게 한다)
  const int scroll = table_->verticalScrollBar()->value();
  QTreeWidgetItem* current = nullptr;
  // 칸 버튼은 바로 지운다 — clear() 는 deleteLater 라 같은 objectName 의 옛 버튼이 잠시 남아 찾기(시험 · E2E)를 헷갈리게 한다.
  // 표 안 버튼의 clicked 는 QueuedConnection 이라 여기서 지워도 신호를 내는 중인 버튼은 없다.
  qDeleteAll(table_->viewport()->findChildren<QPushButton*>(QString(), Qt::FindDirectChildrenOnly));
  table_->clear();
  actions::ActionRegistry* reg = deps_.registry;
  if (!reg) {
    refreshHeader();
    return;
  }
  // 충돌 표시 대상: 지금 충돌하는 쌍(기본 키끼리 — add 는 충돌을 막지 않는다)
  QSet<QString> bad;
  for (const auto& [a, b] : reg->conflicts()) bad << a << b;
  QSet<QString> matched;
  const QString q = search_->text().trimmed();
  if (!q.isEmpty()) {
    // 팔레트와 같은 검색(초성 · 퍼지 · 부제) — 제목 = 이름, 부제 = id · 지금 키
    QList<actions::PaletteItem> items;
    for (const ActionDef& d : reg->all())
      items.push_back({actions::PaletteItem::Kind::Action, d.id, d.name,
                       d.id + u' ' + reg->key(d.id).toString(QKeySequence::NativeText), {}});
    for (const actions::PaletteItem& p : actions::search(q, items, INT_MAX)) matched << p.id;
  }
  int shown = 0;
  for (const auto& [scope, defs] : reg->groupedByScope()) {
    if (!filter_scope_.isEmpty() && scope != filter_scope_) continue;
    QTreeWidgetItem* group = nullptr;
    int n = 0;
    for (const ActionDef& d : defs) {
      if (!q.isEmpty() && !matched.contains(d.id)) continue;
      if (!group) {
        group = new QTreeWidgetItem(table_);
        group->setFlags(Qt::ItemIsEnabled);
        group->setFirstColumnSpanned(true);
        group->setFont(0, ui::uiFont(m::kTextSm, QFont::DemiBold));
        group->setSizeHint(0, QSize(0, m::kRow));  // uniformRowHeights — 첫 행 높이가 모든 행 높이
      }
      ++n;
      auto* row = new QTreeWidgetItem(group, {d.name, QString(), d.id, QString()});
      row->setData(0, Qt::UserRole, d.id);
      row->setFont(2, monoFont());
      row->setForeground(2, ui::ThemeManager::instance().color(u"tx3"));
      const QKeySequence key = reg->key(d.id);
      const bool changed = reg->isCustomized(d.id);
      auto* cap = new QPushButton(keyText(key) + (changed ? QStringLiteral(" · 바뀜") : QString()));
      cap->setObjectName(QStringLiteral("S15-02-key-") + d.id);
      cap->setFont(monoFont());
      cap->setFlat(true);
      cap->setFixedHeight(m::kBadge);  // 행(kRow) 안에 들어가게 — 표 안 버튼 크기
      cap->setProperty("keycap", d.id == editing_      ? QStringLiteral("editing")
                                 : bad.contains(d.id) ? QStringLiteral("conflict")
                                 : changed            ? QStringLiteral("changed")
                                                      : QStringLiteral("normal"));
      cap->setToolTip(QStringLiteral("%1 키 %2%3 — 눌러서 바꾸기")
                          .arg(d.name, keyText(key), bad.contains(d.id) ? QStringLiteral(" · 충돌") : QString()));
      const QString id = d.id;
      // 표 안 버튼은 다음 이벤트 때 처리한다 — 처리 중 rebuild 가 그 버튼을 지운다
      connect(cap, &QPushButton::clicked, this, [this, id] { editAction(id); }, Qt::QueuedConnection);
      table_->setItemWidget(row, 1, cap);
      if (changed) {
        auto* back = ui::kit::ghostButton(QStringLiteral("기본값"));
        back->setObjectName(QStringLiteral("S15-02-reset-") + d.id);
        back->setFixedHeight(m::kBadge);
        back->setToolTip(QStringLiteral("기본값(%1)으로 되돌리기").arg(keyText(d.default_key)));
        connect(
            back, &QPushButton::clicked, this,
            [this, id] {
              editAction(id);
              default_->click();
            },
            Qt::QueuedConnection);
        table_->setItemWidget(row, 3, back);
      }
      if (d.id == editing_) current = row;
    }
    if (group) {
      group->setText(0, QStringLiteral("%1 · %2").arg(scope).arg(n));
      group->setExpanded(true);
    }
    shown += n;
  }
  table_->setVisible(shown > 0);
  empty_->setVisible(shown == 0);
  table_->doItemsLayout();
  table_->verticalScrollBar()->setValue(scroll);
  if (current) table_->setCurrentItem(current);
  refreshHeader();
}

void ShortcutsPage::refreshHeader() {
  actions::ActionRegistry* reg = deps_.registry;
  const QList<ActionDef> defs = reg ? reg->all() : QList<ActionDef>{};
  int changed = 0;
  for (const ActionDef& d : defs)
    if (reg->isCustomized(d.id)) ++changed;
  count_->setText(QStringLiteral("동작 %1 · 바꾼 키 %2").arg(defs.size()).arg(changed));
  reset_->setEnabled(changed > 0);
  reset_->setToolTip(changed > 0 ? QStringLiteral("바꾼 키 %1개를 모두 기본값으로").arg(changed)
                                 : QStringLiteral("바꾼 키가 없다"));
  reset_text_->setText(QStringLiteral("⚠ 바꾼 키 %1개를 기본값으로 되돌릴까요? 서버의 사용자 화면 구성에도 반영된다.").arg(changed));
  if (changed == 0) reset_ask_->hide();

  // 충돌 띠 — 줄을 다시 만든다
  while (QLayoutItem* it = conflict_rows_->takeAt(0)) {
    delete it->widget();  // [바꾸기] 는 QueuedConnection — 신호를 내는 중인 줄은 없다
    delete it;
  }
  const QList<QPair<QString, QString>> pairs = reg ? reg->conflicts() : QList<QPair<QString, QString>>{};
  conflicts_->setProperty("conflict", !pairs.isEmpty());
  ui::kit::repolish(conflicts_);
  auto* summary = new QLabel(pairs.isEmpty() ? QStringLiteral("✓ 충돌 없음")
                                             : QStringLiteral("⚠ 충돌 %1건 — 둘 중 하나의 키를 바꾸세요").arg(pairs.size()),
                             conflicts_);
  summary->setObjectName(QStringLiteral("S15-03-summary"));
  summary->setProperty("tone", pairs.isEmpty() ? QStringLiteral("ok") : QStringLiteral("bad"));
  conflict_rows_->addWidget(summary);
  for (int i = 0; i < pairs.size(); ++i) {
    const auto& [a, b] = pairs[i];
    auto* line = new QWidget(conflicts_);
    auto* h = new QHBoxLayout(line);
    h->setContentsMargins(0, 0, 0, 0);
    h->setSpacing(m::kSpaceMd);
    auto* keys = new QLabel(keyText(reg->key(a)), line);
    keys->setFont(monoFont());
    h->addWidget(keys);
    h->addWidget(new QLabel(QStringLiteral("%1 ↔ %2").arg(label(a), label(b)), line), 1);
    // 더 좁은 범위(나중에 등록된) 쪽을 바꾸게 권한다 — 전역 키는 여러 화면이 기대고 있다
    auto* fix = ui::kit::secondaryButton(QStringLiteral("바꾸기"), line);
    fix->setObjectName(QStringLiteral("S15-03-fix-%1").arg(i));
    const QString target = b;
    connect(fix, &QPushButton::clicked, this, [this, target] { editAction(target); }, Qt::QueuedConnection);
    h->addWidget(fix);
    conflict_rows_->addWidget(line);
  }
}

void ShortcutsPage::refreshSave() {
  save_->setVisible(deps_.sync != nullptr);
  if (!deps_.sync) return;
  const bool dirty = deps_.sync->dirty();
  save_->setText(dirty ? QStringLiteral("● 저장 대기 — 이 PC 에 임시 적용, 연결되면 서버에 올린다")
                       : QStringLiteral("✓ 서버에 저장됨"));
  save_->setProperty("tone", dirty ? QStringLiteral("warn") : QStringLiteral("ok"));
  ui::kit::repolish(save_);
}

}  // namespace nvr::client::screens::shortcuts
