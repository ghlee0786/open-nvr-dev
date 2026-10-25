#include "screens/region_group/region_group_page.h"

#include <algorithm>
#include <optional>
#include <utility>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QTimer>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/camera_settings/settings_widgets.h"
#include "screens/health/health_widgets.h"
#include "screens/region_group/drop_tree.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::region_group {

namespace m = ui::metrics;
using camera_settings::Card;
using camera_settings::Tone;
using nlohmann::json;
using ui::kit::Probe;
using Where = DropTree::Where;

namespace {

const QString kRegions = QStringLiteral("/api/v1/regions");
const QString kGroups = QStringLiteral("/api/v1/groups");
const QString kCameras = QStringLiteral("/api/v1/cameras");
const QString kRoles = QStringLiteral("/api/v1/roles");
const QString kRegionManage = QStringLiteral("region.manage");
const QString kGroupManage = QStringLiteral("group.manage");
const QString kCameraManage = QStringLiteral("camera.manage");
const QString kUnassigned = QStringLiteral("미배치");
// 옮기기 전 볼 수 있는 사람 변화를 서버가 계산해 줘야 한다(사용자 · 역할 · 그룹 규칙을 모두 아는 곳)
const QString kAccessPreview = QStringLiteral("GET /api/v1/cameras/{id}/access-preview?region_id=");

QString failReason(const net::ApiResult& r, const QString& perm) {
  if (r.error.http_status == 0) return QStringLiteral("서버 응답 없음");
  if (r.error.http_status == 403) return QStringLiteral("권한 없음 · %1 필요").arg(perm);
  return r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status) : r.error.message;
}

QString permOf(const Op& op) {
  if (op.path.startsWith(kGroups)) return kGroupManage;
  if (op.path.startsWith(kCameras)) return kCameraManage;
  return kRegionManage;
}

QHBoxLayout* hbox(QWidget* parent = nullptr) {
  auto* row = new QHBoxLayout(parent);
  row->setSpacing(m::kSpaceMd);
  if (parent) row->setContentsMargins(0, 0, 0, 0);
  return row;
}

// 열 머리: 제목 · (덧붙임) · ? · 늘림 · 버튼 — 캔버스처럼 ? 는 제목 바로 뒤
QHBoxLayout* columnHead(QVBoxLayout* col, QWidget* parent, const QString& title, ui::HelpButton* help) {
  auto* head = new QFrame(parent);
  head->setProperty("colhead", true);
  head->setAttribute(Qt::WA_StyledBackground);
  head->setFixedHeight(m::kToolbar + 4);
  auto* row = hbox(head);
  row->setContentsMargins(m::kSpaceLg, 0, m::kSpaceLg, 0);
  auto* t = new QLabel(title, head);
  t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  row->addWidget(t);
  help->setParent(head);
  row->addWidget(help);
  row->addStretch(1);
  col->addWidget(head);
  return row;
}

DropTree* makeTree(const QString& name, const QString& accessible, QWidget* parent) {
  auto* t = new DropTree(parent);
  t->setObjectName(name);
  t->setAccessibleName(accessible);
  t->setProperty("s11tree", true);
  t->setIndentation(18);
  return t;
}

}  // namespace

RegionGroupPage::RegionGroupPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S11"));
  ui::kit::setThemedStyle(
      this, camera_settings::settingsStyle() +
                QStringLiteral(" QFrame[col=\"pn\"] { background: {{pn}}; border: none; border-right: 1px solid {{ln}}; }"
                               " QFrame[col=\"tb\"] { background: {{tb}}; border: none; border-right: 1px solid {{ln}}; }"
                               " QFrame[colhead=\"true\"] { background: transparent; border: none; border-bottom: 1px solid {{ln}}; }"
                               " QFrame[colhead=\"true\"] QLabel { background: transparent; }"
                               " QTreeWidget[s11tree=\"true\"] { background: transparent; border: none; }"
                               " QTreeWidget[s11tree=\"true\"]::item { min-height: %1px; }"
                               " QTreeWidget[s11tree=\"true\"]::item:selected { background: {{sel}}; color: {{tx}}; }"
                               " QFrame[camrow=\"true\"] { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %2px; }"
                               " QFrame[camrow=\"true\"] QLabel { background: transparent; border: none; }")
                    .arg(m::kRow)
                    .arg(m::kRadiusMd));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar());
  col->addWidget(buildFailBand());
  state_ = new ui::kit::ScreenState(buildBody(), this);
  state_->setObjectName(QStringLiteral("S11-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &RegionGroupPage::reload);
  col->addWidget(state_, 1);
  if (deps_.session)
    connect(deps_.session, &net::SessionManager::stateChanged, this, [this] {
      if (!loaded_) return;
      rebuildRegions();
      rebuildGroups();
      rebuildUnassigned();
      refreshDetail();
      refreshState();
    });
  refreshState();
}

// ---------------------------------------------------------------- 구성

QWidget* RegionGroupPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S11-head"));
  auto* title = new QLabel(QStringLiteral("지역 · 그룹"), bar);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  bar->addWidget(title);
  status_ = camera_settings::chipLabel(QStringLiteral("S11-status"), bar);
  bar->addWidget(status_);
  bar->addStretch();
  bar->setHelp(QStringLiteral("지역 · 그룹"),
               QStringLiteral("카메라를 지역 트리와 그룹에 끌어다 놓아 정리합니다. 카메라는 지역 1개와 그룹 여러 개에 들어갑니다."),
               QStringLiteral("권한 region.manage · group.manage 가 필요하며, 없으면 이 화면은 읽기 전용으로 열립니다(카메라를 지역에 "
                              "넣고 빼는 것은 camera.manage). 바꾼 것은 곧바로 서버에 반영됩니다. 순서는 끌어서 바꾸고, 모든 사용자의 "
                              "트리에 같은 순서로 보입니다. 이름은 F2 로 바꿉니다."));
  return bar;
}

QWidget* RegionGroupPage::buildFailBand() {
  fail_band_ = new QFrame(this);
  fail_band_->setObjectName(QStringLiteral("S11-failed"));
  fail_band_->setProperty("strip", QStringLiteral("bad"));
  fail_band_->setAttribute(Qt::WA_StyledBackground);
  fail_band_->setAccessibleName(QStringLiteral("저장 실패"));
  auto* row = new QHBoxLayout(fail_band_);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
  row->setSpacing(m::kSpaceMd + 2);
  auto* head = new QLabel(QStringLiteral("✕ 저장 실패"), fail_band_);
  head->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  health::setTone(head, Tone::Bad);
  row->addWidget(head);
  fail_what_ = new QLabel(fail_band_);
  fail_what_->setObjectName(QStringLiteral("S11-failed-what"));
  row->addWidget(fail_what_);
  fail_text_ = health::mutedLabel(QString(), fail_band_);
  fail_text_->setObjectName(QStringLiteral("S11-failed-text"));
  fail_text_->setFont(ui::uiFont(m::kTextSm));
  row->addWidget(fail_text_);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("저장 실패"), QStringLiteral("변경이 서버에 반영되지 않았습니다. 다른 사용자 화면에는 아직 이전 배치가 보입니다."),
      QStringLiteral("실패한 변경은 이 화면에 남아 있으니 다시 시도하거나 버립니다. 여러 요청으로 나뉜 변경(지역 삭제의 옮기기 "
                     "등)은 성공한 것까지 반영되어 있고 다시 시도하면 남은 것부터 보냅니다. 다른 관리자가 먼저 바꿔 충돌하면 "
                     "알리고 최신 상태를 다시 불러옵니다."),
      fail_band_));
  row->addStretch(1);
  auto* retry = ui::kit::secondaryButton(QStringLiteral("다시 시도"), fail_band_);
  retry->setObjectName(QStringLiteral("S11-retry"));
  connect(retry, &QPushButton::clicked, this, &RegionGroupPage::retry);
  row->addWidget(retry);
  auto* discard = ui::kit::ghostButton(QStringLiteral("변경 버리기"), fail_band_);
  discard->setObjectName(QStringLiteral("S11-discard"));
  connect(discard, &QPushButton::clicked, this, &RegionGroupPage::discard);
  row->addWidget(discard);
  fail_band_->hide();
  return fail_band_;
}

QWidget* RegionGroupPage::buildBody() {
  auto* body = new QWidget;
  body->setObjectName(QStringLiteral("S11-body"));
  auto* row = new QHBoxLayout(body);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(0);
  // 캔버스의 flex 비율(320 · 280 · 240~290 · 나머지)
  row->addWidget(buildRegionColumn(body), 32);
  row->addWidget(buildGroupColumn(body), 28);
  row->addWidget(buildUnassignedColumn(body), 24);
  row->addWidget(buildDetail(body), 50);
  return body;
}

QWidget* RegionGroupPage::buildRegionColumn(QWidget* parent) {
  auto* frame = new QFrame(parent);
  frame->setObjectName(QStringLiteral("S11-01"));
  frame->setProperty("col", QStringLiteral("pn"));
  frame->setAttribute(Qt::WA_StyledBackground);
  frame->setMinimumWidth(240);
  auto* col = new QVBoxLayout(frame);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  QHBoxLayout* head = columnHead(
      col, frame, QStringLiteral("지역"),
      new ui::HelpButton(QStringLiteral("지역 트리"),
                         QStringLiteral("지역 계층을 만듭니다. 오른쪽 숫자는 하위를 포함한 카메라 수입니다."),
                         QStringLiteral("노드를 끌어 다른 노드 안(가운데)으로 옮기거나 위 · 아래 가장자리에 놓아 순서를 바꿉니다. 카메라를 "
                                        "다른 지역으로 옮기면 그 카메라를 볼 수 있는 사람이 바뀔 수 있어 확인을 받습니다. 지역 권한은 "
                                        "하위 지역 전체에 상속됩니다. 이름은 F2, 삭제는 Delete. 지역 유형(사이트 · 건물 · 층 · 구역 · "
                                        "호실)은 서버 준비 중입니다.")));
  add_region_ = ui::kit::secondaryButton(QStringLiteral("+ 하위 지역"), frame);
  add_region_->setObjectName(QStringLiteral("S11-01-add"));
  connect(add_region_, &QPushButton::clicked, this, &RegionGroupPage::addRegion);
  head->addWidget(add_region_);
  region_tree_ = makeTree(QStringLiteral("S11-01-tree"), QStringLiteral("지역"), frame);
  region_tree_->setHandler([this](const DropTree::Drag& d, QTreeWidgetItem* t, Where w, bool drop) {
    return regionDrop(d.kind, d.id, t, int(w), drop);
  });
  col->addWidget(region_tree_, 1);
  connect(region_tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* it) {
    if (filling_ || !it || it->data(0, kKindRole).toChar() != QLatin1Char('r')) return;
    selectRegion(it->data(0, kIdRole).toString());
  });
  connect(region_tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* it, int column) {
    if (filling_ || column != 0 || it->data(0, kKindRole).toChar() != QLatin1Char('r')) return;
    renameRegion(it->data(0, kIdRole).toString(), it->text(0));
  });
  auto remember = [this](QTreeWidgetItem* it, bool collapsed) {
    if (filling_) return;
    const QString key = it->data(0, kKindRole).toChar() + it->data(0, kIdRole).toString();
    if (collapsed)
      collapsed_.insert(key);
    else
      collapsed_.remove(key);
  };
  connect(region_tree_, &QTreeWidget::itemCollapsed, this, [remember](QTreeWidgetItem* it) { remember(it, true); });
  connect(region_tree_, &QTreeWidget::itemExpanded, this, [remember](QTreeWidgetItem* it) { remember(it, false); });
  auto* del = new QShortcut(QKeySequence::Delete, region_tree_);
  del->setContext(Qt::WidgetShortcut);
  connect(del, &QShortcut::activated, this, [this] {
    QTreeWidgetItem* it = region_tree_->currentItem();
    if (it && it->data(0, kKindRole).toChar() == QLatin1Char('r')) askDeleteRegion();
  });
  return frame;
}

QWidget* RegionGroupPage::buildGroupColumn(QWidget* parent) {
  auto* frame = new QFrame(parent);
  frame->setObjectName(QStringLiteral("S11-02"));
  frame->setProperty("col", QStringLiteral("pn"));
  frame->setAttribute(Qt::WA_StyledBackground);
  frame->setMinimumWidth(220);
  auto* col = new QVBoxLayout(frame);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  QHBoxLayout* head = columnHead(
      col, frame, QStringLiteral("그룹"),
      new ui::HelpButton(QStringLiteral("그룹"),
                         QStringLiteral("지역과 상관없이 업무 단위로 카메라를 묶습니다. 한 카메라가 여러 그룹에 들어갈 수 있습니다."),
                         QStringLiteral("카메라를 지역 트리 · 미배치 · 다른 그룹에서 끌어다 그룹에 놓거나 [카메라 배정…] 으로 고릅니다. "
                                        "그룹은 위 · 아래 가장자리에 놓아 순서를 바꿉니다. 그룹은 권한 범위로도 쓸 수 있습니다. "
                                        "카메라를 그룹에서 빼도(Delete) 지역 배치와 녹화는 그대로입니다. 그룹 안의 그룹은 서버 준비 중입니다.")));
  add_group_ = ui::kit::secondaryButton(QStringLiteral("+ 그룹"), frame);
  add_group_->setObjectName(QStringLiteral("S11-02-add"));
  connect(add_group_, &QPushButton::clicked, this, &RegionGroupPage::addGroup);
  head->addWidget(add_group_);
  group_tree_ = makeTree(QStringLiteral("S11-02-tree"), QStringLiteral("그룹"), frame);
  group_tree_->setHandler([this](const DropTree::Drag& d, QTreeWidgetItem* t, Where w, bool drop) {
    return groupDrop(d.kind, d.id, t, int(w), drop);
  });
  col->addWidget(group_tree_, 1);
  connect(group_tree_, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* it) {
    if (filling_ || !it) return;
    QTreeWidgetItem* g = it->data(0, kKindRole).toChar() == QLatin1Char('g') ? it : it->parent();
    if (g) selectGroup(g->data(0, kIdRole).toString());
  });
  connect(group_tree_, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem* it, int column) {
    if (filling_ || column != 0 || it->data(0, kKindRole).toChar() != QLatin1Char('g')) return;
    renameGroup(it->data(0, kIdRole).toString(), it->text(0));
  });
  auto remember = [this](QTreeWidgetItem* it, bool collapsed) {
    if (filling_) return;
    const QString key = QStringLiteral("g") + it->data(0, kIdRole).toString();
    if (collapsed)
      collapsed_.insert(key);
    else
      collapsed_.remove(key);
  };
  connect(group_tree_, &QTreeWidget::itemCollapsed, this, [remember](QTreeWidgetItem* it) { remember(it, true); });
  connect(group_tree_, &QTreeWidget::itemExpanded, this, [remember](QTreeWidgetItem* it) { remember(it, false); });
  auto* del = new QShortcut(QKeySequence::Delete, group_tree_);
  del->setContext(Qt::WidgetShortcut);
  connect(del, &QShortcut::activated, this, [this] {
    QTreeWidgetItem* it = group_tree_->currentItem();
    if (!it) return;
    if (it->data(0, kKindRole).toChar() == QLatin1Char('g')) return void(askDeleteGroup());
    if (it->parent()) removeFromGroup(it->parent()->data(0, kIdRole).toString(), it->data(0, kIdRole).toString());
  });
  auto* foot = new QHBoxLayout;
  foot->setContentsMargins(m::kSpaceLg, m::kSpaceSm, m::kSpaceLg, m::kSpaceMd);
  foot->setSpacing(m::kSpaceSm);
  members_ = ui::kit::secondaryButton(QStringLiteral("카메라 배정…"), frame);
  members_->setObjectName(QStringLiteral("S11-02-members"));
  connect(members_, &QPushButton::clicked, this, [this] { askGroupMembers(); });
  foot->addWidget(members_);
  foot->addStretch(1);
  delete_group_ = ui::kit::ghostButton(QStringLiteral("그룹 삭제"), frame);
  delete_group_->setObjectName(QStringLiteral("S11-02-delete"));
  connect(delete_group_, &QPushButton::clicked, this, [this] { askDeleteGroup(); });
  foot->addWidget(delete_group_);
  col->addLayout(foot);
  return frame;
}

QWidget* RegionGroupPage::buildUnassignedColumn(QWidget* parent) {
  auto* frame = new QFrame(parent);
  frame->setObjectName(QStringLiteral("S11-03"));
  frame->setProperty("col", QStringLiteral("tb"));
  frame->setAttribute(Qt::WA_StyledBackground);
  frame->setMinimumWidth(200);
  frame->setMaximumWidth(290);
  unassigned_column_ = frame;
  auto* col = new QVBoxLayout(frame);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  auto* help = new ui::HelpButton(
      QStringLiteral("미배치 카메라"), QStringLiteral("지역이 없는 카메라입니다. 지역 트리로 끌어다 놓으세요."),
      QStringLiteral("미배치 카메라는 지역 권한으로 볼 수 없어 관리자에게만 보입니다. 녹화는 배치와 상관없이 등록 즉시 시작합니다. 조사에 "
                     "실패한 카메라도 배치는 할 수 있습니다. 지역 트리의 카메라를 여기에 놓으면 미배치로 돌립니다. 카메라가 알린 "
                     "위치(Scopes location)로 제안하는 기능은 서버 준비 중입니다."));
  QHBoxLayout* head = columnHead(col, frame, kUnassigned, help);
  unassigned_count_ = new QLabel(frame);
  unassigned_count_->setObjectName(QStringLiteral("S11-03-count"));
  unassigned_count_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  health::setTone(unassigned_count_, Tone::Warn);
  head->insertWidget(1, unassigned_count_);
  unassigned_ = makeTree(QStringLiteral("S11-03-list"), QStringLiteral("미배치 카메라"), frame);
  unassigned_->setRootIsDecorated(false);
  unassigned_->setHandler([this](const DropTree::Drag& d, QTreeWidgetItem*, Where, bool drop) {
    return unassignedDrop(d.kind, d.id, drop);
  });
  col->addWidget(unassigned_, 1);
  connect(unassigned_, &QTreeWidget::currentItemChanged, this, [this] { refreshState(); });
  auto* foot = new QHBoxLayout;
  foot->setContentsMargins(m::kSpaceLg, m::kSpaceSm, m::kSpaceLg, m::kSpaceMd);
  assign_ = ui::kit::secondaryButton(QStringLiteral("고른 지역에 배치…"), frame);
  assign_->setObjectName(QStringLiteral("S11-03-assign"));
  connect(assign_, &QPushButton::clicked, this, [this] {
    if (QTreeWidgetItem* it = unassigned_->currentItem()) askMoveCamera(it->data(0, kIdRole).toString(), region_);
  });
  foot->addWidget(assign_, 1);
  col->addLayout(foot);
  return frame;
}

QWidget* RegionGroupPage::buildDetail(QWidget* parent) {
  auto* scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  auto* body = new QWidget(scroll);
  body->setObjectName(QStringLiteral("S11-04"));
  auto* col = new QVBoxLayout(body);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceXl, m::kSpaceXl, m::kSpaceXl);
  col->setSpacing(m::kSpaceLg + 2);

  auto* head = hbox();
  detail_name_ = new QLabel(body);
  detail_name_->setObjectName(QStringLiteral("S11-04-title"));
  detail_name_->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  head->addWidget(detail_name_);
  detail_path_ = health::mutedLabel(QString(), body);
  detail_path_->setObjectName(QStringLiteral("S11-04-path"));
  head->addWidget(detail_path_);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("지역 상세"), QStringLiteral("이름을 바꾸고, 이 지역의 카메라와 권한 규칙을 확인합니다."),
      QStringLiteral("이름을 바꿔도 권한 규칙은 지역 ID 로 묶여 있어 그대로 유지됩니다. 이름은 Enter 나 칸을 떠날 때 저장됩니다. "
                     "유형 · 평면도 연결은 서버 준비 중입니다(평면도는 E-map 에서 카메라 아이콘과 함께 편집)."),
      body));
  head->addStretch(1);
  delete_region_ = ui::kit::ghostButton(QStringLiteral("지역 삭제"), body);
  delete_region_->setObjectName(QStringLiteral("S11-05"));
  connect(delete_region_, &QPushButton::clicked, this, [this] { askDeleteRegion(); });
  head->addWidget(delete_region_);
  col->addLayout(head);

  auto* kv = new QGridLayout;
  kv->setHorizontalSpacing(m::kSpaceLg);
  kv->setVerticalSpacing(m::kSpaceMd + 2);
  kv->setColumnMinimumWidth(0, 72);
  int r = 0;
  auto label = [&](const QString& text) { kv->addWidget(camera_settings::fieldLabel(text, body), r, 0); };
  label(QStringLiteral("이름"));
  name_edit_ = new QLineEdit(body);
  name_edit_->setObjectName(QStringLiteral("S11-04-edit"));
  name_edit_->setAccessibleName(QStringLiteral("지역 이름"));
  name_edit_->setMaximumWidth(320);
  connect(name_edit_, &QLineEdit::editingFinished, this, [this] {
    if (!filling_ && !name_region_.isEmpty()) renameRegion(name_region_, name_edit_->text());
  });
  kv->addWidget(name_edit_, r++, 1, Qt::AlignLeft);
  label(QStringLiteral("유형"));
  type_ = new QComboBox(body);
  type_->setObjectName(QStringLiteral("S11-04-type"));
  type_->setAccessibleName(QStringLiteral("지역 유형"));
  for (const char* t : {"—", "사이트", "건물", "층", "구역", "호실"}) type_->addItem(QString::fromUtf8(t));
  type_->setEnabled(false);
  type_->setToolTip(QStringLiteral("서버 준비 중 — 지역에 유형(type) 필드가 없습니다"));
  type_->setMinimumWidth(160);
  kv->addWidget(type_, r++, 1, Qt::AlignLeft);
  label(QStringLiteral("카메라"));
  count_ = new QLabel(body);
  count_->setObjectName(QStringLiteral("S11-04-count"));
  kv->addWidget(count_, r++, 1);
  label(QStringLiteral("평면도"));
  auto* map = health::mutedLabel(QStringLiteral("서버 준비 중"), body);
  map->setObjectName(QStringLiteral("S11-04-map"));
  map->setToolTip(QStringLiteral("지역에 평면도 연결(map_id) 필드가 없습니다"));
  kv->addWidget(map, r++, 1);
  label(QStringLiteral("권한 규칙"));
  auto* rules_row = hbox();
  rules_ = new QLabel(body);
  rules_->setObjectName(QStringLiteral("S11-04-rules"));
  rules_row->addWidget(rules_);
  rules_link_ = ui::kit::ghostButton(QStringLiteral("보기"), body);
  rules_link_->setObjectName(QStringLiteral("S11-04-rules-open"));
  connect(rules_link_, &QPushButton::clicked, this,
          [this] { emit intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("roles")}}); });
  rules_row->addWidget(rules_link_);
  rules_row->addStretch(1);
  kv->addLayout(rules_row, r++, 1);
  kv->setColumnStretch(1, 1);
  col->addLayout(kv);

  auto* cams_title = camera_settings::fieldLabel(QStringLiteral("이 지역의 카메라"), body);
  cams_title->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  col->addWidget(cams_title);
  cams_box_ = new QWidget(body);
  cams_box_->setObjectName(QStringLiteral("S11-04-cams"));
  cams_ = new QVBoxLayout(cams_box_);
  cams_->setContentsMargins(0, 0, 0, 0);
  cams_->setSpacing(m::kSpaceSm);
  col->addWidget(cams_box_);
  col->addStretch(1);
  scroll->setWidget(body);

  detail_state_ = new ui::kit::ScreenState(scroll, parent);
  detail_state_->setObjectName(QStringLiteral("S11-04-state"));
  connect(detail_state_, &ui::kit::ScreenState::actionRequested, this, &RegionGroupPage::addRegion);
  return detail_state_;
}

// ---------------------------------------------------------------- 불러오기

// 자식 위젯은 이 객체의 멤버가 소멸된 뒤 ~QWidget 에서 지워진다. 포커스를 쥔 이름 칸이 지워질 때 나오는
// editingFinished(포커스 잃음) 같은 신호가 이미 소멸된 멤버를 만지는 람다로 가지 않게 먼저 끊는다.
RegionGroupPage::~RegionGroupPage() {
  for (QObject* child : findChildren<QObject*>()) child->disconnect(this);
}

void RegionGroupPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  // 다른 관리자가 바꾼 것을 보이게 열 때마다 새로 받는다(보내는 중 · 실패해 남은 변경이 있으면 그대로 둔다)
  if (!busy_ && pending_.isEmpty()) reload();
}

void RegionGroupPage::reload() {
  if (!deps_.rest) return;
  if (!loaded_) state_->showLoading();
  const int gen = ++generation_;
  waiting_ = 4;
  QPointer<RegionGroupPage> self(this);
  auto fetch = [this, self, gen](const QString& path, net::ApiResult RegionGroupPage::*slot) {
    deps_.rest->get(path, [self, gen, slot](net::ApiResult r) {
      if (!self || gen != self->generation_) return;
      (*self).*slot = std::move(r);
      if (--self->waiting_ == 0) self->finishLoad();
    });
  };
  fetch(kRegions, &RegionGroupPage::load_regions_);
  fetch(kGroups, &RegionGroupPage::load_groups_);
  fetch(kCameras, &RegionGroupPage::load_cameras_);
  fetch(kRoles, &RegionGroupPage::load_roles_);
}

void RegionGroupPage::finishLoad() {
  const QStringList endpoints{QStringLiteral("GET · POST /api/v1/regions"), QStringLiteral("PUT · DELETE /api/v1/regions/{id}"),
                              QStringLiteral("GET · POST /api/v1/groups"), QStringLiteral("PUT · DELETE /api/v1/groups/{id}"),
                              QStringLiteral("PUT /api/v1/groups/{id}/members")};
  if (!ui::kit::applyProbe(state_, ui::kit::classifyProbe(load_regions_), load_regions_, endpoints, kRegionManage)) return;
  if (!ui::kit::applyProbe(state_, ui::kit::classifyProbe(load_groups_), load_groups_, endpoints, kGroupManage)) return;
  if (!load_cameras_.ok) {
    if (load_cameras_.status == 403) return state_->showNoPermission(QStringLiteral("카메라 보기"));
    return state_->showError(QStringLiteral("카메라 목록을 받지 못했습니다 — %1").arg(failReason(load_cameras_, kCameraManage)));
  }
  // 역할 목록은 role.manage 가 있어야 받는다 — 없으면 권한 규칙 수만 "확인 못 함"
  roles_status_ = load_roles_.ok ? 200 : load_roles_.status;
  roles_ = load_roles_.ok ? load_roles_.body : json();
  region_list_ = regionsFromJson(load_regions_.body);
  index_ = RegionIndex(region_list_);
  groups_ = groupsFromJson(load_groups_.body);
  cameras_ = camerasFromJson(load_cameras_.body);
  std::stable_sort(cameras_.begin(), cameras_.end(), [](const Camera& a, const Camera& b) { return a.name < b.name; });
  if (!select_after_region_.isEmpty() && index_.find(select_after_region_)) region_ = select_after_region_;
  if (!select_after_group_.isEmpty() && group(select_after_group_)) group_ = select_after_group_;
  if (!index_.find(region_)) {
    const QStringList top = index_.children(QString());
    region_ = top.isEmpty() ? QString() : top.first();
  }
  if (!group(group_)) group_ = groups_.isEmpty() ? QString() : groups_.first().id;
  const bool new_region = !select_after_region_.isEmpty() && region_ == select_after_region_;
  const bool new_group = !select_after_group_.isEmpty() && group_ == select_after_group_;
  select_after_region_.clear();
  select_after_group_.clear();
  loaded_ = true;
  rebuildRegions();
  rebuildGroups();
  rebuildUnassigned();
  refreshDetail();
  state_->showReady();
  refreshState();
  // 새로 만든 것은 곧바로 이름을 고치게
  if (new_region && isVisible()) {
    name_edit_->setFocus();
    name_edit_->selectAll();
  }
  if (new_group && isVisible())
    if (QTreeWidgetItem* it = group_tree_->findItem(QLatin1Char('g'), group_)) group_tree_->editItem(it, 0);
}

// ---------------------------------------------------------------- 그리기

void RegionGroupPage::rebuildRegions() {
  filling_ = true;
  region_tree_->clear();
  const bool editable = canEditRegions();
  std::function<void(QTreeWidgetItem*, const QString&)> add = [&](QTreeWidgetItem* parent, const QString& id) {
    const Region* r = index_.find(id);
    QTreeWidgetItem* it = DropTree::makeItem(QLatin1Char('r'), id, r->name);
    if (editable) it->setFlags(it->flags() | Qt::ItemIsEditable);
    it->setText(1, QString::number(totalCameraCount(index_, cameras_, id)));
    it->setForeground(1, ui::ThemeManager::instance().color(QStringLiteral("tx4")));
    it->setToolTip(0, regionLabel(id));
    parent ? parent->addChild(it) : region_tree_->addTopLevelItem(it);
    for (const Camera& c : cameras_)
      if (c.region == id) {
        QTreeWidgetItem* ci = DropTree::makeItem(QLatin1Char('c'), c.id, c.name);
        ci->setForeground(0, ui::ThemeManager::instance().color(QStringLiteral("tx2")));
        ci->setToolTip(0, c.host);
        it->addChild(ci);
      }
    for (const QString& child : index_.children(id)) add(it, child);
    it->setExpanded(!collapsed_.contains(QStringLiteral("r") + id));
  };
  for (const QString& id : index_.children(QString())) add(nullptr, id);
  if (QTreeWidgetItem* cur = region_tree_->findItem(QLatin1Char('r'), region_)) region_tree_->setCurrentItem(cur);
  filling_ = false;
}

void RegionGroupPage::rebuildGroups() {
  filling_ = true;
  group_tree_->clear();
  const bool editable = canEditGroups();
  for (const Group& g : groups_) {
    QTreeWidgetItem* it = DropTree::makeItem(QLatin1Char('g'), g.id, g.name);
    if (editable) it->setFlags(it->flags() | Qt::ItemIsEditable);
    QFont f = it->font(0);
    f.setWeight(QFont::DemiBold);
    it->setFont(0, f);
    it->setText(1, QString::number(g.members.size()));
    it->setForeground(1, ui::ThemeManager::instance().color(QStringLiteral("tx4")));
    group_tree_->addTopLevelItem(it);
    for (const QString& cam : g.members) {
      const Camera* c = camera(cam);
      QTreeWidgetItem* ci = DropTree::makeItem(QLatin1Char('c'), cam, c ? c->name : cam);
      ci->setToolTip(0, c ? regionLabel(c->region) : QString());
      it->addChild(ci);
    }
    it->setExpanded(!collapsed_.contains(QStringLiteral("g") + g.id));
  }
  if (QTreeWidgetItem* cur = group_tree_->findItem(QLatin1Char('g'), group_)) group_tree_->setCurrentItem(cur);
  filling_ = false;
}

void RegionGroupPage::rebuildUnassigned() {
  filling_ = true;
  const QString keep = unassigned_->currentItem() ? unassigned_->currentItem()->data(0, kIdRole).toString() : QString();
  unassigned_->clear();
  const QList<Camera> list = unassignedCameras(index_, cameras_);
  for (const Camera& c : list) {
    QTreeWidgetItem* it = DropTree::makeItem(QLatin1Char('c'), c.id, c.name);
    // 조사 실패도 배치는 할 수 있다 — 글로 알린다(색만으로 가르지 않게 ✕)
    const bool failed = c.probe_state == QLatin1String("failed");
    it->setText(1, failed ? QStringLiteral("✕ 조사 실패") : c.host);
    it->setForeground(1, ui::ThemeManager::instance().color(failed ? QStringLiteral("rect") : QStringLiteral("tx3")));
    it->setToolTip(0, c.host);
    unassigned_->addTopLevelItem(it);
  }
  QTreeWidgetItem* cur = unassigned_->findItem(QLatin1Char('c'), keep);
  if (!cur && unassigned_->topLevelItemCount() > 0) cur = unassigned_->topLevelItem(0);
  if (cur) unassigned_->setCurrentItem(cur);
  unassigned_count_->setText(QString::number(list.size()));
  // 미배치 카메라는 관리자에게만 보인다(지역 권한으로는 볼 수 없다)
  unassigned_column_->setVisible(canMoveCameras());
  filling_ = false;
}

void RegionGroupPage::refreshDetail() {
  const Region* r = index_.find(region_);
  if (!r) {
    name_region_.clear();
    detail_state_->showEmpty(index_.isEmpty() ? QStringLiteral("지역이 없습니다") : QStringLiteral("지역을 고르세요"),
                             index_.isEmpty() ? QStringLiteral("첫 지역을 만들고 카메라를 끌어다 놓습니다") : QString(),
                             index_.isEmpty() && canEditRegions() ? QStringLiteral("지역 추가") : QString());
    return;
  }
  detail_state_->showReady();
  filling_ = true;
  detail_name_->setText(r->name);
  QStringList path = index_.pathNames(region_);
  path.removeLast();
  detail_path_->setText(path.join(QStringLiteral(" › ")));
  detail_path_->setVisible(!path.isEmpty());
  // 같은 지역을 고치는 중이면 칸을 덮지 않는다. 지역이 바뀌면 늘 새 이름으로(포커스가 남아 있어도 앞 지역 이름이 남지 않게).
  if (name_region_ != region_ || !name_edit_->hasFocus()) {
    name_edit_->setText(r->name);
    name_region_ = region_;
  }
  count_->setText(QStringLiteral("직접 %1 · 하위 포함 %2대")
                      .arg(directCameraCount(cameras_, region_))
                      .arg(totalCameraCount(index_, cameras_, region_)));
  const bool pending = roles_status_ == 404 || roles_status_ == 405 || roles_status_ == 501;
  if (roles_status_ == 200)
    rules_->setText(QStringLiteral("%1개").arg(ruleCount(roles_, "region", region_)));
  else
    rules_->setText(roles_status_ == 403 ? QStringLiteral("확인 못 함 · role.manage 필요")
                                         : pending ? QStringLiteral("서버 준비 중") : QStringLiteral("—"));
  health::setTone(rules_, roles_status_ == 200 ? Tone::Normal : Tone::Muted);
  rules_link_->setVisible(roles_status_ == 200);
  filling_ = false;

  while (QLayoutItem* item = cams_->takeAt(0)) {
    delete item->widget();
    delete item;
  }
  int i = 0;
  for (const QString& rid : index_.subtree(region_))
    for (const Camera& c : cameras_) {
      if (c.region != rid) continue;
      auto* row = new QFrame(cams_box_);
      row->setProperty("camrow", true);
      row->setAttribute(Qt::WA_StyledBackground);
      auto* h = hbox(row);
      h->setContentsMargins(m::kSpaceMd + 2, m::kSpaceXs, m::kSpaceSm, m::kSpaceXs);
      auto* name = new QLabel(c.name, row);
      h->addWidget(name);
      auto* where = health::mutedLabel(rid == region_ ? QStringLiteral("직접") : index_.find(rid)->name, row);
      where->setFont(ui::uiFont(m::kTextSm));
      h->addWidget(where);
      h->addStretch(1);
      auto* move = ui::kit::ghostButton(QStringLiteral("다른 지역으로"), row);
      move->setObjectName(QStringLiteral("S11-04-move-%1").arg(i++));
      const QString id = c.id;
      connect(move, &QPushButton::clicked, this, [this, id] { askMoveCamera(id, QString()); });
      h->addWidget(move);
      cams_->addWidget(row);
    }
  if (i == 0) {
    auto* none = health::mutedLabel(QStringLiteral("카메라 없음 — 미배치 목록이나 다른 지역에서 끌어다 놓습니다"), cams_box_);
    none->setObjectName(QStringLiteral("S11-04-cams-empty"));
    cams_->addWidget(none);
  }
}

void RegionGroupPage::refreshState() {
  const bool free = !busy_ && pending_.isEmpty();
  const bool regions_ok = canEditRegions(), groups_ok = canEditGroups(), cams_ok = canMoveCameras();
  QString state;
  if (!regions_ok && !groups_ok) {
    camera_settings::setChip(status_, QStringLiteral("읽기 전용 · region.manage 필요"), Tone::Muted), state = QStringLiteral("readonly");
  } else if (busy_) {
    camera_settings::setChip(status_, QStringLiteral("저장 중…"), Tone::Normal), state = QStringLiteral("saving");
  } else if (!pending_.isEmpty()) {
    camera_settings::setChip(status_, QStringLiteral("✕ 저장 안 됨 1건"), Tone::Bad), state = QStringLiteral("failed");
  } else {
    camera_settings::setChip(status_,
                             saved_at_.isValid() ? QStringLiteral("✓ 저장됨 %1").arg(saved_at_.toString(QStringLiteral("HH:mm")))
                                                 : QStringLiteral("✓ 최신"),
                             Tone::Ok),
        state = QStringLiteral("saved");
  }
  status_->setProperty("saveState", state);
  status_->setVisible(loaded_);

  fail_band_->setVisible(!busy_ && !pending_.isEmpty());
  fail_what_->setText(pending_label_);
  fail_text_->setText(QStringLiteral("%1 · %2").arg(fail_reason_, fail_at_.toString(QStringLiteral("HH:mm:ss"))));

  auto gate = [&](QWidget* w, bool perm_ok, const QString& perm, bool extra = true) {
    w->setEnabled(perm_ok && free && extra);
    w->setToolTip(perm_ok ? QString() : ui::kit::permissionTooltip(perm));
  };
  gate(add_region_, regions_ok, kRegionManage);
  gate(delete_region_, regions_ok, kRegionManage, !region_.isEmpty());
  gate(add_group_, groups_ok, kGroupManage);
  gate(members_, groups_ok, kGroupManage, !group_.isEmpty());
  gate(delete_group_, groups_ok, kGroupManage, !group_.isEmpty());
  gate(assign_, cams_ok, kCameraManage, !region_.isEmpty() && unassigned_->currentItem());
  if (cams_ok && region_.isEmpty()) assign_->setToolTip(QStringLiteral("지역 트리에서 지역을 먼저 고릅니다"));
  name_edit_->setReadOnly(!regions_ok || !free);
  for (QPushButton* b : cams_box_->findChildren<QPushButton*>()) gate(b, cams_ok, kCameraManage);
}

// ---------------------------------------------------------------- 찾기

bool RegionGroupPage::canEditRegions() const { return !deps_.session || deps_.session->hasGlobalPermission(kRegionManage); }
bool RegionGroupPage::canEditGroups() const { return !deps_.session || deps_.session->hasGlobalPermission(kGroupManage); }
bool RegionGroupPage::canMoveCameras() const { return !deps_.session || deps_.session->hasGlobalPermission(kCameraManage); }

const Camera* RegionGroupPage::camera(const QString& id) const {
  for (const Camera& c : cameras_)
    if (c.id == id) return &c;
  return nullptr;
}

const Group* RegionGroupPage::group(const QString& id) const {
  for (const Group& g : groups_)
    if (g.id == id) return &g;
  return nullptr;
}

QString RegionGroupPage::regionLabel(const QString& id) const {
  return index_.find(id) ? index_.pathNames(id).join(QStringLiteral(" › ")) : kUnassigned;
}

QString RegionGroupPage::cameraName(const QString& id) const {
  const Camera* c = camera(id);
  return c ? c->name : id;
}

void RegionGroupPage::selectRegion(const QString& id) {
  if (!index_.find(id)) return;
  region_ = id;
  filling_ = true;
  if (QTreeWidgetItem* it = region_tree_->findItem(QLatin1Char('r'), id)) region_tree_->setCurrentItem(it);
  filling_ = false;
  refreshDetail();
  refreshState();
}

void RegionGroupPage::selectGroup(const QString& id) {
  if (!group(id)) return;
  group_ = id;
  refreshState();
}

// ---------------------------------------------------------------- 끌어 놓기

bool RegionGroupPage::regionDrop(QChar kind, const QString& id, QTreeWidgetItem* target, int where_i, bool drop) {
  if (busy_ || !pending_.isEmpty()) return false;
  Where where = Where(where_i);
  QString tregion;
  if (target && target->data(0, kKindRole).toChar() == QLatin1Char('c')) {
    target = target->parent();
    where = Where::On;
  }
  if (target) tregion = target->data(0, kIdRole).toString();
  if (kind == QLatin1Char('r')) {
    if (!canEditRegions()) return false;
    QString parent = tregion, before;
    if (target && where != Where::On) {
      parent = index_.find(tregion)->parent;
      if (!index_.find(parent)) parent.clear();
      const QStringList sib = index_.children(parent);
      if (where == Where::Before) {
        before = tregion;
      } else {
        const int at = int(sib.indexOf(tregion)) + 1;
        before = at < sib.size() ? sib[at] : QString();
        if (before == id) before = at + 1 < sib.size() ? sib[at + 1] : QString();
      }
    }
    const QList<Op> ops = moveRegionOps(index_, id, parent, before);
    if (ops.isEmpty()) return false;
    if (drop) moveRegion(id, parent, before);
    return true;
  }
  if (kind == QLatin1Char('c')) {
    const Camera* c = camera(id);
    if (!canMoveCameras() || !c || tregion.isEmpty() || c->region == tregion) return false;
    if (drop) askMoveCamera(id, tregion);
    return true;
  }
  return false;
}

bool RegionGroupPage::groupDrop(QChar kind, const QString& id, QTreeWidgetItem* target, int where_i, bool drop) {
  if (busy_ || !pending_.isEmpty() || !canEditGroups()) return false;
  const Where where = Where(where_i);
  if (kind == QLatin1Char('c')) {
    if (!target || !camera(id)) return false;
    QTreeWidgetItem* g = target->data(0, kKindRole).toChar() == QLatin1Char('g') ? target : target->parent();
    const Group* grp = g ? group(g->data(0, kIdRole).toString()) : nullptr;
    if (!grp || grp->members.contains(id)) return false;
    if (drop) addToGroup(grp->id, id);
    return true;
  }
  if (kind == QLatin1Char('g')) {
    QString before;
    if (target) {
      // 그룹 안의 그룹은 없다 — 가장자리에 놓아 순서만
      if (target->data(0, kKindRole).toChar() != QLatin1Char('g') || where == Where::On) return false;
      const int at = group_tree_->indexOfTopLevelItem(target) + (where == Where::After ? 1 : 0);
      for (int i = at; i < group_tree_->topLevelItemCount(); ++i) {
        const QString gid = group_tree_->topLevelItem(i)->data(0, kIdRole).toString();
        if (gid != id) {
          before = gid;
          break;
        }
      }
    }
    if (moveGroupOps(groups_, id, before).isEmpty()) return false;
    if (drop) moveGroup(id, before);
    return true;
  }
  return false;
}

bool RegionGroupPage::unassignedDrop(QChar kind, const QString& id, bool drop) {
  if (busy_ || !pending_.isEmpty() || kind != QLatin1Char('c') || !canMoveCameras()) return false;
  const Camera* c = camera(id);
  if (!c || !index_.find(c->region)) return false;
  if (drop) askMoveCamera(id, QString());
  return true;
}

// ---------------------------------------------------------------- 동작

void RegionGroupPage::run(QList<Op> ops, const QString& label, std::function<void(const json&)> done) {
  if (ops.isEmpty() || busy_ || !pending_.isEmpty() || !deps_.rest) return;
  pending_ = std::move(ops);
  pending_label_ = label;
  pending_done_ = std::move(done);
  fail_reason_.clear();
  step();
}

void RegionGroupPage::step() {
  if (pending_.isEmpty()) {
    busy_ = false;
    pending_done_ = nullptr;
    saved_at_ = QDateTime::currentDateTime();
    refreshState();
    reload();
    return;
  }
  busy_ = true;
  refreshState();
  const Op op = pending_.first();
  QPointer<RegionGroupPage> self(this);
  deps_.rest->request(op.method, op.path, op.body.is_null() ? std::nullopt : std::optional<json>(op.body), [self, op](net::ApiResult r) {
    if (!self) return;
    if (r.ok) {
      self->pending_.removeFirst();
      if (self->pending_.isEmpty() && self->pending_done_) self->pending_done_(r.body);
      return self->step();
    }
    self->busy_ = false;
    if (r.status == 409) {
      // 다른 곳에서 먼저 바뀌었다 — 남은 변경은 버리고 최신을 다시 받는다
      self->pending_.clear();
      self->pending_done_ = nullptr;
      emit self->notice(QStringLiteral("다른 곳에서 먼저 바뀌어 최신 지역 · 그룹을 다시 불러왔습니다 — %1").arg(failReason(r, permOf(op))));
      self->refreshState();
      return self->reload();
    }
    self->fail_reason_ = failReason(r, permOf(op));
    self->fail_at_ = QDateTime::currentDateTime();
    self->refreshState();
  });
}

void RegionGroupPage::retry() {
  if (busy_ || pending_.isEmpty()) return;
  fail_reason_.clear();
  step();
}

void RegionGroupPage::discard() {
  if (busy_) return;
  pending_.clear();
  pending_done_ = nullptr;
  fail_reason_.clear();
  refreshState();
  reload();
}

void RegionGroupPage::addRegion() {
  if (!canEditRegions()) return;
  const QString parent = index_.find(region_) ? region_ : QString();
  json body{{"name", "새 지역"}, {"parent_id", ss(parent)}, {"sort", index_.children(parent).size()}};
  QPointer<RegionGroupPage> self(this);
  run({Op{"POST", kRegions, body}}, QStringLiteral("새 지역 → %1").arg(parent.isEmpty() ? QStringLiteral("최상위") : regionLabel(parent)),
      [self](const json& b) {
        if (self && b.is_object()) self->select_after_region_ = qs(b.value("id", std::string()));
      });
}

void RegionGroupPage::renameRegion(const QString& id, const QString& name) {
  const Region* r = index_.find(id);
  const QString n = name.trimmed();
  if (!r || n == r->name) return;
  if (n.isEmpty() || !canEditRegions() || busy_ || !pending_.isEmpty()) {
    // 받지 않는 이름(빈 값 등)은 원래 이름으로 되돌린다. 편집기 · 칸 신호 안에서 트리를 지우지 않게 다음 차례에.
    QTimer::singleShot(0, this, [this] {
      rebuildRegions();
      refreshDetail();
    });
    return;
  }
  run({Op{"PUT", kRegions + QLatin1Char('/') + id, json{{"name", ss(n)}}}}, QStringLiteral("%1 → 이름 %2").arg(r->name, n));
}

void RegionGroupPage::moveRegion(const QString& id, const QString& new_parent, const QString& before) {
  if (!canEditRegions()) return;
  const Region* r = index_.find(id);
  if (!r) return;
  const bool reparent = (index_.find(r->parent) ? r->parent : QString()) != new_parent;
  run(moveRegionOps(index_, id, new_parent, before),
      reparent ? QStringLiteral("%1 → %2").arg(r->name, new_parent.isEmpty() ? QStringLiteral("최상위") : regionLabel(new_parent))
               : QStringLiteral("%1 순서").arg(r->name));
}

QDialog* RegionGroupPage::askMoveCamera(const QString& camera_id, const QString& target) {
  const Camera* cam = camera(camera_id);
  if (!cam || !canMoveCameras() || busy_ || !pending_.isEmpty()) return nullptr;
  const QString from = index_.find(cam->region) ? cam->region : QString();
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S11-04-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setWindowTitle(QStringLiteral("카메라 이동"));
  dlg->setMinimumWidth(480);
  ui::kit::setThemedStyle(dlg, camera_settings::settingsStyle());
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2);
  col->setSpacing(m::kSpaceLg);
  auto* head = hbox();
  auto* title = new QLabel(QStringLiteral("카메라 이동"), dlg);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  head->addWidget(title);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("이동하면 권한이 바뀝니다"),
      QStringLiteral("지역 권한은 하위 전체에 상속되므로, 카메라의 지역이 바뀌면 그 카메라를 볼 수 있는 사람이 달라집니다."),
      QStringLiteral("그룹 규칙으로 보는 사람은 그대로입니다. 녹화와 저장된 영상은 영향이 없습니다. 옮기기 전에 사용자별 변화(− 볼 수 없게 "
                     "됨 · + 새로 볼 수 있음 · = 그대로)를 보여 주려면 서버의 계산이 필요합니다: %1").arg(kAccessPreview),
      dlg));
  head->addStretch(1);
  col->addLayout(head);
  auto* what = hbox();
  auto* name = new QLabel(cam->name, dlg);
  name->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  what->addWidget(name);
  what->addWidget(health::mutedLabel(regionLabel(from), dlg));
  what->addWidget(new QLabel(QStringLiteral("→"), dlg));
  auto* to = new QComboBox(dlg);
  to->setObjectName(QStringLiteral("S11-04-target"));
  to->setAccessibleName(QStringLiteral("옮길 지역"));
  to->addItem(kUnassigned, QString());
  std::function<void(const QString&, int)> add = [&](const QString& id, int depth) {
    for (const QString& c : index_.children(id)) {
      to->addItem(QString(depth * 2, QLatin1Char(' ')) + index_.find(c)->name, c);
      add(c, depth + 1);
    }
  };
  add(QString(), 0);
  const int at = to->findData(target);
  to->setCurrentIndex(at < 0 ? 0 : at);
  what->addWidget(to, 1);
  col->addLayout(what);
  auto* impact = new Card(dlg);
  impact->setObjectName(QStringLiteral("S11-04-impact"));
  health::setTone(impact, Tone::Warn);
  auto* it = new QLabel(QStringLiteral("▲ 볼 수 있는 사람 변화 · 서버 준비 중"), impact);
  it->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  health::setTone(it, Tone::Warn);
  impact->box()->addWidget(it);
  auto* note = health::mutedLabel(QStringLiteral("옮기면 이 카메라를 볼 수 있는 사람이 바뀔 수 있습니다. 그룹 규칙으로 보는 사람은 그대로입니다."), impact);
  note->setWordWrap(true);
  impact->box()->addWidget(note);
  col->addWidget(impact);
  col->addWidget(health::mutedLabel(QStringLiteral("녹화와 저장된 영상은 영향이 없습니다 · 감사 기록"), dlg));
  auto* buttons = hbox();
  buttons->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S11-04-dialog-cancel"));
  cancel->setDefault(true);
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* ok = ui::kit::primaryButton(QStringLiteral("옮기기"), dlg);
  ok->setObjectName(QStringLiteral("S11-04-dialog-ok"));
  connect(ok, &QPushButton::clicked, dlg, &QDialog::accept);
  buttons->addWidget(ok);
  col->addLayout(buttons);
  auto sync = [to, ok, from] { ok->setEnabled(to->currentData().toString() != from); };
  connect(to, &QComboBox::currentIndexChanged, dlg, sync);
  sync();
  connect(dlg, &QDialog::accepted, this, [this, to, camera_id, from] {
    const QString dest = to->currentData().toString();
    if (dest == from) return;
    run({Op{"PUT", kCameras + QLatin1Char('/') + camera_id, json{{"region_id", ss(dest)}}}},
        QStringLiteral("%1 → %2").arg(cameraName(camera_id), regionLabel(dest)));
  });
  dlg->open();
  return dlg;
}

ui::kit::DangerConfirm* RegionGroupPage::askDeleteRegion() {
  const Region* r = index_.find(region_);
  if (!r || !canEditRegions() || busy_ || !pending_.isEmpty()) return nullptr;
  const DeletePlan plan = deletePlan(index_, cameras_, region_);
  const bool has_inside = plan.subtree_regions > 0 || plan.subtree_cameras > 0;
  QStringList lines;
  lines << QStringLiteral("안에 있는 것: 하위 지역 %1 · 카메라 %2대").arg(plan.subtree_regions).arg(plan.subtree_cameras);
  if (has_inside)
    lines << (plan.parent.isEmpty() ? QStringLiteral("옮길 곳: 최상위 — 하위 지역은 최상위로, 카메라 %1대는 미배치로").arg(plan.cameras.size())
                                    : QStringLiteral("옮길 곳: %1 (상위 지역)").arg(regionLabel(plan.parent)));
  if (roles_status_ == 200) {
    const int n = ruleCount(roles_, "region", region_);
    lines << (n > 0 ? QStringLiteral("권한 규칙: ⚠ %1개가 이 지역을 범위로 씀 — 지운 뒤에는 맞는 카메라가 없음").arg(n)
                    : QStringLiteral("권한 규칙: 없음"));
  } else {
    lines << QStringLiteral("권한 규칙: 확인 못 함 · role.manage 필요");
  }
  lines << QStringLiteral("볼 수 있는 사람 변화: 서버 준비 중");
  lines << QStringLiteral("녹화와 저장된 영상은 영향이 없습니다. 삭제는 감사 기록에 남고 되돌릴 수 없습니다.");
  auto* dlg = new ui::kit::DangerConfirm(QStringLiteral("지역 삭제 · %1").arg(r->name), lines.join(QLatin1Char('\n')), r->name,
                                         has_inside ? QStringLiteral("옮기고 삭제") : QStringLiteral("삭제"), this);
  dlg->setObjectName(QStringLiteral("S11-05-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  // 서버의 DELETE 는 사유를 받지 않는다 — 대상 이름 입력만 받는다
  dlg->setReasonRequired(false);
  const QString name = r->name, parent = plan.parent;
  const QList<Op> ops = plan.ops;
  connect(dlg, &QDialog::accepted, this, [this, ops, name, parent] {
    region_ = parent;
    run(ops, QStringLiteral("지역 삭제 · %1").arg(name));
  });
  dlg->open();
  return dlg;
}

void RegionGroupPage::addGroup() {
  if (!canEditGroups()) return;
  json body{{"name", "새 그룹"}, {"sort", groups_.size()}, {"members", json::array()}};
  QPointer<RegionGroupPage> self(this);
  run({Op{"POST", kGroups, body}}, QStringLiteral("새 그룹"), [self](const json& b) {
    if (self && b.is_object()) self->select_after_group_ = qs(b.value("id", std::string()));
  });
}

void RegionGroupPage::renameGroup(const QString& id, const QString& name) {
  const Group* g = group(id);
  const QString n = name.trimmed();
  if (!g || n == g->name) return;
  if (n.isEmpty() || !canEditGroups() || busy_ || !pending_.isEmpty()) {
    QTimer::singleShot(0, this, [this] { rebuildGroups(); });
    return;
  }
  run({Op{"PUT", kGroups + QLatin1Char('/') + id, json{{"name", ss(n)}}}}, QStringLiteral("%1 → 이름 %2").arg(g->name, n));
}

void RegionGroupPage::moveGroup(const QString& id, const QString& before) {
  const Group* g = group(id);
  if (!g || !canEditGroups()) return;
  run(moveGroupOps(groups_, id, before), QStringLiteral("%1 순서").arg(g->name));
}

void RegionGroupPage::addToGroup(const QString& group_id, const QString& camera_id) {
  const Group* g = group(group_id);
  if (!g || !canEditGroups() || g->members.contains(camera_id)) return;
  json members = json::array();
  for (const QString& c : g->members) members.push_back(ss(c));
  members.push_back(ss(camera_id));
  run({Op{"PUT", kGroups + QLatin1Char('/') + group_id + QStringLiteral("/members"), json{{"members", members}}}},
      QStringLiteral("%1 → %2").arg(cameraName(camera_id), g->name));
}

void RegionGroupPage::removeFromGroup(const QString& group_id, const QString& camera_id) {
  const Group* g = group(group_id);
  if (!g || !canEditGroups() || !g->members.contains(camera_id)) return;
  json members = json::array();
  for (const QString& c : g->members)
    if (c != camera_id) members.push_back(ss(c));
  run({Op{"PUT", kGroups + QLatin1Char('/') + group_id + QStringLiteral("/members"), json{{"members", members}}}},
      QStringLiteral("%1 ← %2 에서 빼기").arg(g->name, cameraName(camera_id)));
}

QDialog* RegionGroupPage::askGroupMembers() {
  const Group* g = group(group_);
  if (!g || !canEditGroups() || busy_ || !pending_.isEmpty()) return nullptr;
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S11-02-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setWindowTitle(QStringLiteral("카메라 배정"));
  dlg->setMinimumWidth(420);
  ui::kit::setThemedStyle(dlg, camera_settings::settingsStyle());
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2, m::kSpaceLg + 2);
  col->setSpacing(m::kSpaceMd);
  auto* title = new QLabel(QStringLiteral("%1 · 카메라 배정").arg(g->name), dlg);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  col->addWidget(title);
  col->addWidget(health::mutedLabel(QStringLiteral("한 카메라가 여러 그룹에 들어갈 수 있습니다. 지역 배치와 녹화는 그대로입니다."), dlg));
  auto* scroll = new QScrollArea(dlg);
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setMinimumHeight(240);
  auto* list = new QWidget(scroll);
  auto* lc = new QVBoxLayout(list);
  lc->setContentsMargins(0, 0, 0, 0);
  lc->setSpacing(m::kSpaceXs);
  QList<QCheckBox*> boxes;
  for (int i = 0; i < cameras_.size(); ++i) {
    const Camera& c = cameras_[i];
    auto* box = new QCheckBox(QStringLiteral("%1  ·  %2").arg(c.name, regionLabel(c.region)), list);
    box->setObjectName(QStringLiteral("S11-02-dialog-%1").arg(i));
    box->setProperty("camera", c.id);
    box->setChecked(g->members.contains(c.id));
    lc->addWidget(box);
    boxes << box;
  }
  lc->addStretch(1);
  scroll->setWidget(list);
  col->addWidget(scroll, 1);
  auto* buttons = hbox();
  buttons->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S11-02-dialog-cancel"));
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* ok = ui::kit::primaryButton(QStringLiteral("저장"), dlg);
  ok->setObjectName(QStringLiteral("S11-02-dialog-ok"));
  connect(ok, &QPushButton::clicked, dlg, &QDialog::accept);
  buttons->addWidget(ok);
  col->addLayout(buttons);
  const QString gid = g->id;
  connect(dlg, &QDialog::accepted, this, [this, boxes, gid] {
    const Group* grp = group(gid);
    if (!grp) return;
    // 지금 순서를 지키고 새로 고른 것을 뒤에 붙인다
    QStringList next;
    for (const QString& c : grp->members)
      if (std::any_of(boxes.begin(), boxes.end(), [&](QCheckBox* b) { return b->isChecked() && b->property("camera").toString() == c; }))
        next << c;
    for (QCheckBox* b : boxes)
      if (b->isChecked() && !next.contains(b->property("camera").toString())) next << b->property("camera").toString();
    if (next == grp->members) return;
    json members = json::array();
    for (const QString& c : next) members.push_back(ss(c));
    run({Op{"PUT", kGroups + QLatin1Char('/') + gid + QStringLiteral("/members"), json{{"members", members}}}},
        QStringLiteral("%1 · 카메라 %2대").arg(grp->name).arg(next.size()));
  });
  dlg->open();
  return dlg;
}

ui::kit::DangerConfirm* RegionGroupPage::askDeleteGroup() {
  const Group* g = group(group_);
  if (!g || !canEditGroups() || busy_ || !pending_.isEmpty()) return nullptr;
  QStringList lines;
  lines << QStringLiteral("카메라 %1대의 이 그룹 배정이 풀립니다 — 지역 배치와 녹화는 그대로입니다.").arg(g->members.size());
  if (roles_status_ == 200) {
    const int n = ruleCount(roles_, "group", g->id);
    lines << (n > 0 ? QStringLiteral("권한 규칙: ⚠ %1개가 이 그룹을 범위로 씀 — 그 규칙으로 보던 사람은 볼 수 없게 됩니다").arg(n)
                    : QStringLiteral("권한 규칙: 없음"));
  } else {
    lines << QStringLiteral("권한 규칙: 확인 못 함 · role.manage 필요");
  }
  lines << QStringLiteral("되돌릴 수 없습니다 — 감사 기록에 남습니다.");
  auto* dlg = new ui::kit::DangerConfirm(QStringLiteral("그룹 삭제 · %1").arg(g->name), lines.join(QLatin1Char('\n')), g->name,
                                         QStringLiteral("삭제"), this);
  dlg->setObjectName(QStringLiteral("S11-02-delete-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setReasonRequired(false);
  const QString id = g->id, name = g->name;
  connect(dlg, &QDialog::accepted, this, [this, id, name] {
    group_.clear();
    run({Op{"DELETE", kGroups + QLatin1Char('/') + id, json()}}, QStringLiteral("그룹 삭제 · %1").arg(name));
  });
  dlg->open();
  return dlg;
}

}  // namespace nvr::client::screens::region_group
