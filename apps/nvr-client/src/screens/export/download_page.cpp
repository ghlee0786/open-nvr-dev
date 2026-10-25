#include "screens/export/download_page.h"

#include <algorithm>
#include <utility>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDateTimeEdit>
#include <QDir>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "screens/export/export_queue.h"
#include "screens/export/export_widgets.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::exporting {

namespace m = ui::metrics;
using nlohmann::json;

namespace {

constexpr int kCamerasWidth = 260;
constexpr int kQueueWidth = 350;
constexpr int kDateWidth = 180;
constexpr qint64 kHourUs = 3600LL * 1'000'000;
constexpr qint64 kGB = 1024LL * 1024 * 1024;
constexpr int kRegionName = Qt::UserRole + 1;
const QString kCameras = QStringLiteral("/api/v1/cameras");
const QString kRegions = QStringLiteral("/api/v1/regions");

QFrame* card(QWidget* parent, const QString& id) {
  auto* c = new QFrame(parent);
  c->setObjectName(id);
  c->setProperty("card", true);
  return c;
}

QLabel* fieldLabel(const QString& text, QWidget* parent) {
  auto* l = new QLabel(text, parent);
  l->setFont(ui::uiFont(m::kTextSm));
  l->setProperty("meta", true);
  return l;
}

// S23-01 트리 체크 상자 — 앱 스타일의 빈 상자는 어두운 바탕에서 보이지 않는다(캔버스: 빈 상자 ln3 테두리).
// 상자는 CheckChip 과 같은 그림(빈 = ln3 테두리, 켬 = ac 채움 + inv 체크, 일부 = ac 테두리 + ac 막대)으로 그리고,
// 나머지(바탕 · 아이콘 · 글)는 스타일에 맡긴다. 클릭 판정은 기본 delegate 그대로(같은 상자 자리).
class TreeCheckDelegate : public QStyledItemDelegate {
 public:
  using QStyledItemDelegate::QStyledItemDelegate;
  void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
    QStyleOptionViewItem opt(option);
    initStyleOption(&opt, index);
    if (!(opt.features & QStyleOptionViewItem::HasCheckIndicator)) return QStyledItemDelegate::paint(p, option, index);
    const QWidget* w = opt.widget;
    QStyle* st = w ? w->style() : QApplication::style();
    const QRect box_area = st->subElementRect(QStyle::SE_ItemViewItemCheckIndicator, &opt, w);
    st->drawPrimitive(QStyle::PE_PanelItemViewItem, &opt, p, w);
    QStyleOptionViewItem rest(opt);
    rest.features &= ~QStyleOptionViewItem::HasCheckIndicator;
    rest.rect.setLeft(box_area.right() + 1 + m::kSpaceXs);
    st->drawControl(QStyle::CE_ItemViewItem, &rest, p, w);

    constexpr int kBox = 14;
    const QRectF r(box_area.center().x() - kBox / 2.0 + 0.5, box_area.center().y() - kBox / 2.0 + 0.5, kBox - 1, kBox - 1);
    auto tok = [](const char16_t* n) { return ui::ThemeManager::instance().color(QStringView(n)); };
    const bool enabled = opt.state & QStyle::State_Enabled;
    const Qt::CheckState cs = opt.checkState;
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    if (!enabled) p->setOpacity(0.45);
    p->setPen(QPen(cs == Qt::Unchecked ? tok(u"ln3") : tok(u"ac"), 1));
    p->setBrush(cs == Qt::Checked ? tok(u"ac") : QColor(Qt::transparent));
    p->drawRoundedRect(r, m::kRadiusXs, m::kRadiusXs);
    if (cs == Qt::Checked) {
      QPainterPath tick;
      tick.moveTo(r.left() + kBox * 0.25, r.top() + kBox * 0.52);
      tick.lineTo(r.left() + kBox * 0.43, r.top() + kBox * 0.70);
      tick.lineTo(r.left() + kBox * 0.76, r.top() + kBox * 0.32);
      p->setPen(QPen(tok(u"inv"), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      p->setBrush(Qt::NoBrush);
      p->drawPath(tick);
    } else if (cs == Qt::PartiallyChecked) {
      p->setPen(Qt::NoPen);
      p->setBrush(tok(u"ac"));
      p->drawRoundedRect(QRectF(r.left() + kBox * 0.25, r.center().y() - 1, kBox * 0.5, 2), 1, 1);
    }
    p->restore();
  }
};

}  // namespace

DownloadPage::DownloadPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S23"));
  setAttribute(Qt::WA_StyledBackground);
  if (deps_.folder.isEmpty()) deps_.folder = defaultFolder();
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  // 노드 전환 알림(자동 재로그인 뒤 — 받는 중이던 작업은 확인을 기다린다)
  banner_ = new QWidget(this);
  banner_->setObjectName(QStringLiteral("S23-banner"));
  banner_->setAttribute(Qt::WA_StyledBackground);
  banner_->setAccessibleName(QStringLiteral("노드 전환 알림"));
  auto* brow = new QHBoxLayout(banner_);
  brow->setContentsMargins(m::kSpaceXl, m::kSpaceSm, m::kSpaceXl, m::kSpaceSm);
  brow->setSpacing(m::kSpaceMd);
  banner_text_ = new StatusLabel(banner_);
  banner_text_->setObjectName(QStringLiteral("S23-banner-text"));
  banner_time_ = new QLabel(banner_);
  banner_time_->setObjectName(QStringLiteral("S23-banner-time"));
  banner_time_->setFont(ui::uiFont(m::kTextSm));
  brow->addWidget(banner_text_);
  brow->addWidget(banner_time_);
  brow->addStretch(1);
  QPushButton* bclose = ui::kit::ghostButton(QStringLiteral("닫기"), banner_);
  ui::kit::setButtonSmall(bclose);
  bclose->setObjectName(QStringLiteral("S23-banner-close"));
  bclose->setAccessibleName(QStringLiteral("알림 닫기"));
  connect(bclose, &QPushButton::clicked, this, [this] {
    if (deps_.queue) deps_.queue->clearSwitchNotice();
  });
  brow->addWidget(bclose);
  banner_->hide();
  col->addWidget(banner_);

  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S23-head"));
  bar->setFixedHeight(m::kToolbar + m::kSpaceXs);
  auto* title = new QLabel(QStringLiteral("녹화 다운로드"), bar);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  bar->addWidget(title);
  bar->setHelp(QStringLiteral("S23 녹화 다운로드"),
               QStringLiteral("날짜 · 시각을 정해 여러 카메라의 녹화를 한 번에 받습니다. 재생 화면의 내보내기(S5)와 같은 서버 작업입니다."),
               QStringLiteral("열기: 파일 › 녹화 다운로드 또는 Ctrl+Shift+X. 필요 권한: 카메라별 EXPORT, 재생 시간 제한도 그대로 "
                              "적용됩니다. MP4 는 결재를 거치고(승인되면 자동으로 받음), 결재 · 종결은 S5 의 반출 요청 탭에서 처리됩니다. 한 작업 최대 7일 · 동시 작업 사용자당 "
                              "2개 · 서버 보관 24시간. 서버: POST %1/estimate · POST %1 {origin:\"download\"} · GET %1/{id} · GET "
                              "%1/{id}/files/{n}")
                   .arg(kExports));
  bar->addStretch();
  QPushButton* requests = ui::kit::ghostButton(QStringLiteral("반출 요청"), bar);
  requests->setObjectName(QStringLiteral("S23-requests"));
  connect(requests, &QPushButton::clicked, this, [this] { emit intentRequested(QStringLiteral("export.requests"), {}); });
  bar->addWidget(requests);
  col->addWidget(bar);

  auto* body = new QWidget;
  auto* row = new QHBoxLayout(body);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(0);
  row->addWidget(buildCameras());
  auto* scroll = new QScrollArea(body);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setWidget(buildForm());
  row->addWidget(scroll, 1);
  row->addWidget(buildQueue());
  state_ = new ui::kit::ScreenState(body, this);
  state_->setObjectName(QStringLiteral("S23-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &DownloadPage::reload);
  col->addWidget(state_, 1);

  if (deps_.queue) {
    connect(deps_.queue, &ExportQueue::tasksChanged, this, [this] {
      rebuildQueue();
      refresh();
    });
    connect(deps_.queue, &ExportQueue::taskChanged, this, &DownloadPage::refresh);
    connect(deps_.queue, &ExportQueue::switchNoticeChanged, this, &DownloadPage::refreshBanner);
  }

  ui::kit::setThemedStyle(this, QStringLiteral("#S23 { background: {{bg}}; }"
                                               " #S23-01-panel { background: {{pn}}; border-right: 1px solid {{ln}}; }"
                                               " #S23-08 { background: {{tb}}; border-left: 1px solid {{ln}}; }"
                                               " #S23-08-list { background: {{tb}}; }"
                                               " #S23-banner { background: {{acb}}; border-bottom: 1px solid {{ac}}; }"
                                               " #S23-banner QLabel { color: {{act}}; }"
                                               " #S23-form { background: {{bg}}; }"
                                               " #S23-split-options { border-top: 1px solid {{ln}}; }"
                                               " QLabel[meta=\"true\"] { color: {{tx2}}; }") +
                                    exportStyle());
  applyQuick(Quick::LastHour);
  rebuildQueue();
  refreshBanner();
}

QWidget* DownloadPage::buildCameras() {
  auto* panel = new QWidget;
  panel->setObjectName(QStringLiteral("S23-01-panel"));
  panel->setAttribute(Qt::WA_StyledBackground);
  panel->setFixedWidth(kCamerasWidth);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(m::kSpaceLg, m::kSpaceMd + m::kSpace2xs, m::kSpaceLg, m::kSpaceLg);
  col->setSpacing(m::kSpaceSm);
  auto* head = new ui::kit::SectionHeader(QStringLiteral("카메라"), ui::kit::SectionHeader::Level::Panel, panel);
  head->setHelp(QStringLiteral("S23-01 카메라"),
                QStringLiteral("폴더나 카메라를 체크합니다. 내보내기 권한이 없는 카메라는 고를 수 없습니다."),
                QStringLiteral("폴더 옆 일부 = 그 안의 일부만 선택됨. 권한은 서버의 effective_perms 기준입니다. 목록을 못 불러오면 이 "
                               "칸에 다시 시도가 나옵니다."));
  cam_count_ = mutedLabel(QStringLiteral("0대"), head, m::kTextSm);
  cam_count_->setObjectName(QStringLiteral("S23-01-count"));
  head->addWidget(cam_count_);
  col->addWidget(head);
  search_ = new QLineEdit(panel);
  search_->setObjectName(QStringLiteral("S23-01-search"));
  search_->setPlaceholderText(QStringLiteral("이름 · IP"));
  search_->setAccessibleName(QStringLiteral("카메라 검색"));
  connect(search_, &QLineEdit::textChanged, this, &DownloadPage::filterTree);
  QLabel* sl = fieldLabel(QStringLiteral("검색"), panel);
  sl->setBuddy(search_);
  col->addWidget(sl);
  col->addWidget(search_);
  tree_ = new QTreeWidget;
  tree_->setObjectName(QStringLiteral("S23-01"));
  tree_->setHeaderHidden(true);
  tree_->setUniformRowHeights(true);
  tree_->setFrameShape(QFrame::NoFrame);
  tree_->setItemDelegate(new TreeCheckDelegate(tree_));
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, tree_, [this] { tree_->viewport()->update(); });
  connect(tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* changed) {
    if (building_) return;
    // 지역을 체크하면 Qt 가 자식 모두에 내려보낸다 — 권한 없는(비활성) 카메라는 다시 끈다
    building_ = true;
    if (changed && changed->childCount())
      for (int k = 0; k < changed->childCount(); ++k)
        if (!(changed->child(k)->flags() & Qt::ItemIsEnabled)) changed->child(k)->setCheckState(0, Qt::Unchecked);
    markPartial();
    building_ = false;
    refresh();
  });
  cam_state_ = new ui::kit::ScreenState(tree_, panel);
  cam_state_->setObjectName(QStringLiteral("S23-01-state"));
  connect(cam_state_, &ui::kit::ScreenState::retryRequested, this, &DownloadPage::loadCameras);
  col->addWidget(cam_state_, 1);
  return panel;
}

QWidget* DownloadPage::buildForm() {
  auto* form = new QWidget;
  form->setObjectName(QStringLiteral("S23-form"));
  form->setAttribute(Qt::WA_StyledBackground);
  auto* col = new QVBoxLayout(form);
  col->setContentsMargins(m::kSpaceXl + m::kSpace2xs, m::kSpaceLg + m::kSpace2xs, m::kSpaceXl + m::kSpace2xs, m::kSpaceLg);
  col->setSpacing(m::kSpaceLg + m::kSpace2xs);

  // S23-02 날짜 · 시각 — 제목 · 빠른 선택 · ?
  QHBoxLayout* h = headRow(QStringLiteral("날짜 · 시각"), QStringLiteral("S23-02 날짜 · 시각"),
                           QStringLiteral("빠른 선택을 누르거나 시작 · 끝을 직접 입력합니다. 자정을 넘기거나 여러 날에 걸쳐도 됩니다."),
                           QStringLiteral("달력은 칸의 ▾ 로 엽니다. 한 작업은 최대 7일입니다."), form);
  auto* qgroup = new QButtonGroup(this);
  const std::pair<Quick, QString> qs_[] = {{Quick::LastHour, QStringLiteral("최근 1시간")},
                                           {Quick::Today, QStringLiteral("오늘")},
                                           {Quick::Yesterday, QStringLiteral("어제")},
                                           {Quick::Custom, QStringLiteral("직접")}};
  const char* ids[] = {"hour", "today", "yday", "custom"};
  for (int i = 0; i < 4; ++i) {
    auto* q = new QToolButton(form);
    q->setObjectName(QStringLiteral("S23-02-%1").arg(QLatin1String(ids[i])));
    q->setText(qs_[i].second);
    q->setCheckable(true);
    q->setProperty("checkchip", true);
    q->setProperty("small", true);
    qgroup->addButton(q, i);
    headAdd(h, q);
    quick_[i] = q;
  }
  connect(qgroup, &QButtonGroup::idClicked, this, [this](int id) { applyQuick(static_cast<Quick>(id)); });
  col->addLayout(h);
  auto* times = new QHBoxLayout;
  times->setSpacing(m::kSpaceMd);
  from_ = timeEdit(QStringLiteral("S23-02-from"), form);
  to_ = timeEdit(QStringLiteral("S23-02-to"), form);
  from_->setAccessibleName(QStringLiteral("시작 날짜 · 시각"));
  to_->setAccessibleName(QStringLiteral("끝 날짜 · 시각"));
  for (QDateTimeEdit* e : {from_, to_}) e->setFixedWidth(kDateWidth);
  QLabel* lf = mutedLabel(QStringLiteral("시작"), form, m::kTextSm);
  lf->setBuddy(from_);
  QLabel* lt = mutedLabel(QStringLiteral("끝"), form, m::kTextSm);
  lt->setBuddy(to_);
  duration_ = chipLabel(QStringLiteral("S23-02-dur"), form);
  times->addWidget(lf);
  times->addWidget(from_);
  times->addWidget(mutedLabel(QStringLiteral("~"), form));
  times->addWidget(lt);
  times->addWidget(to_);
  times->addWidget(duration_);
  times->addStretch();
  col->addLayout(times);
  for (QDateTimeEdit* e : {from_, to_})
    connect(e, &QDateTimeEdit::dateTimeChanged, this, [this] {
      if (building_) return;
      quick_[static_cast<int>(Quick::Custom)]->setChecked(true);
      refresh();
    });

  // S23-03 녹화 구간 카드 — 머리 오른쪽에 범례
  QFrame* c3 = card(form, QStringLiteral("S23-03-card"));
  auto* c3l = new QVBoxLayout(c3);
  c3l->setContentsMargins(m::kSpaceLg + m::kSpace2xs, m::kSpaceLg, m::kSpaceLg + m::kSpace2xs, m::kSpaceLg);
  c3l->setSpacing(m::kSpaceMd);
  QHBoxLayout* h3 = headRow(QStringLiteral("녹화 구간"), QStringLiteral("S23-03 녹화 구간 미리보기"),
                            QStringLiteral("고른 범위 안에서 실제로 받을 녹화를 카메라별로 보여 줍니다."),
                            QStringLiteral("녹화 = 세그먼트가 닫힌 구간. 공백 ✕ = 장애로 녹화가 없음. 권한 밖 = 재생 시간 제한으로 받을 수 "
                                           "없음. 다른 노드 = 그 노드가 만듭니다. 서버 계산 중에는 계산 중…, 실패하면 예상 불가 · 다시 "
                                           "계산이 보입니다."),
                            c3);
  headAddRight(h3, laneLegend(c3));
  c3l->addLayout(h3);
  estimate_ = new EstimateView(deps_.rest, QStringLiteral("S23-03"), deps_.estimate_debounce_ms, c3, EstimateView::Layout::Card);
  estimate_->setZone(deps_.zone);
  connect(estimate_, &EstimateView::changed, this, &DownloadPage::refresh);
  c3l->addWidget(estimate_);
  col->addWidget(c3);

  auto* pair = new QHBoxLayout;
  pair->setSpacing(m::kSpaceLg);
  // S23-04 형식 · 화질
  QFrame* c4 = card(form, QStringLiteral("S23-04-card"));
  auto* c4l = new QVBoxLayout(c4);
  c4l->setContentsMargins(m::kSpaceLg + m::kSpace2xs, m::kSpaceLg, m::kSpaceLg + m::kSpace2xs, m::kSpaceLg);
  c4l->setSpacing(m::kSpaceMd);
  c4l->addLayout(headRow(QStringLiteral("형식"), QStringLiteral("S23-04 형식 · 화질"),
                         QStringLiteral("MP4 는 어느 재생기에서나 열리고, 원본은 암호화된 세그먼트를 그대로 묶어 증거로 제출합니다."),
                         QStringLiteral("MP4 기본 = 재인코딩 없는 리먹스(화질 손실 없음), 복호화 반출이므로 사유 필수 · 관리자 설정에 따라 "
                                        "결재. 원본 = .nvb + 내보내기 비밀번호로 감싼 키 + 전용 재생기 + SHA-256 목록(저장 DEK 는 패키지에 "
                                        "없음), 비밀번호는 받는 쪽에 따로 전달. 서브 화질은 이중 스트림으로 녹화한 카메라만 고를 수 "
                                        "있습니다."),
                         c4));
  fmt_mp4_ = choiceButton(QStringLiteral("S23-04-mp4"), QStringLiteral("표준 MP4"),
                          QStringLiteral("복호화 · 어느 재생기나 · 사유 필수"), c4);
  fmt_nvb_ = choiceButton(QStringLiteral("S23-04-nvb"), QStringLiteral("암호화 원본 + 전용 재생기"),
                          QStringLiteral("원본 그대로 · 증거 제출용"), c4);
  auto* fgroup = new QButtonGroup(this);
  fgroup->addButton(fmt_mp4_);
  fgroup->addButton(fmt_nvb_);
  fmt_mp4_->setChecked(true);
  connect(fgroup, &QButtonGroup::buttonClicked, this, &DownloadPage::refresh);
  c4l->addWidget(fmt_mp4_);
  c4l->addWidget(fmt_nvb_);
  password_box_ = new QWidget(c4);
  auto* pc = new QVBoxLayout(password_box_);
  pc->setContentsMargins(0, 0, 0, 0);
  pc->setSpacing(m::kSpaceSm);
  password_ = new QLineEdit(password_box_);
  password_->setObjectName(QStringLiteral("S23-04-password"));
  password_->setEchoMode(QLineEdit::Password);
  password_->setAccessibleName(QStringLiteral("내보내기 비밀번호 필수"));
  connect(password_, &QLineEdit::textChanged, this, &DownloadPage::refresh);
  QLabel* pl = fieldLabel(QStringLiteral("내보내기 비밀번호"), password_box_);
  pl->setBuddy(password_);
  pc->addWidget(pl);
  pc->addWidget(password_);
  pc->addWidget(mutedLabel(QStringLiteral("받는 쪽에 따로 전달 · 9자 이상"), password_box_, m::kTextXs));
  c4l->addWidget(password_box_);
  stream_ = new QComboBox(c4);
  stream_->setObjectName(QStringLiteral("S23-04-stream"));
  stream_->addItem(QStringLiteral("메인 — 원본 화질"), QStringLiteral("main"));
  stream_->addItem(QStringLiteral("서브 — 이중 스트림 카메라만"), QStringLiteral("sub"));
  connect(stream_, &QComboBox::currentIndexChanged, this, &DownloadPage::refresh);
  QLabel* ql = fieldLabel(QStringLiteral("화질"), c4);
  ql->setBuddy(stream_);
  c4l->addWidget(ql);
  c4l->addWidget(stream_);
  c4l->addStretch(1);
  pair->addWidget(c4, 1);

  // S23-05 파일 나누기 · S23-06 옵션
  QFrame* c5 = card(form, QStringLiteral("S23-05-card"));
  auto* c5l = new QVBoxLayout(c5);
  c5l->setContentsMargins(m::kSpaceLg + m::kSpace2xs, m::kSpaceLg, m::kSpaceLg + m::kSpace2xs, m::kSpaceLg);
  c5l->setSpacing(m::kSpaceMd);
  c5l->addLayout(headRow(QStringLiteral("파일 나누기"), QStringLiteral("S23-05 파일 나누기"),
                         QStringLiteral("카메라별로 정한 길이 · 크기마다 파일을 나눕니다."),
                         QStringLiteral("공백에서 끊기를 끄면 파일 안에서 시각이 건너뜁니다. 파일 이름 = 카메라_날짜_시작-끝."), c5));
  auto* split = new QHBoxLayout;
  split->setSpacing(m::kSpaceMd);
  unit_ = new QComboBox(c5);
  unit_->setObjectName(QStringLiteral("S23-05-unit"));
  unit_->addItem(QStringLiteral("60분"), 60);
  unit_->addItem(QStringLiteral("30분"), 30);
  unit_->addItem(QStringLiteral("나누지 않음"), 0);
  max_ = new QComboBox(c5);
  max_->setObjectName(QStringLiteral("S23-05-max"));
  max_->addItem(QStringLiteral("4 GB"), 4 * kGB);
  max_->addItem(QStringLiteral("2 GB"), 2 * kGB);
  max_->addItem(QStringLiteral("제한 없음"), 0LL);
  QLabel* ul = fieldLabel(QStringLiteral("단위"), c5);
  ul->setBuddy(unit_);
  QLabel* ml = fieldLabel(QStringLiteral("최대"), c5);
  ml->setBuddy(max_);
  split->addWidget(ul);
  split->addWidget(unit_);
  split->addWidget(ml);
  split->addWidget(max_);
  split->addStretch();
  c5l->addLayout(split);
  gap_ = new QCheckBox(QStringLiteral("공백에서 끊기"), c5);
  gap_->setObjectName(QStringLiteral("S23-05-gap"));
  gap_->setChecked(true);
  c5l->addWidget(gap_);
  name_preview_ = mutedLabel(QString(), c5);
  name_preview_->setObjectName(QStringLiteral("S23-05-name"));
  name_preview_->setFont(ui::monoFont(m::kTextXs));
  name_preview_->setWordWrap(true);
  c5l->addWidget(name_preview_);
  for (QComboBox* c : {unit_, max_}) connect(c, &QComboBox::currentIndexChanged, this, &DownloadPage::refresh);
  connect(gap_, &QCheckBox::toggled, this, &DownloadPage::refresh);

  auto* opts_box = new QWidget(c5);
  opts_box->setObjectName(QStringLiteral("S23-split-options"));
  opts_box->setAttribute(Qt::WA_StyledBackground);
  auto* ol = new QVBoxLayout(opts_box);
  ol->setContentsMargins(0, m::kSpaceMd, 0, 0);
  ol->setSpacing(m::kSpaceMd);
  ol->addLayout(headRow(QStringLiteral("옵션"), QStringLiteral("S23-06 옵션"),
                        QStringLiteral("워터마크 · 가림은 영상 픽셀을 바꾸므로 그 작업만 디코딩 · 재인코딩합니다."),
                        QStringLiteral("시각 자막은 별도 자막 트랙이라 재인코딩이 없습니다. 워터마크(사용자 · 내보낸 시각)는 영상에 새겨 지울 "
                                       "수 없게 합니다. 가림은 S22 에서 정한 마스크 영역을 입힙니다. 가림을 적용하지 못하면 작업을 실패로 "
                                       "끝내고 원본을 대신 내보내지 않습니다. 원본 형식에는 넣을 수 없습니다."),
                        opts_box));
  auto* opts = new QHBoxLayout;
  opts->setSpacing(m::kSpaceSm);
  subs_ = new CheckChip(QStringLiteral("시각 자막"), opts_box);
  subs_->setObjectName(QStringLiteral("S23-06-subs"));
  subs_->setChecked(true);
  wm_ = new CheckChip(QStringLiteral("워터마크"), opts_box);
  wm_->setObjectName(QStringLiteral("S23-06-wm"));
  mask_ = new CheckChip(QStringLiteral("가림"), opts_box);
  mask_->setObjectName(QStringLiteral("S23-06-mask"));
  mask_->setToolTip(QStringLiteral("S22 에서 정한 마스크 영역"));
  for (CheckChip* c : {subs_, wm_, mask_}) {
    c->setSmall(true);
    opts->addWidget(c);
    connect(c, &QToolButton::toggled, this, &DownloadPage::refresh);
  }
  opts->addStretch();
  ol->addLayout(opts);
  processing_ = new NoticeBox(opts_box);
  processing_->setObjectName(QStringLiteral("S23-06-path"));
  ol->addWidget(processing_);
  c5l->addWidget(opts_box);
  c5l->addStretch(1);
  pair->addWidget(c5, 1);
  col->addLayout(pair);

  // S23-07 사유 · 저장 위치 | 예상 · 결재 · 시작
  auto* foot = new QHBoxLayout;
  foot->setSpacing(m::kSpaceLg + m::kSpace2xs);
  auto* left = new QVBoxLayout;
  left->setSpacing(m::kSpaceSm);
  QHBoxLayout* rh = headRow(QStringLiteral("반출 사유"), QStringLiteral("S23-07 사유 · 저장 · 결재"),
                            QStringLiteral("사유는 반출 대장에 남습니다. MP4 처럼 복호화해 나가는 반출은 결재가 필요합니다."),
                            QStringLiteral("결재가 필요하면 대기열에 결재 대기로 올라가고, 승인되면 자동으로 준비가 시작됩니다. 결재 · 종결은 "
                                           "S5 반출 요청 탭에서, 감사 화면(S20)은 조회만 합니다. 동시 작업은 사용자당 2개."),
                            form);
  auto* req = new QLabel(QStringLiteral("필수"), form);
  req->setProperty("tone", QStringLiteral("req"));
  headAdd(rh, req);
  left->addLayout(rh);
  reason_ = new QLineEdit(form);
  reason_->setObjectName(QStringLiteral("S23-07-reason"));
  reason_->setPlaceholderText(QStringLiteral("예: 10/21 야간 외곽 침입 확인"));
  reason_->setAccessibleName(QStringLiteral("반출 사유 필수"));
  connect(reason_, &QLineEdit::textChanged, this, &DownloadPage::refresh);
  left->addWidget(reason_);
  auto* place = new QHBoxLayout;
  place->setSpacing(m::kSpaceMd);
  folder_ = new QLineEdit(QDir::toNativeSeparators(deps_.folder), form);
  folder_->setObjectName(QStringLiteral("S23-07-folder"));
  folder_->setFont(ui::monoFont(m::kTextSm));
  folder_->setAccessibleName(QStringLiteral("저장 위치 필수"));
  connect(folder_, &QLineEdit::textChanged, this, &DownloadPage::refresh);
  QLabel* fl = fieldLabel(QStringLiteral("저장 위치"), form);
  fl->setBuddy(folder_);
  place->addWidget(fl);
  place->addWidget(folder_, 1);
  QPushButton* browse = ui::kit::secondaryButton(QStringLiteral("찾아보기"), form);
  browse->setObjectName(QStringLiteral("S23-07-browse"));
  connect(browse, &QPushButton::clicked, this, [this] {
    const QString dir = QFileDialog::getExistingDirectory(this, QStringLiteral("저장 위치"), folder_->text());
    if (!dir.isEmpty()) folder_->setText(QDir::toNativeSeparators(dir));
  });
  place->addWidget(browse);
  left->addLayout(place);
  foot->addLayout(left, 1);
  auto* right = new QVBoxLayout;
  right->setSpacing(m::kSpaceSm);
  right->addStretch(1);
  estimate_label_ = new QLabel(form);
  estimate_label_->setObjectName(QStringLiteral("S23-07-estimate"));
  estimate_label_->setFont(ui::uiFont(m::kTextSm));
  approval_ = new StatusLabel(form);
  approval_->setObjectName(QStringLiteral("S23-07-approval"));
  start_ = ui::kit::primaryButton(QStringLiteral("다운로드 시작"), form);
  start_->setObjectName(QStringLiteral("S23-07-start"));
  connect(start_, &QPushButton::clicked, this, &DownloadPage::start);
  right->addWidget(estimate_label_, 0, Qt::AlignRight);
  right->addWidget(approval_, 0, Qt::AlignRight);
  right->addWidget(start_, 0, Qt::AlignRight);
  foot->addLayout(right);
  col->addLayout(foot);
  problem_ = new QLabel(form);
  problem_->setObjectName(QStringLiteral("S23-problem"));
  problem_->setProperty("tone", QStringLiteral("warn"));
  problem_->setFont(ui::uiFont(m::kTextSm));
  problem_->setWordWrap(true);
  problem_->setAlignment(Qt::AlignRight);
  col->addWidget(problem_);
  col->addStretch();
  return form;
}

QWidget* DownloadPage::buildQueue() {
  auto* panel = new QWidget;
  panel->setObjectName(QStringLiteral("S23-08"));
  panel->setAttribute(Qt::WA_StyledBackground);
  panel->setFixedWidth(kQueueWidth);
  auto* col = new QVBoxLayout(panel);
  col->setContentsMargins(0, m::kSpaceMd + m::kSpace2xs, 0, m::kSpaceMd);
  col->setSpacing(m::kSpaceSm);
  auto* head = new ui::kit::SectionHeader(QStringLiteral("대기열"), ui::kit::SectionHeader::Level::Panel, panel);
  head->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  head->setHelp(QStringLiteral("S23-08 다운로드 대기열"),
                QStringLiteral("옅은 막대 = 서버 준비, 진한 막대 = 받은 양. 준비된 파일부터 바로 받습니다."),
                QStringLiteral("◔ 준비 · ▼ 받는 중 · ↻ 이어받기(끊긴 곳부터 HTTP Range) · ⇄ 노드 전환(새 노드에서 구간을 다시 계산해 "
                               "보여 주고, 확인하면 재요청) · ✓ 검증 완료(SHA-256 일치) · ✕ 실패. 서버 보관 24시간."));
  queue_count_ = mutedLabel(QStringLiteral("0"), head, m::kTextSm);
  queue_count_->setObjectName(QStringLiteral("S23-08-count"));
  head->addWidget(queue_count_);
  col->addWidget(head);
  queue_list_ = new QWidget;
  queue_list_->setObjectName(QStringLiteral("S23-08-list"));
  queue_list_->setAttribute(Qt::WA_StyledBackground);
  queue_box_ = new QVBoxLayout(queue_list_);
  queue_box_->setContentsMargins(m::kSpaceLg, m::kSpaceXs, m::kSpaceLg, m::kSpaceXs);
  queue_box_->setSpacing(m::kSpaceMd + m::kSpace2xs);
  queue_box_->addStretch();
  auto* scroll = new QScrollArea(panel);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setWidget(queue_list_);
  col->addWidget(scroll, 1);
  queue_empty_ = mutedLabel(QStringLiteral("대기열이 비어 있습니다"), panel, m::kTextSm);
  queue_empty_->setObjectName(QStringLiteral("S23-08-empty"));
  queue_empty_->setAlignment(Qt::AlignCenter);
  col->addWidget(queue_empty_);
  return panel;
}

void DownloadPage::open(const OpenArgs& args) {
  if (!args.cameras.isEmpty()) setPicked(args.cameras);
  if (args.from_us > 0 && args.to_us > args.from_us) {
    building_ = true;
    setEditUs(from_, args.from_us, deps_.zone);
    setEditUs(to_, args.to_us, deps_.zone);
    building_ = false;
    quick_[static_cast<int>(Quick::Custom)]->setChecked(true);
  }
  if (!args.reason.isEmpty()) reason_->setText(args.reason);
  reload();
}

void DownloadPage::reload() {
  if (!deps_.rest) return;
  state_->showLoading();
  const quint64 gen = ++gen_;
  QPointer<DownloadPage> self(this);
  deps_.rest->get(kExports + QStringLiteral("?mine=1&limit=1"), [self, gen](net::ApiResult r) {
    if (!self || gen != self->gen_) return;
    if (!ui::kit::applyProbe(self->state_, ui::kit::classifyProbe(r), r,
                             {QStringLiteral("GET %1").arg(kExports), QStringLiteral("POST %1/estimate").arg(kExports),
                              QStringLiteral("POST %1").arg(kExports), QStringLiteral("GET %1/{id}/files/{n}").arg(kExports)},
                             QStringLiteral("EXPORT")))
      return;
    self->state_->showReady();
    self->loadCameras();
    self->refresh();
  });
}

void DownloadPage::loadCameras() {
  if (!deps_.rest) return;
  cam_state_->showLoading();
  QPointer<DownloadPage> self(this);
  deps_.rest->get(kCameras, [self](net::ApiResult r) {
    if (!self) return;
    if (!r.ok) return self->cam_state_->showError(QStringLiteral("카메라 목록을 불러오지 못했습니다"));
    self->cameras_ = camerasFromJson(r.body);
    // 지역은 이름만 쓴다 — 못 받으면 "지역 미지정" 한 묶음
    self->deps_.rest->get(kRegions, [self](net::ApiResult rr) {
      if (!self) return;
      self->regions_.clear();
      if (rr.ok && rr.body.is_array())
        for (const json& g : rr.body)
          if (g.is_object() && g.contains("id") && g["id"].is_string())
            self->regions_[qs(g["id"].get<std::string>())] = qs(g.value("name", std::string()));
      self->rebuildTree();
    });
  });
}

void DownloadPage::setPicked(const QStringList& cameras) {
  want_ = cameras;
  rebuildTree();
}

void DownloadPage::rebuildTree() {
  if (!tree_) return;
  const QStringList keep = tree_->topLevelItemCount() ? picked() : QStringList();
  QStringList want = want_.isEmpty() ? keep : want_;
  building_ = true;
  tree_->clear();
  QMap<QString, QTreeWidgetItem*> groups;
  const QColor dim = ui::ThemeManager::instance().color(u"tx4");
  for (const CameraInfo& c : cameras_) {
    const QString gname = regions_.value(c.region, c.region.isEmpty() ? QStringLiteral("지역 미지정") : c.region);
    QTreeWidgetItem*& g = groups[gname];
    if (!g) {
      g = new QTreeWidgetItem(tree_, {gname});
      g->setData(0, kRegionName, gname);
      g->setFlags(g->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsAutoTristate);
      g->setCheckState(0, Qt::Unchecked);
      g->setExpanded(true);
    }
    auto* it = new QTreeWidgetItem(g, {c.can_export ? c.name : QStringLiteral("%1  권한 없음").arg(c.name)});
    it->setData(0, Qt::UserRole, c.id);
    it->setData(0, kRegionName, c.name);
    if (c.can_export) {
      it->setFlags(it->flags() | Qt::ItemIsUserCheckable);
      it->setCheckState(0, want.contains(c.id) ? Qt::Checked : Qt::Unchecked);
    } else {
      // 숨기지 않고 비활성 + 툴팁(권한 규칙). 체크 값이 없는 자식이 있으면 지역의 "일부" 계산이 빈 값이 되어 Unchecked 를 둔다.
      it->setCheckState(0, Qt::Unchecked);
      it->setFlags(it->flags() & ~(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable));
      it->setToolTip(0, QStringLiteral("권한: EXPORT 필요"));
      it->setIcon(0, ui::colorIcon(QStringLiteral("lock-simple"), dim));
    }
  }
  markPartial();
  building_ = false;
  if (!cameras_.isEmpty()) want_.clear();  // 목록이 오기 전에 받은 의도는 목록이 온 뒤에 체크한다
  if (cameras_.isEmpty())
    cam_state_->showEmpty(QStringLiteral("볼 수 있는 카메라가 없습니다"), QStringLiteral("카메라 · 권한은 관리자에게 요청합니다"));
  else
    cam_state_->showReady();
  filterTree();
  refresh();
}

void DownloadPage::markPartial() {
  // 캔버스: 일부만 고른 폴더 옆 "일부"
  const bool was = building_;
  building_ = true;
  for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
    QTreeWidgetItem* g = tree_->topLevelItem(i);
    const QString name = g->data(0, kRegionName).toString();
    g->setText(0, g->checkState(0) == Qt::PartiallyChecked ? QStringLiteral("%1   일부").arg(name) : name);
  }
  building_ = was;
}

void DownloadPage::filterTree() {
  const QString q = search_->text().trimmed();
  for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
    QTreeWidgetItem* g = tree_->topLevelItem(i);
    int shown = 0;
    for (int k = 0; k < g->childCount(); ++k) {
      QTreeWidgetItem* it = g->child(k);
      const bool hit = q.isEmpty() || it->text(0).contains(q, Qt::CaseInsensitive) ||
                       g->data(0, kRegionName).toString().contains(q, Qt::CaseInsensitive);
      it->setHidden(!hit);
      shown += hit;
    }
    g->setHidden(!shown);
  }
}

QStringList DownloadPage::picked() const {
  QStringList out;
  for (int i = 0; i < tree_->topLevelItemCount(); ++i) {
    QTreeWidgetItem* g = tree_->topLevelItem(i);
    for (int k = 0; k < g->childCount(); ++k)
      if (g->child(k)->checkState(0) == Qt::Checked && (g->child(k)->flags() & Qt::ItemIsEnabled))
        out << g->child(k)->data(0, Qt::UserRole).toString();
  }
  return out;
}

void DownloadPage::applyQuick(Quick q) {
  const qint64 t = now();
  const QDate today = QDateTime::fromMSecsSinceEpoch(t / 1000, deps_.zone).date();
  auto midnight = [&](const QDate& d) { return QDateTime(d, QTime(0, 0), deps_.zone).toMSecsSinceEpoch() * 1000; };
  qint64 a = 0, b = 0;
  switch (q) {
    case Quick::LastHour: a = t - kHourUs; b = t; break;
    case Quick::Today: a = midnight(today); b = t; break;
    case Quick::Yesterday: a = midnight(today.addDays(-1)); b = midnight(today); break;
    case Quick::Custom: break;
  }
  quick_[static_cast<int>(q)]->setChecked(true);
  if (b > a) {
    building_ = true;
    setEditUs(from_, a, deps_.zone);
    setEditUs(to_, b, deps_.zone);
    building_ = false;
  }
  refresh();
}

ExportRequest DownloadPage::draft() const {
  ExportRequest r;
  r.origin = QStringLiteral("download");
  r.cameras = picked();
  r.from_us = editUs(from_, deps_.zone);
  r.to_us = editUs(to_, deps_.zone);
  r.stream = stream_->currentData().toString();
  r.format = fmt_nvb_->isChecked() ? Format::NvbPlayer : Format::Mp4;
  r.split_minutes = unit_->currentData().toInt();
  r.split_max_bytes = max_->currentData().toLongLong();
  r.split_on_gap = gap_->isChecked();
  const bool mp4 = r.format == Format::Mp4;
  r.subtitles = mp4 && subs_->isChecked();
  r.watermark = !mp4 ? Watermark::None : wm_->isChecked() ? Watermark::BurnIn : r.subtitles ? Watermark::Subtitle : Watermark::None;
  r.mask = mp4 && mask_->isChecked();
  r.reason = reason_->text();
  r.password = mp4 ? QString() : password_->text();
  return r;
}

QString DownloadPage::problem() const {
  const ExportRequest r = draft();
  QString p = validate(r);
  if (!p.isEmpty()) return p;
  if (r.stream == QLatin1String("sub"))
    for (const CameraInfo& c : cameras_)
      if (r.cameras.contains(c.id) && !c.dual) return QStringLiteral("서브 화질은 이중 스트림 녹화 카메라만 됩니다 — %1").arg(c.name);
  if (folder_->text().trimmed().isEmpty()) return QStringLiteral("저장 위치를 고릅니다");
  if (deps_.queue && deps_.queue->activeCount() >= kMaxActivePerUser)
    return QStringLiteral("동시 작업은 사용자당 %1개까지입니다 — 앞 작업이 끝나면 시작합니다").arg(kMaxActivePerUser);
  if (state_ && state_->state() != ui::kit::ScreenState::State::Ready) return QStringLiteral("서버 확인 전입니다");
  return {};
}

void DownloadPage::refresh() {
  if (!start_ || building_) return;
  const ExportRequest r = draft();
  const bool mp4 = r.format == Format::Mp4;
  const qint64 span = r.to_us - r.from_us;
  const bool overnight = QDateTime::fromMSecsSinceEpoch(r.from_us / 1000, deps_.zone).date() !=
                         QDateTime::fromMSecsSinceEpoch(r.to_us / 1000, deps_.zone).date();
  duration_->setText(span > 0 ? durationLabel(span) + (overnight ? QStringLiteral(" · 자정 넘김") : QString()) : QStringLiteral("—"));
  cam_count_->setText(QStringLiteral("%1대").arg(r.cameras.size()));
  QMap<QString, QString> names;
  for (const QString& id : r.cameras) names[id] = cameraName(id);
  estimate_->setQuery(r.cameras, names, r.from_us, r.to_us, r.stream);

  password_box_->setVisible(!mp4);
  // 워터마크 · 가림은 MP4 만(원본이면 숨기지 않고 비활성 + 툴팁) — 시각 자막도 MP4 트랙
  for (CheckChip* c : {subs_, wm_, mask_}) {
    c->setEnabled(mp4);
    c->setToolTip(mp4 ? (c == mask_ ? QStringLiteral("S22 에서 정한 마스크 영역") : QString()) : QStringLiteral("원본 형식에는 넣을 수 없습니다"));
  }
  processing_->setNotice(needsReencode(r) ? QStringLiteral("warn") : mp4 ? QStringLiteral("ok") : QStringLiteral("plain"), processingHead(r),
                         processingSub(r));
  name_preview_->setText(r.cameras.isEmpty() ? QStringLiteral("파일 이름 — 카메라_날짜_시작-끝")
                                             : fileNamePreview(cameraName(r.cameras.first()), r.from_us,
                                                               r.split_minutes > 0 ? std::min(r.to_us, r.from_us + qint64(r.split_minutes) * 60'000'000)
                                                                                   : r.to_us,
                                                               r.format, deps_.zone));

  const Estimate& e = estimate_->estimate();
  switch (estimate_->status()) {
    case EstimateView::Status::Ready:
      estimate_label_->setText(QStringLiteral("예상 %1 · 파일 %2개 · 약 %3분")
                                   .arg(sizeLabel(e.bytes()))
                                   .arg(e.files())
                                   .arg(estimatedMinutes(r)));
      break;
    case EstimateView::Status::Busy: estimate_label_->setText(QStringLiteral("예상 계산 중…")); break;
    default: estimate_label_->setText(QStringLiteral("예상 불가"));
  }
  // 캔버스 f.pick → needApprove = isMp4: MP4 는 "◔ 결재 필요" · [결재 요청], 원본은 "✓ 결재 불필요" · [다운로드 시작].
  // 결재 요청은 대기열에 ◔ 결재 대기 + [요청 취소] 로 올라가고, 승인되면 자동으로 준비 · 받기(서버 답을 따른다).
  const bool approval = expectsApproval(r);
  approval_->setText(approval ? QStringLiteral("◔ 결재 필요 — 승인되면 자동으로 준비") : QStringLiteral("✓ 결재 불필요"),
                     approval ? QStringLiteral("warn") : QStringLiteral("ok"));
  start_->setText(approval ? QStringLiteral("결재 요청") : QStringLiteral("다운로드 시작"));
  start_->setToolTip(approval ? QStringLiteral("결재자가 승인하면 서버가 준비하고 자동으로 받습니다") : QString());
  const QString p = problem();
  problem_->setText(p);
  problem_->setVisible(!p.isEmpty());
  start_->setEnabled(p.isEmpty());
}

ExportTask* DownloadPage::start() {
  if (!problem().isEmpty() || !deps_.queue) return nullptr;
  const ExportRequest r = draft();
  ExportTask* t = deps_.queue->add(r, QDir::fromNativeSeparators(folder_->text().trimmed()));
  emit notice(expectsApproval(r) ? QStringLiteral("결재 요청을 보냈습니다 — 승인되면 자동으로 준비해 받습니다")
                                 : QStringLiteral("다운로드를 대기열에 넣었습니다 — 서버가 준비하는 대로 받습니다"));
  return t;
}

void DownloadPage::rebuildQueue() {
  // 지우기 확인 단추(행 안)에서 불릴 수 있어 트리에서 떼고 나중에 지운다
  while (queue_box_->count() > 1) {
    QLayoutItem* it = queue_box_->takeAt(0);
    if (QWidget* w = it->widget()) {
      w->hide();
      w->setParent(nullptr);
      w->deleteLater();
    }
    delete it;
  }
  const QList<ExportTask*> tasks = deps_.queue ? deps_.queue->tasks() : QList<ExportTask*>{};
  int i = 0;
  for (ExportTask* t : tasks) {
    auto* row = new TaskRow(t, QStringLiteral("S23-08-job-%1").arg(i), deps_.zone, queue_list_, TaskRow::Style::Card);
    row->setCameraNames([this](const QString& id) { return cameraName(id); });
    connect(row, &TaskRow::ledgerRequested, this, [this] { emit intentRequested(QStringLiteral("export.requests"), {}); });
    connect(row, &TaskRow::removeRequested, this, [this, t] {
      if (deps_.queue) deps_.queue->remove(t);
    });
    queue_box_->insertWidget(i++, row);
  }
  queue_count_->setText(QString::number(tasks.size()));
  queue_empty_->setVisible(tasks.isEmpty());
}

void DownloadPage::refreshBanner() {
  const QString node = deps_.queue ? deps_.queue->switchedNode() : QString();
  banner_->setVisible(!node.isEmpty());
  banner_text_->setText(QStringLiteral("⇄ %1 로 전환됨").arg(node), QStringLiteral("act"));
  banner_time_->setText(QStringLiteral("%1 · 자동 재로그인 완료")
                            .arg(QDateTime::fromMSecsSinceEpoch(now() / 1000, deps_.zone).toString(QStringLiteral("HH:mm:ss"))));
}

qint64 DownloadPage::now() const { return deps_.now ? deps_.now() : QDateTime::currentMSecsSinceEpoch() * 1000; }

QString DownloadPage::cameraName(const QString& id) const {
  for (const CameraInfo& c : cameras_)
    if (c.id == id) return c.name;
  return id;
}

}  // namespace nvr::client::screens::exporting
