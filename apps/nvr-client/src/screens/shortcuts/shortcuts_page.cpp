#include "screens/shortcuts/shortcuts_page.h"

#include <algorithm>
#include <memory>
#include <utility>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDialog>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDevice>
#include <QKeyEvent>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QPainter>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTextBrowser>
#include <QToolButton>
#include <QVBoxLayout>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/shortcuts/palette_preview.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/format_time.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toast.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::shortcuts {

namespace m = ui::metrics;
using actions::ActionDef;
using actions::Scope;
using nlohmann::json;

namespace {

constexpr int kLeftMin = 460, kLeftMax = 560;
constexpr int kTableRow = 30;
constexpr int kCellPad = 10;
constexpr int kKeyColumnMin = 120;
constexpr int kIdColumn = 180;  // 긴 id 는 말줄임 + 툴팁
constexpr int kSaveTimeoutMs = 8000;
constexpr int kConflictRowsShown = 3;
constexpr int kTitleText = m::kTextMd;  // 머리 "단축키"

QLabel* label(const QString& text, const QString& name, int px, QFont::Weight weight, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setObjectName(name);
  l->setFont(ui::uiFont(px, weight));
  return l;
}

QLabel* muted(const QString& text, const QString& name, int px, QWidget* parent) {
  QLabel* l = label(text, name, px, QFont::Normal, parent);
  l->setProperty("muted", true);
  return l;
}

QPushButton* smallButton(const QString& text, const QString& name, QWidget* parent) {
  auto* b = ui::kit::secondaryButton(text, parent);
  b->setObjectName(name);
  b->setProperty("small", true);
  b->setFont(ui::uiFont(m::kTextSm));
  return b;
}

QPixmap warnIcon(const QString& token, const QWidget* w) {
  return ui::iconPixmap(QStringLiteral("triangle-fill"), m::kIconXs, ui::ThemeManager::instance().color(token),
                        w ? w->devicePixelRatioF() : 1.0);
}

QHash<QString, QKeySequence> keysOf(const actions::ActionRegistry* r, const QList<ActionDef>& defs) {
  QHash<QString, QKeySequence> out;
  if (!r) return out;
  for (const ActionDef& d : defs) out.insert(d.id, r->key(d.id));
  return out;
}

QString jstr(const json& j, const char* key) {
  return j.is_object() && j.contains(key) && j.at(key).is_string() ? qs(j.at(key).get<std::string>()) : QString();
}

// 바로 트리에서 떼어 낸다 — deleteLater 만 하면 지워지기 전까지 같은 objectName 으로 찾힌다
void dropWidget(QWidget* w) {
  w->hide();
  w->setParent(nullptr);
  w->deleteLater();
}

QString nowHm() { return ui::kit::formatTime(QDateTime::currentMSecsSinceEpoch() * 1000, ui::kit::TimeFormat::Time).left(5); }

// 표 칸 — 행 바탕(충돌 bb · 바꾸는 중 sel)을 칠하고 아래에 ln 구분선, 글자는 좌우 10 안쪽. 앱 QSS 의 ::item 규칙은
// 칸의 BackgroundRole 을 무시하므로 바탕 · 선은 여기서 그린다.
class RowDelegate : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void paint(QPainter* p, const QStyleOptionViewItem& opt, const QModelIndex& index) const override {
    QStyleOptionViewItem o(opt);
    initStyleOption(&o, index);
    if (const QVariant bg = index.data(Qt::BackgroundRole); bg.canConvert<QBrush>()) p->fillRect(opt.rect, bg.value<QBrush>());
    o.backgroundBrush = Qt::NoBrush;
    o.state &= ~(QStyle::State_Selected | QStyle::State_MouseOver | QStyle::State_HasFocus);
    o.rect = opt.rect.adjusted(kCellPad, 0, -kCellPad, 0);
    const QWidget* w = opt.widget;
    (w ? w->style() : QApplication::style())->drawControl(QStyle::CE_ItemViewItem, &o, p, w);
    p->save();
    p->setPen(ui::ThemeManager::instance().color(u"ln"));
    p->drawLine(opt.rect.bottomLeft(), opt.rect.bottomRight());
    p->restore();
  }
  QSize sizeHint(const QStyleOptionViewItem& opt, const QModelIndex& index) const override {
    return QStyledItemDelegate::sizeHint(opt, index) + QSize(2 * kCellPad, 0);
  }
};

}  // namespace

// ---------------------------------------------------------------- 만들기

ShortcutsPage::ShortcutsPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S15"));
  ui::kit::setThemedStyle(
      this,
      QStringLiteral(
          "#S15-left { background: {{pn}}; border-right: 1px solid {{ln}}; }"
          " #S15-right { background: {{bg}}; }"
          " #S15-02-head { background: {{tb}}; border-bottom: 1px solid {{ln}}; }"
          " QLabel[muted=\"true\"] { color: {{tx3}}; }"
          " QLabel[tone=\"ok\"] { color: {{okt}}; } QLabel[tone=\"bad\"] { color: {{rect}}; }"
          " QLabel[tone=\"warn\"] { color: {{evt}}; } QLabel[tone=\"muted\"] { color: {{tx3}}; }"
          " #S15-03-reset { background: {{wb}}; border: none; border-bottom: 1px solid {{wl}}; }"
          " #S15-02-failed, #S15-03-conflicts { background: {{bb}}; border: none; border-bottom: 1px solid {{bl}}; }"
          " #S15-03-ok { border-bottom: 1px solid {{ln}}; }"
          " #S15-02-edit { background: {{sel}}; border: none; border-bottom: 1px solid {{ac}}; }"
          " #S15-02-edit:focus { border-bottom: 2px solid {{ac}}; }"
          " #S15-02-scopes { border-bottom: 1px solid {{ln}}; }"
          " QLabel[kbd=\"true\"] { color: {{tx2}}; background: {{bg}}; border: 1px solid {{ln3}}; border-radius: %1px; padding: 1px 6px; }"
          " QLabel[kbd=\"bad\"] { color: {{rect}}; background: {{bg}}; border: 1px solid {{bl}}; border-radius: %1px; padding: 1px 6px; }"
          " QPushButton[small=\"true\"] { min-height: %2px; max-height: %2px; padding: 0 8px; }"
          " QPushButton[small=\"true\"][on=\"true\"] { background: {{acb}}; border-color: {{ac}}; color: {{act}}; font-weight: 600; }"
          " #S15-02-table { background: {{bg}}; border: none; }"
          " QPushButton[keyState] { padding: 0 8px; min-height: 18px; max-height: 20px; border-radius: %1px; text-align: left; }"
          " QPushButton[keyState=\"normal\"] { background: {{bg}}; border: 1px solid {{ln3}}; color: {{tx}}; }"
          " QPushButton[keyState=\"conflict\"] { background: {{pn}}; border: 1px solid {{bl}}; color: {{rect}}; }"
          " QPushButton[keyState=\"editing\"] { background: {{acb}}; border: 1px solid {{ac}}; color: {{act}}; }"
          " QWidget[device=\"true\"] { border-bottom: 1px solid {{ln}}; }"
          " #S15-04-head { border-top: 1px solid {{ln}}; border-bottom: 1px solid {{ln}}; }")
          .arg(m::kRadiusSm)
          .arg(m::kControlSmall - 2));

  save_timer_.setSingleShot(true);
  save_timer_.setInterval(kSaveTimeoutMs);
  connect(&save_timer_, &QTimer::timeout, this, [this] {
    if (save_state_ != SaveState::Saving) return;
    if (deps_.sync && !deps_.sync->dirty()) return onSynced();
    const bool switching = deps_.session && deps_.session->state() == net::SessionManager::State::Reconnecting;
    setSaveState(switching ? SaveState::Switching : SaveState::Failed);
  });

  auto* body = new QWidget;
  auto* row = new QHBoxLayout(body);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(0);
  row->addWidget(buildLeft());
  row->addWidget(buildRight(), 1);
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  state_ = new ui::kit::ScreenState(body, this);
  state_->setObjectName(QStringLiteral("S15-state"));
  col->addWidget(state_, 1);

  auto* save_key = new QShortcut(QKeySequence::Save, this);
  save_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(save_key, &QShortcut::activated, this, &ShortcutsPage::save);

  if (deps_.actions)
    connect(deps_.actions, &actions::ActionRegistry::keysChanged, this, [this] {
      if (applying_) return;
      const bool was_dirty = dirty();
      applied_ = keysOf(deps_.actions, defs_);
      if (!was_dirty) draft_ = applied_;  // 다른 PC 의 변경 · 시작 때 복원 — 고치는 중이면 초안을 지킨다
      refresh();
    });
  if (deps_.sync) {
    connect(deps_.sync, &layout::LayoutSync::saved, this, &ShortcutsPage::onSynced);
    connect(deps_.sync, &layout::LayoutSync::pendingChanged, this, [this](bool pending) {
      if (!pending) onSynced();
    });
  }
  if (deps_.session)
    connect(deps_.session, &net::SessionManager::stateChanged, this, [this](net::SessionManager::State s) {
      if (s == net::SessionManager::State::Reconnecting && (save_state_ == SaveState::Saving || save_state_ == SaveState::Failed))
        setSaveState(SaveState::Switching);
    });
  if (deps_.model) {
    connect(deps_.model, &layout::LayoutModel::tabsChanged, this, &ShortcutsPage::refreshPreview);
    connect(deps_.model, &layout::LayoutModel::activeTabChanged, this, &ShortcutsPage::refreshPreview);
  }
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &ShortcutsPage::refresh);

  preview_->setExamples({QStringLiteral("재생"), QStringLiteral("어제 14:30"), QStringLiteral("순환"), QStringLiteral("PTZ")});
  loadFromRegistry();
  reloadSources();
  preview_->pickExample(0);
}

QWidget* ShortcutsPage::buildLeft() {
  auto* left = new QWidget(this);
  left->setObjectName(QStringLiteral("S15-left"));
  left->setAttribute(Qt::WA_StyledBackground);
  left->setMinimumWidth(kLeftMin);
  left->setMaximumWidth(kLeftMax);
  left->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  auto* col = new QVBoxLayout(left);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  preview_ = new PalettePreview(left);
  connect(preview_, &PalettePreview::activated, this, &ShortcutsPage::activateEntry);
  connect(preview_, &PalettePreview::retryRequested, this, &ShortcutsPage::reloadSources);
  col->addWidget(preview_);
  col->addWidget(buildDevices(left));
  col->addStretch(1);
  return left;
}

QWidget* ShortcutsPage::buildDevices(QWidget* parent) {
  auto* box = new QWidget(parent);
  box->setObjectName(QStringLiteral("S15-04"));
  auto* col = new QVBoxLayout(box);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  auto* head = new QWidget(box);
  head->setObjectName(QStringLiteral("S15-04-head"));
  head->setAttribute(Qt::WA_StyledBackground);
  auto* hrow = new QHBoxLayout(head);
  hrow->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  hrow->addWidget(label(QStringLiteral("입력 장치"), QStringLiteral("S15-04-title"), m::kTextBody, QFont::DemiBold, head));
  hrow->addStretch(1);
  hrow->addWidget(new ui::HelpButton(
      QStringLiteral("S15-04 입력 장치"), QStringLiteral("조이스틱 · CCTV 키보드 · 마우스도 같은 동작 목록을 씁니다."),
      QStringLiteral("USB 조이스틱: 스틱 = PTZ 팬 · 틸트, 비틀기 = 줌, 버튼 = 프리셋 · 다음 카메라. CCTV 키보드: 카메라 번호 + MON = "
                     "그 카메라를 선택 타일에. 마우스: 휠 = 디지털 줌, 타일 더블클릭 = 최대화. 장치 버튼도 아래 키맵과 같은 충돌 검사를 "
                     "받습니다. 조이스틱 · CCTV 키보드 연결은 이 클라이언트에 아직 없어 '연결 안 됨' 으로 보입니다."),
      head));
  col->addWidget(head);

  // 마우스는 운영체제가 알려 준다. 조이스틱 · CCTV 키보드는 입력 연결이 아직 없다(연결 안 됨).
  bool mouse = false;
  for (const QInputDevice* d : QInputDevice::devices())
    if (d->type() == QInputDevice::DeviceType::Mouse || d->type() == QInputDevice::DeviceType::TouchPad) mouse = true;
  struct Dev {
    QString name, use, status;
    bool ok;
  };
  const Dev devs[] = {{QStringLiteral("USB 조이스틱"), QStringLiteral("PTZ"), QStringLiteral("○ 연결 안 됨"), false},
                      {QStringLiteral("CCTV 키보드"), QStringLiteral("카메라 번호 + MON"), QStringLiteral("○ 연결 안 됨"), false},
                      {QStringLiteral("마우스 휠"), QStringLiteral("디지털 줌"),
                       mouse ? QStringLiteral("● 사용") : QStringLiteral("○ 찾지 못함"), mouse}};
  auto* list = new QWidget(box);
  auto* lcol = new QVBoxLayout(list);
  lcol->setContentsMargins(m::kSpaceLg, m::kSpaceXs, m::kSpaceLg, m::kSpaceLg);
  lcol->setSpacing(0);
  int i = 0;
  for (const Dev& d : devs) {
    auto* r = new QWidget(list);
    r->setObjectName(QStringLiteral("S15-04-row-%1").arg(i));
    r->setProperty("device", true);
    r->setAttribute(Qt::WA_StyledBackground);
    auto* h = new QHBoxLayout(r);
    h->setContentsMargins(0, m::kSpaceSm + 1, 0, m::kSpaceSm + 1);
    h->setSpacing(m::kSpaceMd + 2);
    h->addWidget(label(d.name, QStringLiteral("S15-04-row-%1-name").arg(i), m::kTextBody, QFont::Normal, r), 1);
    h->addWidget(muted(d.use, QStringLiteral("S15-04-row-%1-use").arg(i), m::kTextSm, r));
    QLabel* st = label(d.status, QStringLiteral("S15-04-row-%1-status").arg(i), m::kTextSm, QFont::Normal, r);
    st->setProperty("tone", d.ok ? QStringLiteral("ok") : QStringLiteral("muted"));
    h->addWidget(st);
    lcol->addWidget(r);
    ++i;
  }
  col->addWidget(list);
  return box;
}

QWidget* ShortcutsPage::buildToolbar(QWidget* parent) {
  auto* bar = new QWidget(parent);
  bar->setObjectName(QStringLiteral("S15-02-head"));
  bar->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(bar);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  row->setSpacing(m::kSpaceMd);
  row->addWidget(label(QStringLiteral("단축키"), QStringLiteral("S15-02-title"), kTitleText, QFont::DemiBold, bar));
  count_ = muted({}, QStringLiteral("S15-02-count"), m::kTextSm, bar);
  count_->setFont(keyFont(m::kTextSm));
  row->addWidget(count_);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S15-02 키맵"),
      QStringLiteral("키 칸을 누른 뒤 원하는 키를 누르면 바뀝니다. 사용자 화면 구성(shortcuts)으로 서버에 저장되어 어느 PC 에서나 같습니다."),
      QStringLiteral("모든 동작은 ActionRegistry 에 id 로 등록되고 이 표에 빠짐없이 나옵니다(메뉴 · 화면 진입 키 포함). 저장에 "
                     "실패하면 이 PC 에만 임시로 적용하고 다시 시도 버튼을 띄웁니다. 범위 칸의 › 는 범위가 어디 안에 들어 있는지를 "
                     "뜻합니다. 저장 Ctrl+S."),
      bar));
  row->addStretch(1);
  status_ = label({}, QStringLiteral("S15-02-status"), m::kTextSm, QFont::Normal, bar);
  row->addWidget(status_);
  print_ = ui::kit::iconButton(QStringLiteral("list"), QStringLiteral("인쇄용 요약"), bar);
  print_->setObjectName(QStringLiteral("S15-02-print"));
  connect(print_, &QToolButton::clicked, this, [this] { showSummary(); });
  row->addWidget(print_);
  reset_ = ui::kit::secondaryButton(QStringLiteral("기본값으로"), bar);
  reset_->setObjectName(QStringLiteral("S15-02-reset"));
  connect(reset_, &QPushButton::clicked, this, &ShortcutsPage::askReset);
  row->addWidget(reset_);
  save_ = ui::kit::primaryButton(QStringLiteral("저장"), bar);
  save_->setObjectName(QStringLiteral("S15-02-save"));
  connect(save_, &QPushButton::clicked, this, &ShortcutsPage::save);
  row->addWidget(save_);
  return bar;
}

QWidget* ShortcutsPage::buildBands(QWidget* parent) {
  auto* box = new QWidget(parent);
  auto* col = new QVBoxLayout(box);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  const QMargins band(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);

  // 기본값 복원 확인
  reset_band_ = new QFrame(box);
  reset_band_->setObjectName(QStringLiteral("S15-03-reset"));
  reset_band_->setAccessibleName(QStringLiteral("기본값 복원 확인"));
  auto* rrow = new QHBoxLayout(reset_band_);
  rrow->setContentsMargins(band);
  rrow->setSpacing(m::kSpaceMd + 2);
  auto* ricon = new QLabel(reset_band_);
  ricon->setObjectName(QStringLiteral("S15-03-reset-icon"));
  rrow->addWidget(ricon);
  reset_text_ = label({}, QStringLiteral("S15-03-reset-text"), m::kTextBody, QFont::DemiBold, reset_band_);
  reset_text_->setProperty("tone", QStringLiteral("warn"));
  rrow->addWidget(reset_text_);
  rrow->addStretch(1);
  auto* rcancel = ui::kit::secondaryButton(QStringLiteral("취소"), reset_band_);
  rcancel->setObjectName(QStringLiteral("S15-03-reset-cancel"));
  connect(rcancel, &QPushButton::clicked, this, &ShortcutsPage::cancelReset);
  rrow->addWidget(rcancel);
  auto* rapply = ui::kit::primaryButton(QStringLiteral("되돌리기"), reset_band_);
  rapply->setObjectName(QStringLiteral("S15-03-reset-apply"));
  connect(rapply, &QPushButton::clicked, this, &ShortcutsPage::doReset);
  rrow->addWidget(rapply);
  col->addWidget(reset_band_);

  // 저장 실패
  fail_band_ = new QFrame(box);
  fail_band_->setObjectName(QStringLiteral("S15-02-failed"));
  auto* frow = new QHBoxLayout(fail_band_);
  frow->setContentsMargins(band);
  frow->setSpacing(m::kSpaceMd + 2);
  QLabel* ftext = label(QStringLiteral("✕ 서버에 저장하지 못함 · 이 PC 에만 임시 적용"), QStringLiteral("S15-02-failed-text"),
                        m::kTextBody, QFont::DemiBold, fail_band_);
  ftext->setProperty("tone", QStringLiteral("bad"));
  frow->addWidget(ftext);
  frow->addStretch(1);
  auto* retry = ui::kit::primaryButton(QStringLiteral("다시 시도"), fail_band_);
  retry->setObjectName(QStringLiteral("S15-02-retry"));
  connect(retry, &QPushButton::clicked, this, &ShortcutsPage::retrySave);
  frow->addWidget(retry);
  auto* discard = ui::kit::ghostButton(QStringLiteral("버리기"), fail_band_);
  discard->setObjectName(QStringLiteral("S15-02-discard"));
  discard->setToolTip(QStringLiteral("마지막으로 서버에 저장된 키맵으로 되돌림"));
  connect(discard, &QPushButton::clicked, this, &ShortcutsPage::discard);
  frow->addWidget(discard);
  col->addWidget(fail_band_);

  // 충돌
  conflict_band_ = new QFrame(box);
  conflict_band_->setObjectName(QStringLiteral("S15-03-conflicts"));
  auto* ccol = new QVBoxLayout(conflict_band_);
  ccol->setContentsMargins(band);
  ccol->setSpacing(m::kSpaceSm);
  auto* chead = new QHBoxLayout;
  chead->setSpacing(m::kSpaceMd);
  auto* cicon = new QLabel(conflict_band_);
  cicon->setObjectName(QStringLiteral("S15-03-icon"));
  chead->addWidget(cicon);
  conflict_head_ = label({}, QStringLiteral("S15-03-head"), m::kTextBody, QFont::DemiBold, conflict_band_);
  conflict_head_->setProperty("tone", QStringLiteral("bad"));
  chead->addWidget(conflict_head_);
  chead->addWidget(new ui::HelpButton(
      QStringLiteral("S15-03 충돌 규칙"),
      QStringLiteral("같은 범위이거나, 한 범위가 다른 범위 안에 들어 있으면 같은 키를 쓸 수 없습니다. 서로 나란한 범위(라이브와 재생 "
                     "등)는 같은 키를 써도 됩니다."),
      QStringLiteral("범위 위계: 전역 ⊃ 라이브 ⊃ 그리드 ⊃ PTZ(선택한 PTZ 타일). 재생 · 그리드 편집 · 알람 · 설정은 전역 바로 아래. "
                     "기본 키맵도 같은 검사를 단위 시험으로 돌립니다. 예외: Esc 는 한 단계씩 닫는 순서로 처리 — 팝업 · 팔레트 → "
                     "그리드 편집 취소 → 타일 최대화 복원 → 전체 화면 해제."),
      conflict_band_));
  chead->addStretch(1);
  ccol->addLayout(chead);
  conflict_rows_ = new QVBoxLayout;
  conflict_rows_->setSpacing(m::kSpaceSm);
  ccol->addLayout(conflict_rows_);
  col->addWidget(conflict_band_);

  ok_ = label(QStringLiteral("✓ 충돌 없음"), QStringLiteral("S15-03-ok"), m::kTextBody, QFont::Normal, box);
  ok_->setProperty("tone", QStringLiteral("ok"));
  ok_->setAttribute(Qt::WA_StyledBackground);
  ok_->setContentsMargins(m::kSpaceLg, m::kSpaceSm + 1, m::kSpaceLg, m::kSpaceSm + 1);
  col->addWidget(ok_);

  // 키 바꾸기 — 이 띠가 포커스를 가진 동안 누른 키가 새 키가 된다
  edit_band_ = new QFrame(box);
  edit_band_->setObjectName(QStringLiteral("S15-02-edit"));
  edit_band_->setFocusPolicy(Qt::StrongFocus);
  edit_band_->installEventFilter(this);
  auto* erow = new QHBoxLayout(edit_band_);
  erow->setContentsMargins(band);
  erow->setSpacing(m::kSpaceMd);
  edit_name_ = label({}, QStringLiteral("S15-02-edit-name"), m::kTextBody, QFont::DemiBold, edit_band_);
  erow->addWidget(edit_name_);
  erow->addWidget(muted(QStringLiteral("키를 누르세요 · 또는 고르기"), QStringLiteral("S15-02-edit-hint"), m::kTextSm, edit_band_));
  edit_opts_ = new QHBoxLayout;
  edit_opts_->setSpacing(m::kSpaceSm);
  erow->addLayout(edit_opts_);
  erow->addStretch(1);
  auto* eclose = ui::kit::ghostButton(QStringLiteral("닫기"), edit_band_);
  eclose->setObjectName(QStringLiteral("S15-02-edit-close"));
  eclose->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("닫기"), QKeySequence(Qt::Key_Escape)));
  connect(eclose, &QPushButton::clicked, this, &ShortcutsPage::stopEdit);
  erow->addWidget(eclose);
  col->addWidget(edit_band_);

  auto paintIcons = [ricon, cicon] {
    ricon->setPixmap(warnIcon(QStringLiteral("evt"), ricon));
    cicon->setPixmap(warnIcon(QStringLiteral("rect"), cicon));
  };
  paintIcons();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, box, paintIcons);
  return box;
}

QWidget* ShortcutsPage::buildRight() {
  auto* right = new QWidget(this);
  right->setObjectName(QStringLiteral("S15-right"));
  right->setAttribute(Qt::WA_StyledBackground);
  auto* col = new QVBoxLayout(right);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar(right));
  col->addWidget(buildBands(right));

  auto* scopes = new QWidget(right);
  scopes->setObjectName(QStringLiteral("S15-02-scopes"));
  scopes->setAttribute(Qt::WA_StyledBackground);
  auto* srow = new QHBoxLayout(scopes);
  srow->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  srow->setSpacing(m::kSpaceSm);
  const QStringList names = scopeFilterNames();
  for (int i = 0; i < names.size(); ++i) {
    QPushButton* b = smallButton(names[i], QStringLiteral("S15-02-scope-%1").arg(i), scopes);
    const bool known = i == 0 || scopeFromName(names[i]).has_value();
    b->setEnabled(known);
    if (!known) b->setToolTip(QStringLiteral("이 범위의 동작은 아직 등록되지 않음"));
    connect(b, &QPushButton::clicked, this, [this, n = names[i]] { setScopeFilter(n); });
    srow->addWidget(b);
    scope_buttons_ << b;
  }
  srow->addStretch(1);
  col->addWidget(scopes);

  table_ = new QTableWidget(0, 4, right);
  table_->setObjectName(QStringLiteral("S15-02-table"));
  table_->setHorizontalHeaderLabels({QStringLiteral("범위"), QStringLiteral("동작"), QStringLiteral("키"), QStringLiteral("id")});
  table_->verticalHeader()->hide();
  table_->setShowGrid(false);
  table_->setSelectionMode(QAbstractItemView::NoSelection);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setFocusPolicy(Qt::NoFocus);
  table_->setWordWrap(false);
  table_->verticalHeader()->setDefaultSectionSize(kTableRow);
  table_->setItemDelegate(new RowDelegate(table_));
  QHeaderView* h = table_->horizontalHeader();
  h->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
  h->setFont(ui::uiFont(m::kTextSm, QFont::Medium));
  h->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  h->setSectionResizeMode(1, QHeaderView::Stretch);
  h->setSectionResizeMode(2, QHeaderView::Interactive);
  h->setSectionResizeMode(3, QHeaderView::Interactive);
  table_->setColumnWidth(3, kIdColumn);
  h->setMinimumSectionSize(m::kSpaceXl * 4);
  col->addWidget(table_, 1);
  return right;
}

// ---------------------------------------------------------------- 초안

void ShortcutsPage::loadFromRegistry() {
  defs_ = deps_.actions ? deps_.actions->all() : QList<ActionDef>{};
  const QList<Scope> order = scopeOrder();
  std::stable_sort(defs_.begin(), defs_.end(),
                   [&](const ActionDef& a, const ActionDef& b) { return order.indexOf(a.scope) < order.indexOf(b.scope); });
  applied_ = draft_ = keysOf(deps_.actions, defs_);
  if (deps_.actions) server_base_ = deps_.actions->userOverrides();
  if (defs_.isEmpty())
    state_->showEmpty(QStringLiteral("등록된 동작이 없습니다"), QStringLiteral("로그인 뒤 화면 모듈이 동작을 등록하면 이 표에 나옵니다."));
  else
    state_->showReady();
  rebuildTable();
  refresh();
}

void ShortcutsPage::setDraftKey(const QString& id, const QKeySequence& key) {
  if (!draft_.contains(id) || draft_.value(id) == key) return;
  draft_[id] = key;
  setSaveState(dirty() ? SaveState::Dirty : SaveState::Clean);
}

int ShortcutsPage::changedCount() const { return shortcuts::changedCount(defs_, draft_); }

bool ShortcutsPage::dirty() const { return draft_ != applied_; }

QString ShortcutsPage::saveStateId(SaveState s) {
  switch (s) {
    case SaveState::Clean: return QStringLiteral("clean");
    case SaveState::Dirty: return QStringLiteral("dirty");
    case SaveState::Saving: return QStringLiteral("saving");
    case SaveState::Saved: return QStringLiteral("saved");
    case SaveState::Failed: return QStringLiteral("failed");
    case SaveState::Switching: return QStringLiteral("switching");
  }
  return {};
}

QString ShortcutsPage::actionName(const QString& id) const {
  for (const ActionDef& d : defs_)
    if (d.id == id) return d.name;
  return id;
}

QString ShortcutsPage::scopeLabel(const QString& id) const {
  for (const ActionDef& d : defs_)
    if (d.id == id) return actions::scopeName(d.scope) + QStringLiteral(" · ") + d.name;
  return id;
}

// ---------------------------------------------------------------- 키 바꾸기

void ShortcutsPage::startEdit(const QString& id) {
  if (!draft_.contains(id)) return;
  edit_ = id;
  reset_asked_ = false;
  refresh();
  edit_band_->setFocus(Qt::OtherFocusReason);
}

void ShortcutsPage::stopEdit() {
  if (edit_.isEmpty()) return;
  const QString was = edit_;
  edit_.clear();
  refresh();
  if (QPushButton* b = key_buttons_.value(was)) b->setFocus(Qt::OtherFocusReason);
}

QList<ShortcutsPage::EditOption> ShortcutsPage::editOptions() const {
  QList<EditOption> out;
  const auto def = std::find_if(defs_.begin(), defs_.end(), [&](const ActionDef& d) { return d.id == edit_; });
  if (def == defs_.end()) return out;
  const QKeySequence cur = draft_.value(edit_);
  auto add = [&](const QString& text, const QKeySequence& key) {
    if (std::any_of(out.begin(), out.end(), [&](const EditOption& o) { return o.key == key; })) return;
    EditOption o;
    o.key = key;
    o.conflict = !conflictsFor(defs_, draft_, edit_, key).isEmpty();
    o.on = key == cur;
    o.label = text + (o.conflict ? QStringLiteral(" · 충돌") : QString());
    out << o;
  };
  add(keyLabel(def->default_key) + QStringLiteral(" · 기본"), def->default_key);
  if (cur != def->default_key && !cur.isEmpty()) add(keyLabel(cur), cur);
  add(QStringLiteral("키 없음"), QKeySequence());
  return out;
}

void ShortcutsPage::pickOption(int index) {
  const QList<EditOption> opts = editOptions();
  if (index < 0 || index >= opts.size()) return;
  setDraftKey(edit_, opts[index].key);
  refresh();
}

bool ShortcutsPage::eventFilter(QObject* watched, QEvent* event) {
  if (watched == edit_band_ && !edit_.isEmpty()) {
    // 앱 단축키보다 먼저 받는다(Ctrl+K 등도 새 키로 쓸 수 있게)
    if (event->type() == QEvent::ShortcutOverride) {
      event->accept();
      return true;
    }
    if (event->type() == QEvent::KeyPress) {
      auto* ke = static_cast<QKeyEvent*>(event);
      const int key = ke->key();
      if (key == Qt::Key_Escape && ke->modifiers() == Qt::NoModifier) {
        stopEdit();
        return true;
      }
      if (key == Qt::Key_unknown || key == Qt::Key_Shift || key == Qt::Key_Control || key == Qt::Key_Alt ||
          key == Qt::Key_Meta || key == Qt::Key_AltGr)
        return true;
      const Qt::KeyboardModifiers mods =
          ke->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier | Qt::KeypadModifier);
      if ((key == Qt::Key_Tab || key == Qt::Key_Backtab) && (mods & ~Qt::ShiftModifier) == Qt::NoModifier)
        return false;  // 포커스 이동
      setDraftKey(edit_, QKeySequence(QKeyCombination(mods, Qt::Key(key))));
      refresh();
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

void ShortcutsPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (deps_.actions && deps_.actions->all().size() != defs_.size() && !dirty()) loadFromRegistry();
}

// ---------------------------------------------------------------- 범위 필터 · 표

void ShortcutsPage::setScopeFilter(const QString& name) {
  if (!scopeFilterNames().contains(name) || filter_ == name) return;
  filter_ = name;
  rebuildTable();
  refresh();
}

void ShortcutsPage::rebuildTable() {
  const std::optional<Scope> only = scopeFromName(filter_);
  row_ids_.clear();
  key_buttons_.clear();
  table_->clearContents();
  QList<const ActionDef*> rows;
  for (const ActionDef& d : defs_)
    if (filter_ == scopeFilterNames().front() || (only && d.scope == *only)) rows << &d;
  table_->setRowCount(int(rows.size()));
  for (int r = 0; r < rows.size(); ++r) {
    const ActionDef& d = *rows[r];
    row_ids_ << d.id;
    auto* path = new QTableWidgetItem(scopePath(d.scope));
    path->setFont(ui::uiFont(m::kTextSm));
    table_->setItem(r, 0, path);
    auto* name = new QTableWidgetItem(d.name);
    name->setFont(ui::uiFont(m::kTextBody));
    name->setToolTip(d.name);
    table_->setItem(r, 1, name);
    table_->setItem(r, 2, new QTableWidgetItem);
    auto* id = new QTableWidgetItem(d.id);
    id->setFont(keyFont(m::kTextXs));
    id->setToolTip(d.id);
    table_->setItem(r, 3, id);

    auto* cell = new QWidget;
    auto* h = new QHBoxLayout(cell);
    h->setContentsMargins(m::kSpaceMd + 2, 0, m::kSpaceMd + 2, 0);
    auto* b = new QPushButton(cell);
    b->setObjectName(QStringLiteral("S15-02-key-") + d.id);
    b->setFont(keyFont(m::kTextSm));
    b->setProperty("keyState", QStringLiteral("normal"));
    connect(b, &QPushButton::clicked, this, [this, id = d.id] { startEdit(id); });
    h->addWidget(b, 0, Qt::AlignLeft | Qt::AlignVCenter);
    table_->setCellWidget(r, 2, cell);
    key_buttons_.insert(d.id, b);
  }
}

// ---------------------------------------------------------------- 그리기

void ShortcutsPage::refresh() {
  conflicts_ = findConflicts(defs_, draft_);
  refreshStatus();
  refreshConflicts();
  refreshEdit();
  refreshTable();
  refreshPreview();
}

void ShortcutsPage::refreshStatus() {
  const int changed = changedCount();
  count_->setText(QStringLiteral("동작 %1 · 바꾼 키 %2").arg(defs_.size()).arg(changed));
  const bool has_conflicts = !conflicts_.isEmpty();
  QString text, tone = QStringLiteral("muted");
  switch (save_state_) {
    case SaveState::Clean: text = QStringLiteral("변경 없음"); break;
    case SaveState::Dirty: text = has_conflicts ? QStringLiteral("저장 안 됨") : QStringLiteral("저장 전"); break;
    case SaveState::Saving: text = QStringLiteral("저장 중…"); break;
    case SaveState::Saved:
      text = QStringLiteral("✓ 저장됨 %1").arg(saved_at_);
      tone = QStringLiteral("ok");
      break;
    case SaveState::Failed:
      text = QStringLiteral("✕ 저장 실패 · 이 PC 에만 적용");
      tone = QStringLiteral("bad");
      break;
    case SaveState::Switching:
      text = QStringLiteral("⟳ 서버 전환 중 · 전환 뒤 저장");
      tone = QStringLiteral("warn");
      break;
  }
  status_->setText(text);
  status_->setProperty("tone", tone);
  status_->setProperty("saveState", saveStateId(save_state_));
  ui::kit::repolish(status_);

  reset_->setEnabled(changed > 0 && save_state_ != SaveState::Saving);
  reset_->setToolTip(changed > 0 ? QStringLiteral("바꾼 키를 모두 기본값으로") : QStringLiteral("바꾼 키가 없음"));
  save_->setEnabled(!has_conflicts && save_state_ != SaveState::Saving && !defs_.isEmpty());
  save_->setToolTip(has_conflicts ? QStringLiteral("충돌을 먼저 풀어야 저장할 수 있음")
                                  : ui::kit::tooltipWithKey(QStringLiteral("저장 (서버 · 사용자 화면 구성)"), QKeySequence::Save));

  reset_band_->setVisible(reset_asked_);
  reset_text_->setText(QStringLiteral("바꾼 키 %1개를 기본값으로 되돌릴까요?").arg(changed));
  fail_band_->setVisible(save_state_ == SaveState::Failed);
}

void ShortcutsPage::refreshConflicts() {
  while (QLayoutItem* item = conflict_rows_->takeAt(0)) {
    if (QLayout* l = item->layout())
      while (QLayoutItem* sub = l->takeAt(0)) {
        if (QWidget* w = sub->widget()) {
          dropWidget(w);
        }
        delete sub;
      }
    if (QWidget* w = item->widget()) {
      dropWidget(w);
    }
    delete item;
  }
  conflict_band_->setVisible(!conflicts_.isEmpty());
  ok_->setVisible(conflicts_.isEmpty());
  conflict_head_->setText(QStringLiteral("충돌 %1건 · 저장할 수 없음").arg(conflicts_.size()));
  for (int i = 0; i < conflicts_.size() && i < kConflictRowsShown; ++i) {
    const KeyConflict& c = conflicts_[i];
    auto* row = new QHBoxLayout;
    row->setSpacing(m::kSpaceMd);
    QLabel* key = label(keyLabel(c.key), QStringLiteral("S15-03-key-%1").arg(i), m::kTextXs, QFont::Normal, conflict_band_);
    key->setFont(keyFont(m::kTextXs));
    key->setProperty("kbd", QStringLiteral("bad"));
    row->addWidget(key);
    row->addWidget(label(scopeLabel(c.a), QStringLiteral("S15-03-a-%1").arg(i), m::kTextBody, QFont::Normal, conflict_band_));
    row->addWidget(muted(QStringLiteral("↔"), QStringLiteral("S15-03-arrow-%1").arg(i), m::kTextBody, conflict_band_));
    row->addWidget(label(scopeLabel(c.b), QStringLiteral("S15-03-b-%1").arg(i), m::kTextBody, QFont::Normal, conflict_band_));
    QPushButton* fix = smallButton(QStringLiteral("바꾸기"), QStringLiteral("S15-03-fix-%1").arg(i), conflict_band_);
    fix->setToolTip(QStringLiteral("%1 의 키 바꾸기").arg(actionName(deeperOf(defs_, c))));
    connect(fix, &QPushButton::clicked, this, [this, id = deeperOf(defs_, c)] { startEdit(id); });
    row->addWidget(fix);
    row->addStretch(1);
    conflict_rows_->addLayout(row);
  }
  if (conflicts_.size() > kConflictRowsShown)
    conflict_rows_->addWidget(muted(QStringLiteral("외 %1건 · 표의 ⚠ 행").arg(conflicts_.size() - kConflictRowsShown),
                                    QStringLiteral("S15-03-more"), m::kTextSm, conflict_band_));
}

void ShortcutsPage::refreshEdit() {
  for (QPushButton* b : std::as_const(edit_buttons_)) {
    dropWidget(b);
  }
  edit_buttons_.clear();
  edit_band_->setVisible(!edit_.isEmpty());
  if (edit_.isEmpty()) return;
  edit_name_->setText(actionName(edit_));
  const QList<EditOption> opts = editOptions();
  for (int i = 0; i < opts.size(); ++i) {
    QPushButton* b = smallButton(opts[i].label, QStringLiteral("S15-02-opt-%1").arg(i), edit_band_);
    b->setProperty("on", opts[i].on);
    if (opts[i].conflict) b->setIcon(QIcon(warnIcon(QStringLiteral("rect"), b)));
    connect(b, &QPushButton::clicked, this, [this, i] { pickOption(i); });
    edit_opts_->addWidget(b);
    edit_buttons_ << b;
  }
}

void ShortcutsPage::refreshTable() {
  QSet<QString> bad;
  for (const KeyConflict& c : std::as_const(conflicts_)) bad << c.a << c.b;
  auto& tm = ui::ThemeManager::instance();
  int key_width = 0;
  for (int r = 0; r < row_ids_.size(); ++r) {
    const QString& id = row_ids_[r];
    const bool is_bad = bad.contains(id), editing = id == edit_;
    const QColor bg = is_bad ? tm.color(u"bb") : editing ? tm.color(u"sel") : QColor(Qt::transparent);
    for (int c = 0; c < 4; ++c)
      if (QTableWidgetItem* it = table_->item(r, c)) {
        it->setBackground(bg);
        it->setForeground(tm.color(c == 0 ? u"tx3" : c == 3 ? u"tx4" : u"tx"));
      }
    QPushButton* b = key_buttons_.value(id);
    if (!b) continue;
    const QKeySequence k = draft_.value(id);
    const QString text = keyLabel(k) + (isStepwise(k) ? QStringLiteral(" · 단계별") : QString());
    b->setText(text);
    b->setIcon(is_bad ? QIcon(warnIcon(QStringLiteral("rect"), b)) : QIcon());
    b->setAccessibleName(QStringLiteral("%1 키 %2%3 — 바꾸기").arg(actionName(id), keyLabel(k), is_bad ? QStringLiteral(" 충돌") : QString()));
    b->setToolTip(QStringLiteral("눌러서 키 바꾸기"));
    b->setProperty("keyState", is_bad ? QStringLiteral("conflict") : editing ? QStringLiteral("editing") : QStringLiteral("normal"));
    ui::kit::repolish(b);
    // QSS 안쪽 여백이 있는 단추의 sizeHint 는 아이콘 폭을 빼먹는다 — 아이콘 칸을 더한다
    const int w = b->sizeHint().width() + (is_bad ? m::kIconXs + m::kSpaceXs : 0);
    b->setMinimumWidth(w);
    key_width = std::max(key_width, w);
  }
  // 키 칸은 칸 위젯(단추)이라 내용 맞춤이 단추를 모른다 — 가장 넓은 단추 + 좌우 여백
  table_->setColumnWidth(2, std::max(key_width + 2 * (m::kSpaceMd + 2), kKeyColumnMin));
  const QStringList names = scopeFilterNames();
  for (int i = 0; i < scope_buttons_.size(); ++i) {
    scope_buttons_[i]->setProperty("on", names[i] == filter_);
    ui::kit::repolish(scope_buttons_[i]);
  }
}

void ShortcutsPage::refreshPreview() {
  PaletteSources src = sources_;
  src.actions.clear();
  for (const ActionDef& d : defs_) {
    if (d.id == QLatin1String("app.palette")) continue;
    PaletteSources::Action a{d.id, d.name, d.scope, draft_.value(d.id), true};
    if (deps_.actions)
      if (QAction* qa = deps_.actions->action(d.id)) a.enabled = qa->isEnabled();
    src.actions << a;
  }
  src.tabs.clear();
  src.grid_cameras.clear();
  if (deps_.model) {
    const layout::Layout& l = deps_.model->layout();
    for (size_t i = 0; i < l.tabs.size(); ++i) {
      const layout::Tab& t = l.tabs[i];
      PaletteSources::Tab tab{qs(t.id), qs(t.name), t.in_rotation, t.dwell_s, {}};
      if (i < 9) tab.key = draft_.value(QStringLiteral("tab.goto.%1").arg(i + 1));
      src.tabs << tab;
      if (t.id == l.active_tab)
        for (const layout::Cell& c : t.grid.cells)
          if (c.camera) src.grid_cameras << qs(*c.camera);
    }
  }
  src.now = now_.isValid() ? now_ : QDateTime::currentDateTime();
  preview_->setSources(src);
}

// ---------------------------------------------------------------- 기본값 · 저장

void ShortcutsPage::askReset() {
  if (changedCount() == 0) return;
  reset_asked_ = true;
  refreshStatus();
}

void ShortcutsPage::cancelReset() {
  reset_asked_ = false;
  refreshStatus();
}

void ShortcutsPage::doReset() {
  if (!reset_asked_) return;
  const QHash<QString, QKeySequence> before = draft_;
  for (const ActionDef& d : std::as_const(defs_)) draft_[d.id] = d.default_key;
  reset_asked_ = false;
  edit_.clear();
  setSaveState(dirty() ? SaveState::Dirty : SaveState::Clean);
  QPointer<ShortcutsPage> self(this);
  ui::kit::Toast::post(window(), QStringLiteral("바꾼 키를 기본값으로 되돌림 · 저장해야 적용됨"), [self, before] {
    if (!self) return;
    self->draft_ = before;
    self->setSaveState(self->dirty() ? SaveState::Dirty : SaveState::Clean);
  });
}

void ShortcutsPage::setSaveState(SaveState s) {
  save_state_ = s;
  if (s != SaveState::Saving) save_timer_.stop();
  refresh();
}

void ShortcutsPage::save() {
  if (!deps_.actions || !conflicts_.isEmpty() || save_state_ == SaveState::Saving || defs_.isEmpty()) return;
  edit_.clear();
  reset_asked_ = false;
  applying_ = true;
  deps_.actions->applyUserOverrides(overridesFrom(defs_, draft_));
  if (deps_.model && deps_.model->layout().shortcuts != deps_.actions->userOverrides())
    deps_.model->setShortcuts(deps_.actions->userOverrides());
  applying_ = false;
  applied_ = keysOf(deps_.actions, defs_);
  draft_ = applied_;  // 레지스트리가 받아들인 그대로(위계 검사를 통과했으므로 같다)
  if (!deps_.sync) {
    saved_at_ = nowHm();
    server_base_ = deps_.actions->userOverrides();
    return setSaveState(SaveState::Saved);
  }
  deps_.sync->flush();
  save_timer_.start();
  setSaveState(SaveState::Saving);
  if (!deps_.sync->dirty()) onSynced();
}

void ShortcutsPage::onSynced() {
  if (!deps_.sync || deps_.sync->dirty()) return;
  if (save_state_ != SaveState::Saving && save_state_ != SaveState::Failed && save_state_ != SaveState::Switching) return;
  saved_at_ = nowHm();
  if (deps_.actions) server_base_ = deps_.actions->userOverrides();
  setSaveState(SaveState::Saved);
}

void ShortcutsPage::retrySave() {
  if (!deps_.sync) return;
  deps_.sync->flush();
  save_timer_.start();
  setSaveState(SaveState::Saving);
  if (!deps_.sync->dirty()) onSynced();
}

void ShortcutsPage::discard() {
  if (!deps_.actions) return;
  applying_ = true;
  deps_.actions->applyUserOverrides(server_base_);
  if (deps_.model && deps_.model->layout().shortcuts != server_base_) deps_.model->setShortcuts(server_base_);
  applying_ = false;
  applied_ = draft_ = keysOf(deps_.actions, defs_);
  setSaveState(SaveState::Clean);
}

QDialog* ShortcutsPage::showSummary() {
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S15-02-summary"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setWindowTitle(QStringLiteral("단축키 인쇄용 요약"));
  dlg->resize(560, 640);
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(20, 20, 20, 20);
  auto* text = new QTextBrowser(dlg);
  text->setObjectName(QStringLiteral("S15-02-summary-text"));
  const QString html = summaryHtml(defs_, draft_);
  text->setHtml(html);
  col->addWidget(text, 1);
  auto* row = new QHBoxLayout;
  row->addStretch(1);
  auto* copy = ui::kit::secondaryButton(QStringLiteral("복사"), dlg);
  copy->setObjectName(QStringLiteral("S15-02-summary-copy"));
  connect(copy, &QPushButton::clicked, dlg, [text] { QApplication::clipboard()->setText(text->toPlainText()); });
  row->addWidget(copy);
  auto* close = ui::kit::primaryButton(QStringLiteral("닫기"), dlg);
  close->setObjectName(QStringLiteral("S15-02-summary-close"));
  connect(close, &QPushButton::clicked, dlg, &QDialog::accept);
  row->addWidget(close);
  col->addLayout(row);
  dlg->show();
  return dlg;
}

// ---------------------------------------------------------------- 팔레트 미리보기

void ShortcutsPage::setNow(const QDateTime& now) {
  now_ = now;
  refreshPreview();
}

void ShortcutsPage::reloadSources() {
  if (!deps_.rest) return;
  const int gen = ++fetch_generation_;
  preview_->setSourceState(QStringLiteral("loading"), QStringLiteral("카메라 불러오는 중…"));
  struct Acc {
    json cameras, groups, regions;
    bool cameras_ok = false;
    int left = 3;
  };
  auto acc = std::make_shared<Acc>();
  QPointer<ShortcutsPage> self(this);
  auto done = [self, gen, acc] {
    if (!self || gen != self->fetch_generation_ || --acc->left > 0) return;
    // 지역 경로(바깥 › 안)
    QHash<QString, QPair<QString, QString>> regions;  // id → (parent, name)
    if (acc->regions.is_array())
      for (const json& r : acc->regions) regions.insert(jstr(r, "id"), {jstr(r, "parent_id"), jstr(r, "name")});
    auto pathOf = [&](QString id) {
      QStringList names;
      for (int guard = 0; !id.isEmpty() && regions.contains(id) && guard < 16; ++guard) {
        names.prepend(regions[id].second);
        id = regions[id].first;
      }
      return names.join(QStringLiteral(" › "));
    };
    self->sources_.cameras.clear();
    self->sources_.groups.clear();
    if (acc->cameras.is_array())
      for (const json& c : acc->cameras) {
        const QString id = jstr(c, "id");
        if (id.isEmpty()) continue;
        QString address = jstr(c, "ip");
        if (address.isEmpty()) address = jstr(c, "host");
        self->sources_.cameras.push_back({id, jstr(c, "name").isEmpty() ? id : jstr(c, "name"), address, pathOf(jstr(c, "region_id"))});
      }
    if (acc->groups.is_array())
      for (const json& g : acc->groups) {
        QStringList members;
        if (g.contains("members") && g.at("members").is_array())
          for (const json& mbr : g.at("members"))
            if (mbr.is_string()) members << qs(mbr.get<std::string>());
        self->sources_.groups.push_back({jstr(g, "id"), jstr(g, "name"), members});
      }
    if (acc->cameras_ok)
      self->preview_->setSourceState({}, {});
    else
      self->preview_->setSourceState(QStringLiteral("error"), QStringLiteral("✕ 카메라 목록을 받지 못함"));
    // 마지막 예시를 첫 카메라 이름으로(데이터에 맞는 예시)
    QStringList ex = self->preview_->examples();
    if (!self->sources_.cameras.isEmpty() && ex.size() >= 4) {
      const int keep = self->preview_->currentExample();
      ex[3] = self->sources_.cameras.front().name;
      self->preview_->setExamples(ex);
      if (keep >= 0) self->preview_->pickExample(keep);
    }
    self->refreshPreview();
  };
  deps_.rest->get(QStringLiteral("/api/v1/cameras"), [acc, done](net::ApiResult r) {
    acc->cameras_ok = r.ok && r.body.is_array();
    if (acc->cameras_ok) acc->cameras = r.body;
    done();
  });
  deps_.rest->get(QStringLiteral("/api/v1/groups"), [acc, done](net::ApiResult r) {
    if (r.ok) acc->groups = r.body;
    done();
  });
  deps_.rest->get(QStringLiteral("/api/v1/regions"), [acc, done](net::ApiResult r) {
    if (r.ok) acc->regions = r.body;
    done();
  });
}

// 범위 밖(비활성) 동작은 QAction::trigger 가 무시한다
void ShortcutsPage::activateEntry(const PaletteEntry& e) {
  if (e.kind == PaletteEntry::Kind::Action) {
    if (QAction* a = deps_.actions ? deps_.actions->action(e.id) : nullptr) a->trigger();
    return;
  }
  if (e.kind == PaletteEntry::Kind::Tab) return emit tabChosen(e.id);
  const auto [id, args] = paletteIntent(e);
  if (!id.isEmpty()) emit intentRequested(id, args);
}

}  // namespace nvr::client::screens::shortcuts
