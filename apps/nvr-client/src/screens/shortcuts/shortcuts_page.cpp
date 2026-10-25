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
#include <QIconEngine>
#include <QInputDevice>
#include <QKeyEvent>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSet>
#include <QPainter>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QSvgRenderer>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTimeZone>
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
constexpr int kTableRow = 28;  // 디자인 시스템 표 "행 28"(두 문서가 다르면 디자인 시스템 값)
constexpr int kCellPad = 10;
constexpr int kKeyColumnMin = 120;
constexpr int kSaveTimeoutMs = 8000;
constexpr int kTitleText = m::kTextMd;  // 머리 "단축키"

// 와이어프레임의 인쇄 아이콘(Phosphor printer, Regular) — res/icons 에 아직 없어 이 화면에서 그린다(공용 아이콘 추가 요청).
constexpr char kPrinterSvg[] =
    "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 256 256\"><path fill=\"currentColor\" d=\"M214.67,72H200V40a8,8,"
    "0,0,0-8-8H64a8,8,0,0,0-8,8V72H41.33C27.36,72,16,82.77,16,96v80a8,8,0,0,0,8,8H56v32a8,8,0,0,0,8,8H192a8,8,0,0,0,8-8V184h32a8,"
    "8,0,0,0,8-8V96C240,82.77,228.64,72,214.67,72ZM72,48H184V72H72ZM184,208H72V160H184Zm40-40H200V152a8,8,0,0,0-8-8H64a8,8,0,0,"
    "0-8,8v16H32V96c0-4.41,4.19-8,9.33-8H214.67c5.14,0,9.33,3.59,9.33,8Zm-24-52a12,12,0,1,1-12-12A12,12,0,0,1,200,116Z\"/></svg>";

// 테마를 따르는 인쇄 아이콘(기본 tx2 · hover tx · 꺼짐 45%) — ui::themedIcon 과 같은 색 규칙
class PrinterIconEngine : public QIconEngine {
 public:
  void paint(QPainter* p, const QRect& rect, QIcon::Mode mode, QIcon::State) override {
    const int px = std::min(rect.width(), rect.height());
    p->drawPixmap(QRect(rect.x() + (rect.width() - px) / 2, rect.y() + (rect.height() - px) / 2, px, px),
                  render(px, mode, p->device()->devicePixelRatioF()));
  }
  QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override { return scaledPixmap(size, mode, state, 1.0); }
  QPixmap scaledPixmap(const QSize& size, QIcon::Mode mode, QIcon::State, qreal scale) override {
    return render(std::min(size.width(), size.height()), mode, scale);
  }
  QIconEngine* clone() const override { return new PrinterIconEngine; }
  QString key() const override { return QStringLiteral("nvr-s15-printer"); }

 private:
  static QPixmap render(int px, QIcon::Mode mode, qreal dpr) {
    if (px <= 0) return {};
    const auto& tm = ui::ThemeManager::instance();
    QColor c = mode == QIcon::Active ? tm.color(u"tx") : tm.color(u"tx2");
    QByteArray svg(kPrinterSvg);
    svg.replace("currentColor", c.name(QColor::HexRgb).toLatin1());
    QPixmap pm(QSize(px, px) * dpr);
    pm.fill(Qt::transparent);
    QPainter painter(&pm);
    if (mode == QIcon::Disabled) painter.setOpacity(ui::kDisabledOpacity);
    QSvgRenderer(svg).render(&painter, QRectF(0, 0, px * dpr, px * dpr));
    painter.end();
    pm.setDevicePixelRatio(dpr);
    return pm;
  }
};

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
  if (!deps_.devices) own_probe_ = systemInputProbe();
  probe_ = deps_.devices ? deps_.devices : own_probe_.get();
  device_timer_.setInterval(JoystickInput::kIdlePollMs);
  connect(&device_timer_, &QTimer::timeout, this, &ShortcutsPage::refreshDevices);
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
    setSaveState(SaveState::Failed);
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
  // 빈 상태의 다음 행동 = 레지스트리를 다시 읽는다(화면 모듈이 그 사이 동작을 등록했을 수 있다)
  connect(state_, &ui::kit::ScreenState::actionRequested, this, &ShortcutsPage::loadFromRegistry);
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
    connect(deps_.session, &net::SessionManager::stateChanged, this,
            [this](net::SessionManager::State s) { onSessionState(int(s)); });
  if (deps_.model) {
    connect(deps_.model, &layout::LayoutModel::tabsChanged, this, &ShortcutsPage::refreshPreview);
    connect(deps_.model, &layout::LayoutModel::activeTabChanged, this, &ShortcutsPage::refreshPreview);
  }
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &ShortcutsPage::refresh);

  // 예시 검색어 = 와이어프레임 qdefs: 카메라 + 재생 · 시각 표현 · 낱말(동작 + 탭) · 카메라 이름(권한이 없으면 결과 없음)
  preview_->setExamples({QStringLiteral("주차 재생"), QStringLiteral("어제 14:30"), QStringLiteral("순환"), QStringLiteral("정문 PTZ-09")});
  loadFromRegistry();
  reloadSources();
  preview_->pickExample(0);
  if (deps_.session && deps_.session->state() == net::SessionManager::State::Reconnecting) onSessionState(int(deps_.session->state()));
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
                     "받습니다. CCTV 키보드를 읽는 길은 아직 없어 '연결 안 됨' 으로 보입니다."),
      head));
  col->addWidget(head);

  // 마우스 = 운영체제 입력 장치 목록, 조이스틱 = winmm(input_devices.h). 보이는 동안 2초마다 다시 본다(꽂고 빼기).
  const QList<DeviceRow> devs = deviceRows(*probe_);
  auto* list = new QWidget(box);
  auto* lcol = new QVBoxLayout(list);
  lcol->setContentsMargins(m::kSpaceLg, m::kSpaceXs, m::kSpaceLg, m::kSpaceLg);
  lcol->setSpacing(0);
  int i = 0;
  for (const DeviceRow& d : devs) {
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
    device_status_ << st;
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
  // 서버 전환 중 아이콘(arrows-clockwise · evt) — 상태 기호는 글리프 대신 아이콘
  status_icon_ = new QLabel(bar);
  status_icon_->setObjectName(QStringLiteral("S15-02-status-icon"));
  status_icon_->hide();
  row->addWidget(status_icon_);
  status_ =label({}, QStringLiteral("S15-02-status"), m::kTextSm, QFont::Normal, bar);
  row->addWidget(status_);
  print_ = ui::kit::iconButton(QStringLiteral("list"), QStringLiteral("인쇄용 요약"), bar);
  print_->setObjectName(QStringLiteral("S15-02-print"));
  print_->setIcon(QIcon(new PrinterIconEngine));
  print_->setProperty("iconName", QStringLiteral("printer"));  // "icon" 은 QToolButton 의 QIcon 속성이라 쓰지 않는다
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
  edit_hint_ = muted(QStringLiteral("키를 누르세요 · 또는 고르기"), QStringLiteral("S15-02-edit-hint"), m::kTextSm, edit_band_);
  erow->addWidget(edit_hint_);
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
    // 와이어프레임 sb.pick — 9개 모두 scope = v. 레지스트리에 없는 범위(그리드 편집 · 설정)는 빈 표 + 안내.
    if (i > 0 && !scopeFromName(names[i])) b->setToolTip(QStringLiteral("%1 범위의 동작은 아직 등록되지 않음").arg(names[i]));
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
  // 범위 · 키 · id 는 내용 폭(id 는 mono tx4 로 다 보인다), 남는 폭은 동작 이름이 갖는다(좁으면 이름이 말줄임 + 툴팁).
  h->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  h->setSectionResizeMode(1, QHeaderView::Stretch);
  h->setSectionResizeMode(2, QHeaderView::Interactive);
  h->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  table_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  table_->setTextElideMode(Qt::ElideRight);
  h->setMinimumSectionSize(m::kSpaceXl * 4);
  col->addWidget(table_, 1);
  table_empty_ = muted({}, QStringLiteral("S15-02-empty"), m::kTextBody, right);
  table_empty_->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
  table_empty_->setContentsMargins(m::kSpaceLg, m::kSpaceXl, m::kSpaceLg, m::kSpaceXl);
  table_empty_->setWordWrap(true);
  table_empty_->hide();
  col->addWidget(table_empty_);
  return right;
}

// ---------------------------------------------------------------- 초안

void ShortcutsPage::loadFromRegistry() {
  defs_ = deps_.actions ? deps_.actions->all() : QList<ActionDef>{};
  const QList<Scope> order = scopeOrder();
  std::stable_sort(defs_.begin(), defs_.end(),
                   [&](const ActionDef& a, const ActionDef& b) { return order.indexOf(a.scope) < order.indexOf(b.scope); });
  entries_ = keymapEntries(defs_);
  // 범위가 바뀌어 동작이 켜지거나 꺼지면 팔레트의 흐림(범위 밖)도 따른다 — 한 번에 여럿이 바뀌므로 묶어서 한 번
  if (deps_.actions)
    for (const ActionDef& d : std::as_const(defs_))
      if (QAction* qa = deps_.actions->action(d.id))
        connect(qa, &QAction::enabledChanged, this, &ShortcutsPage::schedulePreview, Qt::UniqueConnection);
  applied_ = draft_ = keysOf(deps_.actions, defs_);
  if (deps_.actions) server_base_ = deps_.actions->userOverrides();
  if (!edit_.isEmpty() && !findEntry(entries_, edit_)) edit_.clear();
  if (defs_.isEmpty())
    state_->showEmpty(QStringLiteral("등록된 동작이 없습니다"),
                      QStringLiteral("화면 모듈이 아직 동작을 등록하지 않았습니다. 로그인을 마친 뒤 다시 불러오세요."),
                      QStringLiteral("다시 불러오기"));
  else
    state_->showReady();
  rebuildTable();
  refresh();
}

void ShortcutsPage::setDraftKey(const QString& id, const QKeySequence& key) {
  if (switching_ || !draft_.contains(id) || draft_.value(id) == key) return;
  draft_[id] = key;
  setSaveState(dirty() ? SaveState::Dirty : SaveState::Clean);
}

void ShortcutsPage::setEntryKeys(const QString& entry_id, const QList<QKeySequence>& keys) {
  const KeymapEntry* e = findEntry(entries_, entry_id);
  if (switching_ || !e || keys.size() != e->members.size()) return;
  bool changed = false;
  for (qsizetype i = 0; i < keys.size(); ++i)
    if (draft_.value(e->members[i]) != keys[i]) {
      draft_[e->members[i]] = keys[i];
      changed = true;
    }
  if (changed) setSaveState(dirty() ? SaveState::Dirty : SaveState::Clean);
}

int ShortcutsPage::changedCount() const { return changedEntryCount(entries_, defs_, draft_); }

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

QString ShortcutsPage::entryName(const QString& entry_id) const {
  const KeymapEntry* e = findEntry(entries_, entry_id);
  return e ? e->name : entry_id;
}

QString ShortcutsPage::scopeLabel(const QString& entry_id) const {
  const KeymapEntry* e = findEntry(entries_, entry_id);
  return e ? actions::scopeName(e->scope) + QStringLiteral(" · ") + e->name : entry_id;
}

// ---------------------------------------------------------------- 키 바꾸기

void ShortcutsPage::startEdit(const QString& id) {
  if (switching_) return;
  const QString entry = entryIdOf(entries_, id);
  if (entry.isEmpty()) return;
  edit_ = entry;
  reset_asked_ = false;
  refresh();
  edit_band_->setFocus(Qt::OtherFocusReason);
}

void ShortcutsPage::stopEdit() {
  if (edit_.isEmpty()) return;
  const QString was = edit_;
  edit_.clear();
  refresh();
  if (QPushButton* b = key_buttons_.value(was); b && b->isVisible()) b->setFocus(Qt::OtherFocusReason);
}

QList<ShortcutsPage::EditOption> ShortcutsPage::editOptions() const {
  QList<EditOption> out;
  const KeymapEntry* e = findEntry(entries_, edit_);
  if (!e) return out;
  const QList<QKeySequence> cur = entryKeys(*e, draft_);
  auto add = [&](const QList<QKeySequence>& keys, const QString& text) {
    if (std::any_of(out.begin(), out.end(), [&](const EditOption& o) { return o.keys == keys; })) return;
    EditOption o;
    o.keys = keys;
    o.conflict = !entryConflictsFor(entries_, draft_, e->id, keys).isEmpty();
    o.on = keys == cur;
    o.label = text + (o.conflict ? QStringLiteral(" · 충돌") : QString());
    out << o;
  };
  // 기본 → 설계한 대안 키(와이어프레임 opts) → 지금 키(눌러서 바꾼 것) → 키 없음
  for (const KeyChoice& c : keyChoices(*e, defs_))
    add(c.keys, entryKeyLabel(c.keys) + (c.is_default ? QStringLiteral(" · 기본") : QString()));
  const bool none = std::all_of(cur.begin(), cur.end(), [](const QKeySequence& k) { return k.isEmpty(); });
  if (!none) add(cur, entryKeyLabel(cur));
  add(QList<QKeySequence>(e->members.size()), keyLabel({}));
  return out;
}

void ShortcutsPage::pickOption(int index) {
  const QList<EditOption> opts = editOptions();
  if (index < 0 || index >= opts.size()) return;
  setEntryKeys(edit_, opts[index].keys);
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
      // 줄 단위: 하나짜리 줄은 그 키, 숫자 묶음은 같은 수식 키 + 1…n(또는 "그 키 다음 숫자"). 그 밖의 묶음은 고르기만.
      if (const KeymapEntry* e = findEntry(entries_, edit_))
        if (const auto keys = keysFromPress(*e, defs_, QKeyCombination(mods, Qt::Key(key)))) {
          setEntryKeys(edit_, *keys);
          refresh();
        }
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

void ShortcutsPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (deps_.actions && deps_.actions->all().size() != defs_.size() && !dirty()) loadFromRegistry();
  refreshDevices();
  device_timer_.start();
}

void ShortcutsPage::hideEvent(QHideEvent* event) {
  QWidget::hideEvent(event);
  device_timer_.stop();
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
  QList<const KeymapEntry*> rows;
  for (const KeymapEntry& e : entries_)
    if (filter_ == scopeFilterNames().front() || (only && e.scope == *only)) rows << &e;
  table_->setRowCount(int(rows.size()));
  for (int r = 0; r < rows.size(); ++r) {
    const KeymapEntry& d = *rows[r];
    row_ids_ << d.id;
    auto* path = new QTableWidgetItem(scopePath(d.scope));
    path->setFont(ui::uiFont(m::kTextSm));
    table_->setItem(r, 0, path);
    auto* name = new QTableWidgetItem(d.name);
    name->setFont(ui::uiFont(m::kTextBody));
    name->setToolTip(d.isGroup() ? d.name + QStringLiteral(" — ") + d.members.join(QStringLiteral(" · ")) : d.name);
    table_->setItem(r, 1, name);
    table_->setItem(r, 2, new QTableWidgetItem);
    auto* id = new QTableWidgetItem(d.id);
    id->setFont(keyFont(m::kTextXs));
    id->setToolTip(d.isGroup() ? d.members.join(u'\n') : d.id);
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
  // 고른 범위에 줄이 없으면 머리줄만 남기고 안내(레지스트리에 없는 범위면 설계의 동작을 함께 적는다)
  const bool empty = rows.isEmpty();
  table_empty_->setVisible(empty);
  table_->setMaximumHeight(empty ? table_->horizontalHeader()->sizeHint().height() + 2 * table_->frameWidth() : QWIDGETSIZE_MAX);
  if (empty) {
    QStringList planned;
    for (const DesignRow& d : designKeymap())
      if (d.scope == filter_) planned << d.name + QStringLiteral(" ") + entryKeyLabel(d.keys);
    table_empty_->setText(planned.isEmpty() || only
                              ? QStringLiteral("이 범위에 등록된 동작 없음")
                              : QStringLiteral("이 범위에 등록된 동작 없음 — 설계: %1").arg(planned.join(QStringLiteral(" · "))));
  }
}

// ---------------------------------------------------------------- 그리기

void ShortcutsPage::refresh() {
  conflicts_ = findEntryConflicts(entries_, draft_);
  refreshStatus();
  refreshConflicts();
  refreshEdit();
  refreshTable();
  refreshPreview();
}

void ShortcutsPage::refreshStatus() {
  const int changed = changedCount();
  count_->setText(QStringLiteral("동작 %1 · 바꾼 키 %2").arg(entries_.size()).arg(changed));
  count_->setProperty("actions", int(entries_.size()));
  count_->setProperty("changed", changed);
  const bool has_conflicts = !conflicts_.isEmpty();
  // 와이어프레임: saved ? "✓ 저장됨 HH:MM" : conflicts ? "저장 안 됨" : "저장 전"
  QString text, tone = QStringLiteral("muted");
  switch (save_state_) {
    case SaveState::Clean:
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
      text = resend_after_switch_ ? QStringLiteral("서버 전환 중 · 변경 잠김 · 전환 뒤 다시 보냄")
                                  : QStringLiteral("서버 전환 중 · 변경 잠김");
      tone = QStringLiteral("warn");
      break;
  }
  status_->setText(text);
  status_->setProperty("tone", tone);
  status_->setProperty("saveState", saveStateId(save_state_));
  ui::kit::repolish(status_);
  status_icon_->setVisible(save_state_ == SaveState::Switching);
  if (save_state_ == SaveState::Switching)
    status_icon_->setPixmap(ui::iconPixmap(QStringLiteral("arrows-clockwise"), m::kIconXs,
                                           ui::ThemeManager::instance().color(u"evt"), status_icon_->devicePixelRatioF()));
  print_->update();  // 테마가 바뀌면 인쇄 아이콘 색도

  const QString locked_tip = QStringLiteral("서버 전환 중 — 전환이 끝나면 바꿀 수 있음");
  reset_->setEnabled(changed > 0 && save_state_ != SaveState::Saving && !switching_);
  reset_->setToolTip(switching_ ? locked_tip
                     : changed > 0 ? QStringLiteral("바꾼 키를 모두 기본값으로")
                                   : QStringLiteral("바꾼 키가 없음"));
  save_->setEnabled(!has_conflicts && save_state_ != SaveState::Saving && !defs_.isEmpty() && !switching_);
  save_->setToolTip(switching_       ? locked_tip
                    : has_conflicts ? QStringLiteral("충돌을 먼저 풀어야 저장할 수 있음")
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
  // 와이어프레임 sc-for: 충돌마다 한 줄 + [바꾸기](줄이 많아도 자르지 않는다)
  for (int i = 0; i < conflicts_.size(); ++i) {
    const EntryConflict& c = conflicts_[i];
    auto* row = new QHBoxLayout;
    row->setSpacing(m::kSpaceMd);
    QLabel* key = label(conflictKeyLabel(c.keys), QStringLiteral("S15-03-key-%1").arg(i), m::kTextXs, QFont::Normal, conflict_band_);
    key->setFont(keyFont(m::kTextXs));
    key->setProperty("kbd", QStringLiteral("bad"));
    row->addWidget(key);
    row->addWidget(label(scopeLabel(c.a), QStringLiteral("S15-03-a-%1").arg(i), m::kTextBody, QFont::Normal, conflict_band_));
    row->addWidget(muted(QStringLiteral("↔"), QStringLiteral("S15-03-arrow-%1").arg(i), m::kTextBody, conflict_band_));
    row->addWidget(label(scopeLabel(c.b), QStringLiteral("S15-03-b-%1").arg(i), m::kTextBody, QFont::Normal, conflict_band_));
    QPushButton* fix = smallButton(QStringLiteral("바꾸기"), QStringLiteral("S15-03-fix-%1").arg(i), conflict_band_);
    const QString target = deeperEntry(entries_, c);
    fix->setToolTip(switching_ ? QStringLiteral("서버 전환 중 — 전환이 끝나면 바꿀 수 있음")
                               : QStringLiteral("%1 의 키 바꾸기").arg(entryName(target)));
    fix->setEnabled(!switching_);
    fix->setProperty("target", target);
    connect(fix, &QPushButton::clicked, this, [this, target] { startEdit(target); });
    row->addWidget(fix);
    row->addStretch(1);
    conflict_rows_->addLayout(row);
  }
}

void ShortcutsPage::refreshEdit() {
  for (QPushButton* b : std::as_const(edit_buttons_)) {
    dropWidget(b);
  }
  edit_buttons_.clear();
  edit_band_->setVisible(!edit_.isEmpty());
  if (edit_.isEmpty()) return;
  edit_name_->setText(entryName(edit_));
  const KeymapEntry* entry = findEntry(entries_, edit_);
  edit_hint_->setText(entry && !acceptsKeyPress(*entry, defs_) ? QStringLiteral("묶음 키 · 고르기")
                                                               : QStringLiteral("키를 누르세요 · 또는 고르기"));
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
  for (const EntryConflict& c : std::as_const(conflicts_)) bad << c.a << c.b;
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
    const KeymapEntry* e = findEntry(entries_, id);
    if (!b || !e) continue;
    const QList<QKeySequence> keys = entryKeys(*e, draft_);
    const QString key_text = entryKeyLabel(keys);
    const bool stepwise = keys.size() == 1 && isStepwise(keys.front());
    b->setText(key_text + (stepwise ? QStringLiteral(" · 단계별") : QString()));
    b->setIcon(is_bad ? QIcon(warnIcon(QStringLiteral("rect"), b)) : QIcon());
    b->setAccessibleName(QStringLiteral("%1 키 %2%3 — 바꾸기").arg(e->name, key_text, is_bad ? QStringLiteral(" 충돌") : QString()));
    b->setEnabled(!switching_);
    b->setToolTip(switching_ ? QStringLiteral("서버 전환 중 — 전환이 끝나면 바꿀 수 있음") : QStringLiteral("눌러서 키 바꾸기"));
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

void ShortcutsPage::schedulePreview() {
  if (preview_pending_) return;
  preview_pending_ = true;
  QTimer::singleShot(0, this, [this] {
    preview_pending_ = false;
    refreshPreview();
  });
}

void ShortcutsPage::refreshPreview() {
  PaletteSources src = sources_;
  src.actions.clear();
  for (const ActionDef& d : defs_) {
    if (d.id == QLatin1String("app.palette")) continue;
    PaletteSources::Action a{d.id, displayName(d), d.scope, draft_.value(d.id), true};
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
  if (switching_ || changedCount() == 0) return;
  reset_asked_ = true;
  refreshStatus();
}

void ShortcutsPage::cancelReset() {
  reset_asked_ = false;
  refreshStatus();
}

void ShortcutsPage::doReset() {
  if (!reset_asked_ || switching_) return;
  const QHash<QString, QKeySequence> before = draft_;
  for (const ActionDef& d : std::as_const(defs_)) draft_[d.id] = d.default_key;
  reset_asked_ = false;
  edit_.clear();
  setSaveState(dirty() ? SaveState::Dirty : SaveState::Clean);
  QPointer<ShortcutsPage> self(this);
  ui::kit::Toast::post(window(), QStringLiteral("바꾼 키를 기본값으로 되돌림 · 저장해야 적용됨"), [self, before] {
    if (!self || self->switching_) return;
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
  if (switching_ || !deps_.actions || !conflicts_.isEmpty() || save_state_ == SaveState::Saving || defs_.isEmpty()) return;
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
  if (switching_) {
    // 전환 중에 동기화가 끝났다(LayoutSync 가 스스로 보냄) — 다시 보낼 것이 없다. 잠금은 전환이 끝날 때 푼다.
    if (!resend_after_switch_) return;
    resend_after_switch_ = false;
    before_switch_ = SaveState::Saved;
    saved_at_ = nowHm();
    if (deps_.actions) server_base_ = deps_.actions->userOverrides();
    return refresh();
  }
  if (save_state_ != SaveState::Saving && save_state_ != SaveState::Failed) return;
  saved_at_ = nowHm();
  if (deps_.actions) server_base_ = deps_.actions->userOverrides();
  setSaveState(SaveState::Saved);
}

// 서버 전환(공통 규칙): Reconnecting 이 되면 변경을 잠그고(바꾸기 띠 · 확인 띠를 닫는다), 못 올린 저장은 기억한다.
// 다시 Online 이 되면 잠금을 풀고 그 저장을 다시 보낸다. LoggedOut 이면 잠금만 푼다.
void ShortcutsPage::onSessionState(int state) {
  using S = net::SessionManager::State;
  const auto s = S(state);
  if (s == S::Reconnecting) {
    if (switching_) return;
    before_switch_ = save_state_;
    resend_after_switch_ = save_state_ == SaveState::Saving || save_state_ == SaveState::Failed;
    switching_ = true;
    edit_.clear();
    reset_asked_ = false;
    setSaveState(SaveState::Switching);
    return;
  }
  if (!switching_) return;
  switching_ = false;
  if (s == S::Online && resend_after_switch_) {
    resend_after_switch_ = false;
    save_state_ = SaveState::Failed;  // retrySave 는 Failed 에서 다시 보낸다
    retrySave();
  } else {
    resend_after_switch_ = false;
    setSaveState(before_switch_ == SaveState::Saved && !dirty() ? SaveState::Saved
                 : dirty()                                     ? SaveState::Dirty
                                                               : SaveState::Clean);
  }
  if (s == S::Online) reloadSources();  // 새 노드의 카메라 · 북마크
}

void ShortcutsPage::retrySave() {
  if (!deps_.sync || switching_) return;
  deps_.sync->flush();
  save_timer_.start();
  setSaveState(SaveState::Saving);
  if (!deps_.sync->dirty()) onSynced();
}

void ShortcutsPage::discard() {
  if (!deps_.actions || switching_) return;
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

void ShortcutsPage::setInputProbe(InputProbe* probe) {
  if (!probe && !own_probe_) own_probe_ = systemInputProbe();
  probe_ = probe ? probe : own_probe_.get();
  refreshDevices();
}

void ShortcutsPage::refreshDevices() {
  if (!probe_) return;
  const QList<DeviceRow> rows = deviceRows(*probe_);
  for (int i = 0; i < rows.size() && i < device_status_.size(); ++i) {
    QLabel* st = device_status_[i];
    st->setText(rows[i].status);
    st->setProperty("tone", rows[i].ok ? QStringLiteral("ok") : QStringLiteral("muted"));
    ui::kit::repolish(st);
  }
}

void ShortcutsPage::reloadSources() {
  if (!deps_.rest) return;
  const int gen = ++fetch_generation_;
  preview_->setSourceState(QStringLiteral("loading"), {});
  struct Acc {
    json cameras, groups, regions, bookmarks;
    bool cameras_ok = false;
    int left = 4;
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
    self->sources_.regions.clear();
    self->sources_.bookmarks.clear();
    QHash<QString, QStringList> in_region;  // 지역 id → 그 지역(과 아래 지역)의 카메라
    QHash<QString, QString> camera_names;
    if (acc->cameras.is_array())
      for (const json& c : acc->cameras) {
        const QString id = jstr(c, "id");
        if (id.isEmpty()) continue;
        QString address = jstr(c, "ip");
        if (address.isEmpty()) address = jstr(c, "host");
        const QString name = jstr(c, "name").isEmpty() ? id : jstr(c, "name");
        camera_names.insert(id, name);
        self->sources_.cameras.push_back({id, name, address, pathOf(jstr(c, "region_id"))});
        QString r = jstr(c, "region_id");
        for (int guard = 0; !r.isEmpty() && regions.contains(r) && guard < 16; ++guard) {
          in_region[r] << id;
          r = regions[r].first;
        }
      }
    // 지역 — 권한이 있는 카메라가 하나라도 든 지역만(서버가 권한 없는 카메라를 거른다)
    if (acc->regions.is_array())
      for (const json& r : acc->regions) {
        const QString id = jstr(r, "id");
        if (!id.isEmpty() && in_region.contains(id)) self->sources_.regions.push_back({id, pathOf(id), in_region.value(id)});
      }
    // 북마크 — 계약 GET /api/v1/bookmarks: {"bookmarks":[…]} 또는 배열. 필드는 camera(_id) · at_us(start_us) · name(title).
    const json* marks = acc->bookmarks.is_array() ? &acc->bookmarks
                        : acc->bookmarks.is_object() && acc->bookmarks.contains("bookmarks") ? &acc->bookmarks.at("bookmarks")
                                                                                              : nullptr;
    if (marks && marks->is_array())
      for (const json& b : *marks) {
        if (!b.is_object()) continue;
        const QString id = jstr(b, "id");
        QString camera = jstr(b, "camera");
        if (camera.isEmpty()) camera = jstr(b, "camera_id");
        QString title = jstr(b, "name");
        if (title.isEmpty()) title = jstr(b, "title");
        const char* at_key = b.contains("at_us") ? "at_us" : "start_us";
        const qint64 at_us = b.contains(at_key) && b.at(at_key).is_number_integer() ? b.at(at_key).get<qint64>() : 0;
        if (id.isEmpty() || camera.isEmpty() || at_us <= 0 || title.isEmpty()) continue;
        const QDateTime at = QDateTime::fromMSecsSinceEpoch(at_us / 1000, self->now_.isValid() ? self->now_.timeZone() : QTimeZone::systemTimeZone());
        self->sources_.bookmarks.push_back({id, title, camera, camera_names.value(camera), at});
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
  // 북마크가 없거나 서버에 아직 없으면(404) 북마크 무리만 빠진다
  deps_.rest->get(QStringLiteral("/api/v1/bookmarks"), [acc, done](net::ApiResult r) {
    if (r.ok) acc->bookmarks = r.body;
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
