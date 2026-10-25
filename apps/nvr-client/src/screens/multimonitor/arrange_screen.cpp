#include "screens/multimonitor/arrange_screen.h"

#include <algorithm>

#include <QAction>
#include <QDateTime>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QMainWindow>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QStandardItemModel>
#include <QVBoxLayout>

#include "actions/action_registry.h"
#include "common/json_util.h"
#include "layout/layout_model.h"
#include "layout/layout_sync.h"
#include "monitors/window_manager.h"
#include "screens/multimonitor/monitor_map.h"
#include "screens/multimonitor/window_actions.h"
#include "screens/screen_host.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/data_table.h"
#include "ui/kit/format_time.h"
#include "ui/kit/style.h"
#include "ui/main_window.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::multimonitor {

namespace m = ui::metrics;

namespace {

constexpr int kSideW = 360;
constexpr int kDetailLabelW = 70;
constexpr int kVisibleRows = 6;  // 창 목록이 이보다 길면 표 안에서 굴린다
constexpr int kIdentifySize = 240, kIdentifyPx = 160;
constexpr int kMapMaxH = 400;  // 모니터 배치도 높이(캔버스)

enum Column { ColWindow, ColContent, ColMonitor, ColMode, ColResult, ColCount };

QColor token(const char* name) { return ui::ThemeManager::instance().color(QString::fromLatin1(name)); }

QLabel* mutedLabel(const QString& text, QWidget* parent, int px = m::kTextSm) {
  auto* l = new QLabel(text, parent);
  l->setFont(ui::uiFont(px));
  ui::kit::setThemedStyle(l, QStringLiteral("QLabel { color: {{tx3}}; }"));
  return l;
}

QLabel* chip(const QString& id, QWidget* parent) {
  auto* l = new QLabel(parent);
  l->setObjectName(id);
  l->setFont(ui::uiFont(m::kTextXs));
  ui::kit::setThemedStyle(l, QStringLiteral("QLabel { color: {{tx2}}; border: 1px solid {{ln2}}; border-radius: 10px; padding: 1px 9px; }"));
  return l;
}

// 알림 줄(배경 · 아래 선 토큰을 받는다)
QWidget* strip(const QString& id, const char* bg, const char* line, QWidget* parent) {
  auto* w = new QWidget(parent);
  w->setObjectName(id);
  w->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(w, QStringLiteral("#%1 { background: {{%2}}; border-bottom: 1px solid {{%3}}; }")
                                 .arg(id, QLatin1StringView(bg), QLatin1StringView(line)));
  auto* box = new QHBoxLayout(w);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceSm + 1, m::kSpaceLg, m::kSpaceSm + 1);
  box->setSpacing(m::kSpaceMd + 2);
  w->hide();
  return w;
}

// 패널 머리 — 제목(600) · 흐린 부제 · 오른쪽 끝 ?
QWidget* panelHead(const QString& id, const QString& title, QLabel* sub, ui::HelpButton* help, QWidget* parent,
                   bool top_line = false) {
  auto* w = new QWidget(parent);
  w->setObjectName(id);
  w->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(w, QStringLiteral("#%1 { border-bottom: 1px solid {{ln}};%2 }")
                                 .arg(id, top_line ? QStringLiteral(" border-top: 1px solid {{ln}};") : QString()));
  auto* box = new QHBoxLayout(w);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceMd + 2, m::kSpaceLg, m::kSpaceMd + 2);
  box->setSpacing(m::kSpaceMd);
  auto* t = new QLabel(title, w);
  t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  box->addWidget(t);
  if (sub) {
    sub->setParent(w);
    box->addWidget(sub, 1);
  } else {
    box->addStretch();
  }
  if (help) {
    help->setParent(w);
    box->addWidget(help);
  }
  return w;
}

// 메뉴 항목 모양 버튼 — 왼쪽 글자 · 오른쪽 흐린 글자(모니터 이름 · ✓)
QPushButton* menuItem(const QString& id, const QString& text, QWidget* parent, QLabel** right = nullptr) {
  auto* b = new QPushButton(text, parent);
  b->setObjectName(id);
  b->setFlat(true);
  b->setFont(ui::uiFont(m::kTextBody));
  b->setMinimumHeight(m::kControl + 2);
  if (right) {
    auto* box = new QHBoxLayout(b);
    box->setContentsMargins(m::kSpaceMd + 2, 0, m::kSpaceMd + 2, 0);
    box->addStretch();
    *right = new QLabel(b);
    (*right)->setObjectName(id + QStringLiteral("-note"));
    (*right)->setFont(ui::uiFont(m::kTextXs));
    (*right)->setAttribute(Qt::WA_TransparentForMouseEvents);
    box->addWidget(*right);
  }
  return b;
}

// 작은 보조 버튼(높이 24 · 안쪽 0 8 · 글자 12) — 알림 줄 · 표 안
QPushButton* smallButton(const QString& id, const QString& text, QWidget* parent) {
  QPushButton* b = ui::kit::secondaryButton(text, parent);
  b->setObjectName(id);
  b->setFixedHeight(m::kControlSmall);
  b->setFont(ui::uiFont(m::kTextSm));
  ui::kit::setThemedStyle(b, QStringLiteral("QPushButton { padding: 0 %1px; min-height: %2px; max-height: %2px; }")
                                 .arg(m::kSpaceMd)
                                 .arg(m::kControlSmall - 2));  // 테두리 1px 씩 — 바깥 높이 24
  return b;
}

// [식별] 아이콘 — 모니터 + 1(캔버스 svg 와 같은 24 격자 · 선 2). 꺼짐 tx · 켜짐 act 토큰으로 칠한다
QIcon monitorIcon() {
  QIcon icon;
  for (const auto& [state, tok] : {std::pair{QIcon::Off, "tx"}, std::pair{QIcon::On, "act"}}) {
    constexpr qreal kDpr = 2.0;
    QPixmap pm(QSize(m::kIcon, m::kIcon) * kDpr);
    pm.setDevicePixelRatio(kDpr);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    p.scale(m::kIcon / 24.0, m::kIcon / 24.0);
    QPen pen(token(tok), 2);
    pen.setCapStyle(Qt::RoundCap);
    pen.setJoinStyle(Qt::RoundJoin);
    p.setPen(pen);
    p.drawRoundedRect(QRectF(2, 4, 20, 13), 1, 1);
    p.drawLine(QPointF(8, 21), QPointF(16, 21));
    p.drawLine(QPointF(12, 17), QPointF(12, 21));
    p.drawPolyline(QPolygonF({QPointF(11, 8), QPointF(12, 7), QPointF(12, 13)}));
    p.end();
    icon.addPixmap(pm, QIcon::Normal, state);
  }
  return icon;
}

QString monitorLabel(const MonitorItem& it) {
  QString s = QStringLiteral("#%1").arg(it.number);
  if (!it.ref.name.empty()) s += QLatin1Char(' ') + qs(it.ref.name);
  if (!it.ref.serial.empty()) s += QStringLiteral(" · ") + qs(it.ref.serial);
  return s;
}

QString monitorName(const MonitorItem& it) {
  return it.ref.name.empty() ? QStringLiteral("모니터 %1").arg(it.number) : qs(it.ref.name);
}

}  // namespace

ArrangeScreen::ArrangeScreen(const ScreenContext& ctx, WindowActions* actions, QWidget* parent)
    : QWidget(parent), ctx_(ctx), actions_(actions) {
  setObjectName(QStringLiteral("S3"));
  setAttribute(Qt::WA_StyledBackground);
  setFocusPolicy(Qt::StrongFocus);
  ui::kit::setThemedStyle(this, QStringLiteral("#S3 { background: {{bg}}; }"));
  hide();

  auto* root = new QVBoxLayout(this);
  root->setContentsMargins(0, 0, 0, 0);
  root->setSpacing(0);
  root->addWidget(buildHeader());

  confirm_ = strip(QStringLiteral("S3-06-confirm"), "bb", "bl", this);
  confirm_->setAccessibleName(QStringLiteral("모니터 기억 지우기 확인"));
  auto* cbox = static_cast<QHBoxLayout*>(confirm_->layout());
  confirm_text_ = new QLabel(confirm_);
  confirm_text_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  ui::kit::setThemedStyle(confirm_text_, QStringLiteral("QLabel { color: {{rect}}; }"));
  cbox->addWidget(confirm_text_);
  cbox->addWidget(mutedLabel(QStringLiteral("다음 실행부터 모든 창이 주 모니터에 열립니다"), confirm_));
  cbox->addStretch();
  QPushButton* keep = ui::kit::secondaryButton(QStringLiteral("취소"), confirm_);
  keep->setObjectName(QStringLiteral("S3-06-cancel"));
  connect(keep, &QPushButton::clicked, this, [this] {
    confirm_->hide();
    setFocus();
  });
  QPushButton* yes = ui::kit::primaryButton(QStringLiteral("지우기"), confirm_);
  yes->setObjectName(QStringLiteral("S3-06-yes"));
  connect(yes, &QPushButton::clicked, this, [this] {
    confirm_->hide();
    if (!ctx_.windows) return;
    ctx_.windows->forgetScreens();
    forgot_ = true;
    refreshSave();
    setFocus();
  });
  cbox->addWidget(keep);
  cbox->addWidget(yes);
  root->addWidget(confirm_);

  moved_ = strip(QStringLiteral("S3-04"), "wb", "wl", this);
  auto* mbox = static_cast<QHBoxLayout*>(moved_->layout());
  moved_text_ = new QLabel(moved_);
  moved_text_->setObjectName(QStringLiteral("S3-04-text"));
  moved_text_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  ui::kit::setThemedStyle(moved_text_, QStringLiteral("QLabel { color: {{evt}}; }"));
  mbox->addWidget(moved_text_);
  moved_detail_ = mutedLabel({}, moved_);
  mbox->addWidget(moved_detail_);
  mbox->addStretch();
  QPushButton* more = smallButton(QStringLiteral("S3-04-detail"), QStringLiteral("자세히"), moved_);
  more->setToolTip(QStringLiteral("없는 모니터 정보 보기"));
  connect(more, &QPushButton::clicked, this, [this] {
    if (moved_monitor_ > 0) selectMonitor(moved_monitor_);
  });
  mbox->addWidget(more);
  root->addWidget(moved_);

  auto* body = new QHBoxLayout;
  body->setContentsMargins(0, 0, 0, 0);
  body->setSpacing(0);
  body->addWidget(buildLeft(), 1);
  body->addWidget(buildSide());
  root->addLayout(body, 1);

  save_timer_.setSingleShot(true);
  save_timer_.setInterval(kSaveWarnMs);
  connect(&save_timer_, &QTimer::timeout, this, [this] {
    save_warn_ = true;
    refreshSave();
  });
  if (ctx_.sync) {
    connect(ctx_.sync, &layout::LayoutSync::pendingChanged, this, [this](bool pending) {
      if (pending) {
        if (!save_timer_.isActive() && !save_warn_) save_timer_.start();
      } else {
        save_timer_.stop();
        save_warn_ = false;
      }
      refreshSave();
    });
    connect(ctx_.sync, &layout::LayoutSync::saved, this, [this] {
      saved_at_ = ui::kit::formatTime(QDateTime::currentMSecsSinceEpoch() * 1000, ui::kit::TimeFormat::Time).left(5);
      merged_ = merging_;
      merging_ = false;
      refreshSave();
    });
    connect(ctx_.sync, &layout::LayoutSync::conflictMerged, this, [this] { merging_ = true; });
  }
  if (actions_) connect(actions_, &WindowActions::alarmMonitorChanged, this, &ArrangeScreen::refresh);
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, identify_, [this] { identify_->setIcon(monitorIcon()); });
  if (ctx_.windows) {
    connect(ctx_.windows, &monitors::WindowManager::windowsChanged, this, &ArrangeScreen::refresh);
    if (ctx_.windows->screenSource())
      connect(ctx_.windows->screenSource(), &monitors::ScreenSource::changed, this, [this] {
        refresh();
        refreshIdentifyWindows();
      });
  }
  if (ctx_.model) {
    connect(ctx_.model, &layout::LayoutModel::tabsChanged, this, &ArrangeScreen::refresh);
    connect(ctx_.model, &layout::LayoutModel::activeTabChanged, this, &ArrangeScreen::refresh);
  }
  if (actions_) connect(actions_, &WindowActions::sendFullscreenChanged, this, &ArrangeScreen::refreshMenu);
  // 결과 글자색 · 줄 배경은 모델 항목에 들어 있어 테마가 바뀌면 다시 채운다
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &ArrangeScreen::refresh);
  connect(map_, &MonitorMap::monitorPicked, this, &ArrangeScreen::selectMonitor);
  connect(map_, &MonitorMap::windowDropped, this, [this](const QString& tab, int number) {
    if (!ctx_.windows || number < 1 || number > static_cast<int>(items_.size())) return;
    QWidget* w = ctx_.windows->windowForTab(tab);
    // 끌어 옮기기는 지금 모드를 그대로 둔다(전체 화면이던 창은 그 모니터에서도 전체 화면)
    ctx_.windows->sendTab(tab, items_[number - 1].screen, w && w->isFullScreen());
    selectMonitor(number);
  });
  if (parent) parent->installEventFilter(this);
  refresh();
}

QWidget* ArrangeScreen::buildHeader() {
  auto* head = new QWidget(this);
  head->setObjectName(QStringLiteral("S3-head"));
  head->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(head, QStringLiteral("#S3-head { background: {{tb}}; border-bottom: 1px solid {{ln}}; }"));
  auto* box = new QHBoxLayout(head);
  box->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  box->setSpacing(m::kSpaceMd + 2);

  auto* title = new QLabel(QStringLiteral("창 배치"), head);
  title->setFont(ui::uiFont(m::kTextMd - 1, QFont::DemiBold));
  box->addWidget(title);
  monitors_chip_ = chip(QStringLiteral("S3-head-monitors"), head);
  box->addWidget(monitors_chip_);
  windows_chip_ = chip(QStringLiteral("S3-head-windows"), head);
  box->addWidget(windows_chip_);
  box->addWidget(new ui::HelpButton(
      QStringLiteral("S3 분리 창 · 멀티 모니터"),
      QStringLiteral("이 PC 의 모니터와, 각 모니터에 어떤 창이 열리는지 봅니다. 탭을 모니터로 끌거나 탭 오른쪽 클릭 메뉴로 보냅니다."),
      QStringLiteral("열기: 창 배치 (Ctrl+Shift+W). 배치는 사용자 화면 구성으로 서버에 저장되어 다른 PC 에서 로그인해도 "
                     "따라옵니다. 분리 창에서도 카메라 놓기 · 탭 순환 · 단축키가 그대로 동작하며, 단축키는 포커스가 있는 창 "
                     "기준입니다. 저장에 실패하면 이 PC 에 임시로 기억하고 다시 시도하며, 이 줄에 ⚠ 저장 안 됨 으로 표시합니다."),
      head));
  box->addStretch();
  save_ = mutedLabel({}, head);
  save_->setObjectName(QStringLiteral("S3-06-save"));
  box->addWidget(save_);
  // 저장 실패 상태의 다음 행동 — 바로 다시 올린다(실패하면 다시 "저장 안 됨")
  save_retry_ = smallButton(QStringLiteral("S3-06-retry"), QStringLiteral("다시 시도"), head);
  save_retry_->hide();
  connect(save_retry_, &QPushButton::clicked, this, [this] {
    if (!ctx_.sync) return;
    save_warn_ = false;
    save_timer_.start();
    ctx_.sync->flush();
    refreshSave();
  });
  box->addWidget(save_retry_);
  box->addWidget(new ui::HelpButton(
      QStringLiteral("S3-06 기억 지우기 · 저장 상태"),
      QStringLiteral("창마다 기억한 모니터는 서버에 저장됩니다. 기억 지우기는 확인을 거쳐, 다음 실행부터 모든 창을 주 모니터에 엽니다."),
      QStringLiteral("저장에 실패하면 이 PC 에 임시로 기억해 두고 이 자리에 ⚠ 저장 안 됨 을 띄운 뒤 다시 시도합니다. "
                     "저장 = PUT /api/v1/me/layout 의 windows."),
      head));
  identify_ = ui::kit::secondaryButton(QStringLiteral("식별"), head);
  identify_->setObjectName(QStringLiteral("S3-01-identify"));
  identify_->setCheckable(true);
  identify_->setIcon(monitorIcon());
  identify_->setIconSize(QSize(m::kIcon, m::kIcon));
  identify_->setToolTip(QStringLiteral("모니터마다 큰 번호를 띄운다"));
  ui::kit::setThemedStyle(identify_, QStringLiteral("QPushButton:checked { background: {{acb}}; border-color: {{ac}}; color: {{act}}; "
                                                    "font-weight: 600; }"));
  connect(identify_, &QPushButton::toggled, this, &ArrangeScreen::setIdentify);
  box->addWidget(identify_);
  forget_ = ui::kit::ghostButton(QStringLiteral("기억 지우기"), head);
  forget_->setObjectName(QStringLiteral("S3-06-forget"));
  connect(forget_, &QPushButton::clicked, this, &ArrangeScreen::requestForget);
  box->addWidget(forget_);
  QPushButton* close_btn = ui::kit::secondaryButton(QStringLiteral("닫기"), head);
  close_btn->setObjectName(QStringLiteral("S3-close"));
  close_btn->setToolTip(QStringLiteral("닫기 (Esc)"));
  connect(close_btn, &QPushButton::clicked, this, &ArrangeScreen::close);
  box->addWidget(close_btn);
  return head;
}

QWidget* ArrangeScreen::buildLeft() {
  auto* left = new QWidget(this);
  auto* box = new QVBoxLayout(left);
  box->setContentsMargins(m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2);
  box->setSpacing(m::kSpaceLg + 2);

  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceMd);
  auto* title = new QLabel(QStringLiteral("모니터"), left);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  row->addWidget(title);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("S3-01 모니터 배치도"),
      QStringLiteral("모니터를 누르면 오른쪽에 자세한 정보가 나오고, 식별을 켜면 실제 화면마다 큰 번호가 뜹니다."),
      QStringLiteral("Windows 디스플레이 설정의 위치 그대로 그립니다(화면 이름 · 시리얼 · 해상도 · 좌표). 점선 = 기억은 하지만 "
                     "지금 연결되지 않은 모니터. 창 상자를 다른 모니터로 끌어 옮길 수 있습니다."),
      left));
  row->addStretch();
  box->addLayout(row);

  map_ = new MonitorMap(left);
  map_->setMaximumHeight(kMapMaxH);  // 캔버스 높이 400 — 남는 높이는 아래 빈 자리로
  box->addWidget(map_, 10);

  auto* panel = new QWidget(left);
  panel->setObjectName(QStringLiteral("S3-02"));
  panel->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(panel, QStringLiteral("#S3-02 { background: {{pn}}; border: 1px solid {{ln}}; border-radius: 8px; }"));
  auto* pbox = new QVBoxLayout(panel);
  pbox->setContentsMargins(1, 0, 1, 1);
  pbox->setSpacing(0);
  pbox->addWidget(panelHead(QStringLiteral("S3-02-head"), QStringLiteral("창"), mutedLabel(QStringLiteral("이번 실행"), panel),
                            new ui::HelpButton(QStringLiteral("S3-02 창 목록 · S3-04 복원 순서"),
                                               QStringLiteral("창마다 기억한 모니터와, 이번 실행에서 실제로 어디에 열렸는지 보여 줍니다."),
                                               QStringLiteral("복원 순서: 화면 시리얼 → 모델 이름 → 좌표가 같은 화면 → 주 모니터(창 모드 + "
                                                              "알림). 화면 안에서의 자리는 같은 오프셋으로 옮기고, 해상도가 바뀌어 "
                                                              "넘치면 화면 밖으로 나가지 않게 줄이고 당깁니다.")),
                            panel));
  rows_ = new QStandardItemModel(0, ColCount, panel);
  rows_->setHorizontalHeaderLabels({QStringLiteral("창"), QStringLiteral("내용"), QStringLiteral("기억한 모니터"),
                                    QStringLiteral("모드"), QStringLiteral("결과")});
  table_ = new ui::kit::DataTable(panel);
  table_->setObjectName(QStringLiteral("S3-02-table"));
  table_->setSortingEnabled(false);  // 창 순서(복원 순서)가 뜻이 있다
  table_->setModel(rows_);
  table_->setSelectionMode(QAbstractItemView::NoSelection);
  table_->setFocusPolicy(Qt::NoFocus);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setFrameShape(QFrame::NoFrame);
  table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  pbox->addWidget(table_);
  // 빈 상태 — 분리 창이 없다: 원인 + 다음 행동
  empty_ = new QWidget(panel);
  empty_->setObjectName(QStringLiteral("S3-02-empty"));
  auto* ebox = new QHBoxLayout(empty_);
  ebox->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  ebox->setSpacing(m::kSpaceMd);
  ebox->addWidget(mutedLabel(QStringLiteral("분리 창 없음 · 탭을 다른 모니터로 보내면 여기에 나옵니다"), empty_, m::kTextBody), 1);
  QPushButton* detach = smallButton(QStringLiteral("S3-02-detach"), QStringLiteral("새 창으로 분리"), empty_);
  detach->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("활성 탭을 새 창으로 분리"), QKeySequence(QStringLiteral("Ctrl+Shift+N"))));
  connect(detach, &QPushButton::clicked, this, [this] {
    if (actions_ && ctx_.model) actions_->detachNew(qs(ctx_.model->layout().active_tab));
  });
  ebox->addWidget(detach);
  empty_->hide();
  pbox->addWidget(empty_);
  box->addWidget(panel);
  box->addStretch(1);
  return left;
}

QWidget* ArrangeScreen::buildSide() {
  auto* side = new QWidget(this);
  side->setObjectName(QStringLiteral("S3-side"));
  side->setAttribute(Qt::WA_StyledBackground);
  side->setFixedWidth(kSideW);
  ui::kit::setThemedStyle(side, QStringLiteral("#S3-side { background: {{pn}}; border-left: 1px solid {{ln}}; }"));
  auto* box = new QVBoxLayout(side);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);

  // 고른 모니터
  detail_name_ = mutedLabel({}, side);
  detail_name_->setObjectName(QStringLiteral("S3-01-detail-name"));
  QWidget* head = panelHead(QStringLiteral("S3-01-detail"), QStringLiteral("모니터"), detail_name_, nullptr, side);
  detail_title_ = head->findChildren<QLabel*>().front();
  box->addWidget(head);
  auto* grid = new QGridLayout;
  grid->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  grid->setHorizontalSpacing(m::kSpaceMd + 2);
  grid->setVerticalSpacing(m::kSpaceSm + 1);
  grid->setColumnMinimumWidth(0, kDetailLabelW);
  grid->setColumnStretch(1, 1);
  const auto row = [&](int r, const QString& name, const QString& id, bool mono) {
    grid->addWidget(mutedLabel(name, side, m::kTextBody), r, 0, Qt::AlignTop);
    auto* v = new QLabel(side);
    v->setObjectName(id);
    v->setWordWrap(true);
    QFont f = ui::uiFont(m::kTextBody);
    if (mono) f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
    v->setFont(f);
    grid->addWidget(v, r, 1);
    return v;
  };
  detail_state_ = row(0, QStringLiteral("상태"), QStringLiteral("S3-01-detail-state"), false);
  detail_serial_ = row(1, QStringLiteral("시리얼"), QStringLiteral("S3-01-detail-serial"), true);
  detail_res_ = row(2, QStringLiteral("해상도"), QStringLiteral("S3-01-detail-res"), true);
  detail_windows_ = row(3, QStringLiteral("창"), QStringLiteral("S3-01-detail-windows"), false);
  box->addLayout(grid);

  // 역할(S3-05) — 일반 / 알람 모니터 세그먼트. 이 PC(관제석)에 한 대만.
  auto* role = new QVBoxLayout;
  role->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, m::kSpaceLg);
  role->setSpacing(m::kSpaceMd);
  auto* role_head = new QHBoxLayout;
  role_head->setSpacing(m::kSpaceMd);
  role_head->addWidget(mutedLabel(QStringLiteral("역할"), side));
  role_head->addWidget(new ui::HelpButton(
      QStringLiteral("S3-05 모니터 역할 · 알람 모니터"),
      QStringLiteral("심각 알람이 오면 알람 화면을 이 모니터에 띄웁니다. 한 대만 지정합니다."),
      QStringLiteral("알람 화면은 그 모니터의 창(순환 창 포함)을 덮어쓰지 않고 임시 층으로 위에 뜨며, 알람을 처리하면 원래 창으로 "
                     "돌아갑니다. 지정한 모니터가 연결되지 않았거나 지정이 없으면 주 창 위 팝업으로 띄웁니다. 관제석마다 따로 정합니다"
                     "(이 PC 의 client.ini)."),
      side));
  role_head->addStretch();
  role->addLayout(role_head);
  auto* seg = new QWidget(side);
  seg->setObjectName(QStringLiteral("S3-05-seg"));
  seg->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(seg, QStringLiteral("#S3-05-seg { background: {{bg}}; border: 1px solid {{ln2}}; border-radius: %1px; }"
                                              " #S3-05-seg QPushButton { border: 0; border-radius: %2px; padding: 0 %3px; "
                                              "background: transparent; color: {{tx3}}; }"
                                              " #S3-05-seg QPushButton:hover { color: {{tx}}; }"
                                              " #S3-05-seg QPushButton:checked { background: {{acb}}; color: {{act}}; font-weight: 600; }")
                                   .arg(m::kRadiusMd)
                                   .arg(m::kRadiusSm)
                                   .arg(m::kSpaceLg));
  auto* sbox = new QHBoxLayout(seg);
  sbox->setContentsMargins(m::kSpace2xs, m::kSpace2xs, m::kSpace2xs, m::kSpace2xs);
  sbox->setSpacing(m::kSpace2xs);
  const auto segButton = [&](const QString& id, const QString& text) {
    auto* b = new QPushButton(text, seg);
    b->setObjectName(id);
    b->setCheckable(true);
    b->setFont(ui::uiFont(m::kTextBody));
    b->setFixedHeight(m::kControlSmall);
    sbox->addWidget(b, 1);
    return b;
  };
  role_normal_ = segButton(QStringLiteral("S3-05-normal"), QStringLiteral("일반"));
  role_alarm_ = segButton(QStringLiteral("S3-05-alarm"), QStringLiteral("알람 모니터"));
  role_alarm_->setToolTip(QStringLiteral("심각 알람을 이 모니터에 띄운다(이 PC 에 한 대)"));
  connect(role_normal_, &QPushButton::clicked, this, [this] { setAlarmRole(false); });
  connect(role_alarm_, &QPushButton::clicked, this, [this] { setAlarmRole(true); });
  role->addWidget(seg);
  role_fallback_ = new QLabel(QStringLiteral("⚠ 연결 안 됨 · 지금은 주 창 팝업으로 뜸"), side);
  role_fallback_->setObjectName(QStringLiteral("S3-05-fallback"));
  role_fallback_->setFont(ui::uiFont(m::kTextSm));
  ui::kit::setThemedStyle(role_fallback_, QStringLiteral("QLabel { color: {{evt}}; }"));
  role_fallback_->hide();
  role->addWidget(role_fallback_);
  box->addLayout(role);

  // 탭 메뉴 — 활성 탭에 대한 탭 오른쪽 클릭 메뉴와 같은 동작
  menu_title_ = mutedLabel({}, side);
  menu_title_->setObjectName(QStringLiteral("S3-03-tab"));
  box->addWidget(panelHead(QStringLiteral("S3-03-head"), QStringLiteral("탭 메뉴"), menu_title_,
                           new ui::HelpButton(QStringLiteral("S3-03 탭 오른쪽 클릭"),
                                              QStringLiteral("탭 바에서 탭을 오른쪽 클릭하면 나오는 메뉴입니다. 여기서는 활성 탭에 씁니다."),
                                              QStringLiteral("새 창으로 분리 Ctrl+Shift+N · 다음/이전 모니터로 보내기 Ctrl+Shift+→ / ← · 이름 "
                                                             "바꾸기 F2. 보낸 뒤 전체 화면을 켜 두면 보낸 창이 바로 전체 화면이 됩니다. "
                                                             "연결되지 않은 모니터는 흐리게 보이고 고를 수 없습니다.")),
                           side, true));
  auto* wrap = new QVBoxLayout;
  wrap->setContentsMargins(m::kSpaceLg, m::kSpaceLg, m::kSpaceLg, m::kSpaceLg);
  auto* menu = new QWidget(side);
  menu->setObjectName(QStringLiteral("S3-03"));
  menu->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(menu, QStringLiteral("#S3-03 { background: {{tb}}; border: 1px solid {{ln3}}; border-radius: 8px; }"
                                               " #S3-03 QPushButton { text-align: left; border: 0; border-radius: 5px; "
                                               "padding: 0 10px; background: transparent; color: {{tx}}; }"
                                               " #S3-03 QPushButton:hover { background: {{sel}}; }"
                                               " #S3-03 QPushButton:disabled { color: {{tx4}}; }"
                                               " #S3-03 QLabel { color: {{tx3}}; }"));
  auto* mbox = new QVBoxLayout(menu);
  mbox->setContentsMargins(m::kSpaceXs, m::kSpaceXs, m::kSpaceXs, m::kSpaceXs);
  mbox->setSpacing(0);
  const auto activeTab = [this] { return ctx_.model ? qs(ctx_.model->layout().active_tab) : QString(); };

  QPushButton* detach = menuItem(QStringLiteral("S3-03-detach"), QStringLiteral("새 창으로 분리"), menu);
  detach->setToolTip(QStringLiteral("새 창으로 분리 (Ctrl+Shift+N)"));
  connect(detach, &QPushButton::clicked, this, [this, activeTab] {
    if (actions_) actions_->detachNew(activeTab());
  });
  mbox->addWidget(detach);
  send_box_ = new QVBoxLayout;
  send_box_->setSpacing(0);
  mbox->addLayout(send_box_);
  QLabel* mark = nullptr;
  fullscreen_ = menuItem(QStringLiteral("S3-03-fullscreen"), QStringLiteral("보낸 뒤 전체 화면"), menu, &mark);
  fullscreen_->setCheckable(true);
  mark->setText(QStringLiteral("✓"));
  ui::kit::setThemedStyle(mark, QStringLiteral("QLabel { color: {{okt}}; }"));
  connect(fullscreen_, &QPushButton::toggled, mark, &QLabel::setVisible);
  connect(fullscreen_, &QPushButton::clicked, this, [this](bool on) {
    if (actions_) actions_->setSendFullscreen(on);
  });
  mbox->addWidget(fullscreen_);
  auto* sep = new QWidget(menu);
  sep->setObjectName(QStringLiteral("S3-03-sep"));
  sep->setFixedHeight(1);
  sep->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(sep, QStringLiteral("#S3-03-sep { background: {{ln2}}; }"));
  mbox->addSpacing(m::kSpaceXs);
  mbox->addWidget(sep);
  mbox->addSpacing(m::kSpaceXs);
  QPushButton* rename = menuItem(QStringLiteral("S3-03-rename"), QStringLiteral("이름 바꾸기"), menu);
  rename->setToolTip(QStringLiteral("이름 바꾸기 (F2)"));
  connect(rename, &QPushButton::clicked, this, [this] {
    // 이름 바꾸기는 라이브 탭 바에서 한다 — 이 화면을 닫고 그 동작을 부른다
    close();
    if (QAction* a = ctx_.actions ? ctx_.actions->action(QStringLiteral("tab.rename")) : nullptr) a->trigger();
  });
  mbox->addWidget(rename);
  QPushButton* edit = menuItem(QStringLiteral("S3-03-edit"), QStringLiteral("그리드 편집"), menu);
  connect(edit, &QPushButton::clicked, this, [this, activeTab] {
    const QString tab = activeTab();
    close();
    if (ctx_.host) ctx_.host->invoke(QStringLiteral("grid.edit"), {{QStringLiteral("tab"), tab}});
  });
  mbox->addWidget(edit);
  rotation_ = menuItem(QStringLiteral("S3-03-rotation"), QStringLiteral("순환에서 빼기"), menu);
  connect(rotation_, &QPushButton::clicked, this, [this, activeTab] {
    const QString tab = activeTab();
    if (const layout::Tab* t = ctx_.model ? ctx_.model->tab(tab) : nullptr) ctx_.model->setTabInRotation(tab, !t->in_rotation);
  });
  mbox->addWidget(rotation_);
  wrap->addWidget(menu);
  box->addLayout(wrap);
  box->addStretch();
  return side;
}

void ArrangeScreen::open() {
  refresh();
  fit();
  show();
  raise();
  setFocus();
}

void ArrangeScreen::close() {
  setIdentify(false);
  hide();
  emit closed();
  deleteLater();
}

void ArrangeScreen::fit() {
  QWidget* host = parentWidget();
  if (!host) return;
  // AppBar(menuWidget)는 덮지 않는다 — 캔버스처럼 그 아래 전체
  int top = 0;
  if (auto* mw = qobject_cast<QMainWindow*>(host); mw && mw->menuWidget()) top = mw->menuWidget()->geometry().bottom() + 1;
  setGeometry(0, top, host->width(), host->height() - top);
}

bool ArrangeScreen::eventFilter(QObject* watched, QEvent* event) {
  if (watched == parentWidget() && event->type() == QEvent::Resize) fit();
  return QWidget::eventFilter(watched, event);
}

bool ArrangeScreen::event(QEvent* event) {
  // 주 창의 같은 키 동작(타일 복원 Esc)보다 이 화면의 닫기가 먼저다
  if (event->type() == QEvent::ShortcutOverride) {
    auto* k = static_cast<QKeyEvent*>(event);
    if (k->key() == Qt::Key_Escape && (k->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier) {
      event->accept();
      return true;
    }
  }
  return QWidget::event(event);
}

void ArrangeScreen::keyPressEvent(QKeyEvent* event) {
  if (event->key() == Qt::Key_Escape && (event->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier) {
    if (confirm_->isVisible()) {
      confirm_->hide();
      setFocus();
    } else {
      close();
    }
    event->accept();
    return;
  }
  QWidget::keyPressEvent(event);
}

void ArrangeScreen::requestForget() {
  const int n = ctx_.windows ? static_cast<int>(ctx_.windows->windows().size()) : 0;
  if (n == 0) return;
  confirm_text_->setText(QStringLiteral("⚠ 창 %1개의 기억한 모니터를 지울까요?").arg(n));
  confirm_->show();
}

void ArrangeScreen::selectMonitor(int number) {
  map_->setSelected(number);
  refreshDetail();
}

void ArrangeScreen::setAlarmRole(bool alarm) {
  const int number = map_->selected();
  if (actions_ && number >= 1 && number <= static_cast<int>(items_.size())) {
    if (alarm)
      actions_->setAlarmMonitor(items_[number - 1].ref);  // 앞 지정은 풀린다(한 대만)
    else if (alarm_number_ == number)
      actions_->setAlarmMonitor(std::nullopt);
  }
  refreshRole();  // 바뀌지 않았어도 세그먼트를 지금 값으로(눌러 꺼진 체크를 되돌린다)
}

void ArrangeScreen::setIdentify(bool on) {
  if (identify_->isChecked() != on) return identify_->setChecked(on);  // toggled 가 다시 부른다
  map_->setIdentify(on);
  refreshIdentifyWindows();
}

void ArrangeScreen::refreshIdentifyWindows() {
  for (const QPointer<QWidget>& w : identify_windows_) delete w.data();
  identify_windows_.clear();
  if (!identify_->isChecked()) return;
  // 실제 모니터마다 가운데에 큰 번호 — 입력 · 포커스를 받지 않는 작은 최상위 창(이 화면이 지우면 함께 지워진다)
  for (const MonitorItem& it : items_) {
    if (!it.connected()) continue;
    auto* w = new QLabel(QString::number(it.number), this);
    w->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus |
                      Qt::WindowTransparentForInput);
    w->setAttribute(Qt::WA_ShowWithoutActivating);
    w->setAttribute(Qt::WA_QuitOnClose, false);
    w->setObjectName(QStringLiteral("S3-identify-%1").arg(it.number));
    w->setAlignment(Qt::AlignCenter);
    w->setFont(ui::uiFont(kIdentifyPx, QFont::DemiBold));
    ui::kit::setThemedStyle(w, QStringLiteral("QLabel { color: {{ac}}; background: {{pn}}; border: 2px solid {{ac}}; }"));
    QRect r(0, 0, kIdentifySize, kIdentifySize);
    r.moveCenter(it.ref.geometry.center());
    w->setGeometry(r);
    w->show();
    identify_windows_.emplace_back(w);
  }
}

int ArrangeScreen::mainScreen() const {
  if (!ctx_.windows || !ctx_.windows->screenSource()) return -1;
  const auto now = ctx_.windows->screenSource()->screens();
  if (ctx_.window) {
    const QPoint c = ctx_.window->frameGeometry().center();
    for (size_t i = 0; i < now.size(); ++i)
      if (now[i].geometry.contains(c)) return static_cast<int>(i);
  }
  return ctx_.windows->screenSource()->primary();
}

QString ArrangeScreen::tabName(const std::string& id) const {
  const layout::Tab* t = ctx_.model ? ctx_.model->tab(qs(id)) : nullptr;
  return t ? qs(t->name) : qs(id);
}

void ArrangeScreen::refresh() {
  std::vector<monitors::ScreenRef> now;
  int prim = 0;
  std::vector<monitors::WindowState> wins;
  if (ctx_.windows && ctx_.windows->screenSource()) {
    now = ctx_.windows->screenSource()->screens();
    prim = ctx_.windows->screenSource()->primary();
    wins = ctx_.windows->windows();
  }
  wins.erase(std::remove_if(wins.begin(), wins.end(), [](const monitors::WindowState& w) { return w.spec.kind != "tab"; }),
             wins.end());
  const std::optional<monitors::ScreenRef> alarm = actions_ ? actions_->alarmMonitor() : std::nullopt;
  items_ = monitorItems(now, prim, wins, alarm ? std::vector<monitors::ScreenRef>{*alarm} : std::vector<monitors::ScreenRef>{});
  alarm_number_ = alarm ? monitorNumber(*alarm, now, prim, items_) : 0;
  const auto itemOfScreen = [&](int screen) -> int {
    for (size_t i = 0; i < items_.size(); ++i)
      if (items_[i].screen == screen) return static_cast<int>(i);
    return -1;
  };

  // 배치도 상자 · 오른쪽 "창" 줄
  std::vector<BoxInfo> boxes;
  std::vector<QStringList> texts(items_.size());
  for (const MonitorItem& it : items_) boxes.push_back({it, monitorName(it), {}, it.number == alarm_number_});
  const QString active = ctx_.model ? qs(ctx_.model->layout().active_tab) : QString();
  // 활성 탭이 지금 떠 있는 모니터 — 분리돼 있으면 그 창의 화면, 아니면 메인 창 화면
  menu_current_ = 0;
  {
    int screen = mainScreen();
    for (const monitors::WindowState& w : wins)
      if (w.open && qs(w.spec.tab) == active) screen = w.screen >= 0 ? w.screen : prim;
    if (int i = itemOfScreen(screen); i >= 0) menu_current_ = items_[i].number;
  }
  if (int i = itemOfScreen(mainScreen()); i >= 0) {
    boxes[i].chips.push_back({{}, active, QStringLiteral("메인 · ") + tabName(ss(active)), false});
    texts[i] << QStringLiteral("메인");
  }
  int open = 0;
  QStringList moved_tabs;
  std::vector<int> moved_from;
  for (const monitors::WindowState& w : wins) {
    const QString id = qs(w.spec.id), name = tabName(w.spec.tab);
    const int remembered = rememberedNumber(w.spec, now, prim, items_);
    if (w.displaced) {
      moved_tabs << name;
      if (remembered > 0 && std::find(moved_from.begin(), moved_from.end(), remembered) == moved_from.end())
        moved_from.push_back(remembered);
      if (remembered > 0) texts[remembered - 1] << QStringLiteral("없음 (%1 은 주 모니터로)").arg(id);
    }
    if (!w.open) continue;
    ++open;
    const int i = itemOfScreen(w.screen >= 0 ? w.screen : prim);
    if (i < 0) continue;
    QString label = id + QStringLiteral(" · ") + name;
    if (w.displaced) label += QStringLiteral(" · 창 모드");
    boxes[i].chips.push_back({id, qs(w.spec.tab), label, w.displaced});
    texts[i] << id + QLatin1Char(' ') + name +
                    (w.displaced ? QStringLiteral("(옮겨 옴)") : w.fullscreen ? QStringLiteral(" (전체 화면)") : QString());
  }
  box_windows_.clear();
  for (const QStringList& t : texts) box_windows_.push_back(t.isEmpty() ? QStringLiteral("없음") : t.join(QStringLiteral(" · ")));
  map_->setBoxes(boxes);

  const int connected = static_cast<int>(now.size());
  monitors_chip_->setText(QStringLiteral("모니터 %1/%2 연결").arg(connected).arg(items_.size()));
  windows_chip_->setText(QStringLiteral("창 %1").arg(open + 1));  // 메인 창 포함
  forget_->setEnabled(!wins.empty());
  forget_->setToolTip(wins.empty() ? QStringLiteral("지울 기억이 없음 — 분리 창이 없습니다")
                                   : QStringLiteral("창마다 기억한 모니터를 지운다(확인을 거친다)"));
  empty_->setVisible(wins.empty());
  setProperty("screenState", items_.empty() ? QStringLiteral("error") : wins.empty() ? QStringLiteral("empty") : QStringLiteral("ready"));

  // 창 목록 — 메인 + 분리 창(창 순서 = 복원 순서)
  rows_->removeRows(0, rows_->rowCount());
  const auto addRow = [&](const QStringList& cells, const ResultText& result) {
    QList<QStandardItem*> row;
    for (const QString& c : cells) row << new QStandardItem(c);
    row[ColMonitor]->setFont([] {
      QFont f = ui::uiFont(m::kTextSm);
      f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Consolas"), QStringLiteral("monospace")});
      return f;
    }());
    row[ColResult]->setForeground(token(cells[ColResult] == QStringLiteral("—") ? "tx3" : result.ok ? "okt" : "evt"));
    if (!result.ok) {
      row[ColResult]->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
      for (QStandardItem* item : row) item->setBackground(token("wb"));
    }
    rows_->appendRow(row);
  };
  QStringList results;
  {
    const int i = itemOfScreen(mainScreen());
    const QString mode = !ctx_.window ? QString()
                         : ctx_.window->isFullScreen() ? QStringLiteral("전체 화면")
                         : ctx_.window->isMaximized()  ? QStringLiteral("최대화")
                                                       : QStringLiteral("창 모드");
    addRow({QStringLiteral("메인"), QStringLiteral("작업 공간 전체"), i >= 0 ? monitorLabel(items_[i]) : QString(), mode,
            QStringLiteral("—")},
           {QStringLiteral("—"), true});
  }
  for (const monitors::WindowState& w : wins) {
    const layout::Tab* t = ctx_.model ? ctx_.model->tab(qs(w.spec.tab)) : nullptr;
    QString content = QStringLiteral("탭 ") + tabName(w.spec.tab);
    if (t) content += QStringLiteral(" · %1×%2").arg(t->grid.rows).arg(t->grid.cols);
    if (t && t->in_rotation && ctx_.model->layout().rotation_enabled) content += QStringLiteral(" · 순환");
    const int remembered = rememberedNumber(w.spec, now, prim, items_);
    const ResultText result = resultText(w, now, prim);
    results << result.text;
    addRow({qs(w.spec.id), content, remembered > 0 ? monitorLabel(items_[remembered - 1]) : QStringLiteral("기억 없음"),
            modeText(w.spec.fullscreen), result.text},
           result);
  }
  table_->setFixedHeight(m::kRow * (1 + std::min(rows_->rowCount(), kVisibleRows)) + 2);
  auto* panel = table_->parentWidget();
  panel->setProperty("windows", static_cast<int>(wins.size()));
  panel->setProperty("results", results.join(QStringLiteral(" | ")));

  // 주 모니터로 옮긴 창 알림
  moved_->setVisible(!moved_tabs.isEmpty());
  moved_monitor_ = moved_from.empty() ? 0 : moved_from.front();
  if (!moved_tabs.isEmpty()) {
    moved_text_->setText(QStringLiteral("⚠ 분리 창 %1개를 주 모니터로 옮김").arg(moved_tabs.size()));
    QStringList gone;
    for (int n : moved_from) gone << QStringLiteral("모니터 %1").arg(n);
    moved_detail_->setText(moved_tabs.join(QStringLiteral(", ")) +
                           (gone.isEmpty() ? QString() : QStringLiteral(" · ") + gone.join(QStringLiteral(", ")) + QStringLiteral(" 없음")));
  }

  refreshDetail();
  refreshMenu();
  refreshSave();
}

void ArrangeScreen::refreshDetail() {
  const int number = map_->selected();
  if (number < 1 || number > static_cast<int>(items_.size())) {
    detail_title_->setText(QStringLiteral("모니터"));
    detail_name_->clear();
    for (QLabel* l : {detail_state_, detail_serial_, detail_res_, detail_windows_}) l->clear();
    refreshRole();
    return;
  }
  const MonitorItem& it = items_[number - 1];
  detail_title_->setText(QStringLiteral("모니터 %1").arg(number));
  detail_name_->setText(monitorName(it));
  detail_state_->setText(it.connected() ? QStringLiteral("● 연결됨") + (it.primary ? QStringLiteral(" · 주 모니터") : QString())
                                        : QStringLiteral("○ 연결 안 됨"));
  ui::kit::setThemedStyle(detail_state_, it.connected() ? QStringLiteral("QLabel { color: {{okt}}; }")
                                                        : QStringLiteral("QLabel { color: {{evt}}; }"));
  detail_serial_->setText(it.ref.serial.empty() ? QStringLiteral("—") : qs(it.ref.serial));
  detail_res_->setText(resolutionText(it));
  detail_windows_->setText(box_windows_[number - 1]);
  refreshRole();
}

void ArrangeScreen::refreshRole() {
  const int number = map_->selected();
  const bool known = number >= 1 && number <= static_cast<int>(items_.size());
  const bool alarm = known && number == alarm_number_;
  role_normal_->setEnabled(known && actions_);
  role_alarm_->setEnabled(known && actions_);
  role_normal_->setChecked(known && !alarm);
  role_alarm_->setChecked(alarm);
  // 지정한 모니터가 지금 연결돼 있지 않으면 알람은 주 창 팝업으로 뜬다
  role_fallback_->setVisible(alarm && !items_[number - 1].connected());
}

void ArrangeScreen::refreshMenu() {
  const QString active = ctx_.model ? qs(ctx_.model->layout().active_tab) : QString();
  const layout::Tab* t = ctx_.model ? ctx_.model->tab(active) : nullptr;
  menu_title_->setText(t ? QStringLiteral("탭 오른쪽 클릭 · ") + qs(t->name) : QStringLiteral("탭 오른쪽 클릭"));
  rotation_->setText(t && !t->in_rotation ? QStringLiteral("순환에 넣기") : QStringLiteral("순환에서 빼기"));
  for (QPushButton* b : send_buttons_) delete b;
  send_buttons_.clear();
  // 다음 모니터 = 지금 모니터 다음 번호의 연결된 모니터(목록 순환) — Ctrl+Shift+→ 가 보내는 곳
  int next = 0;
  for (int k = 1; k < static_cast<int>(items_.size()) + 1 && !next; ++k) {
    const MonitorItem& it = items_[(std::max(menu_current_, 1) - 1 + k) % items_.size()];
    if (it.connected() && it.number != menu_current_) next = it.number;
  }
  for (const MonitorItem& it : items_) {
    if (it.number == menu_current_) continue;  // 탭이 이미 있는 모니터는 메뉴에 없다(캔버스)
    QLabel* note = nullptr;
    QPushButton* b = menuItem(QStringLiteral("S3-03-send-%1").arg(it.number), QStringLiteral("모니터 %1 로 보내기").arg(it.number),
                              send_box_->parentWidget(), &note);
    note->setText(it.connected() ? monitorName(it) : QStringLiteral("연결 안 됨"));
    b->setEnabled(it.connected() && t);
    if (!it.connected())
      b->setToolTip(QStringLiteral("모니터 %1 연결 안 됨 — 연결되면 보낼 수 있습니다").arg(it.number));
    else if (!t)
      b->setToolTip(QStringLiteral("보낼 탭이 없음"));
    else if (it.number == next)
      b->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("다음 모니터로"), QKeySequence(QStringLiteral("Ctrl+Shift+Right"))));
    else
      b->setToolTip(QStringLiteral("모니터 %1 로 보내기").arg(it.number));
    const int number = it.number;
    connect(b, &QPushButton::clicked, this, [this, number, active] {
      if (actions_) actions_->send(active, number);
    });
    send_box_->addWidget(b);
    send_buttons_.push_back(b);
  }
  const QSignalBlocker block(fullscreen_);
  const bool on = actions_ && actions_->sendFullscreen();
  fullscreen_->setChecked(on);
  if (auto* mark = fullscreen_->findChild<QLabel*>()) mark->setVisible(on);
}

void ArrangeScreen::refreshSave() {
  const bool pending = ctx_.sync && ctx_.sync->dirty();
  QString text;
  bool warn = false;
  if (pending && save_warn_) {
    text = QStringLiteral("⚠ 저장 안 됨 · 이 PC 에 임시 기억");
    warn = true;
  } else if (pending) {
    text = QStringLiteral("저장 중…");
  } else if (forgot_) {
    text = QStringLiteral("✓ 기억 지움 · 다음 실행부터");
  } else if (!ctx_.sync) {
    text.clear();  // 서버 저장이 없는 구성(시험 · 오프라인 도구)
  } else if (merged_) {
    text = QStringLiteral("✓ 다른 PC 의 변경을 합침") + (saved_at_.isEmpty() ? QString() : QLatin1Char(' ') + saved_at_);
  } else {
    text = QStringLiteral("✓ 서버에 저장됨") + (saved_at_.isEmpty() ? QString() : QLatin1Char(' ') + saved_at_);
  }
  save_->setText(text);
  save_->setProperty("warn", warn);
  save_retry_->setVisible(warn);
  ui::kit::setThemedStyle(save_, warn ? QStringLiteral("QLabel { color: {{evt}}; font-weight: 600; }")
                                      : QStringLiteral("QLabel { color: {{tx3}}; }"));
}

}  // namespace nvr::client::screens::multimonitor
