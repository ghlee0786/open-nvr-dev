#include "screens/region_group/region_group_page.h"

#include <algorithm>
#include <memory>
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
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QKeyEvent>
#include <QTimer>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/camera_settings/settings_widgets.h"
#include "screens/health/health_widgets.h"
#include "screens/region_group/drop_tree.h"
#include "screens/region_group/flow_layout.h"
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

// 이 화면 · 확인 창이 함께 쓰는 QSS(토큰만)
QString s11Style() {
  return camera_settings::settingsStyle() +
         QStringLiteral(" QFrame[col=\"pn\"] { background: {{pn}}; border: none; border-right: 1px solid {{ln}}; }"
                        " QFrame[col=\"tb\"] { background: {{tb}}; border: none; border-right: 1px solid {{ln}}; }"
                        " QFrame[colhead=\"true\"] { background: transparent; border: none; border-bottom: 1px solid {{ln}}; }"
                        " QFrame[colhead=\"true\"] QLabel { background: transparent; }"
                        " QTreeWidget[s11tree=\"true\"] { background: transparent; border: none; }"
                        " QTreeWidget[s11tree=\"true\"]::item { min-height: %1px; }"
                        " QTreeWidget[s11tree=\"true\"]::item:selected { background: {{sel}}; color: {{tx}}; }"
                        " QTreeWidget[cards=\"true\"]::item, QTreeWidget[cards=\"true\"]::item:selected,"
                        " QTreeWidget[cards=\"true\"]::item:hover { background: transparent; border: none; }"
                        " QFrame[camrow=\"true\"] { background: {{pn}}; border: 1px solid {{ln}}; border-radius: %2px; }"
                        " QFrame[camrow=\"true\"] QLabel { background: transparent; border: none; }"
                        " QLabel[badge=\"true\"] { border: 1px solid {{ln3}}; border-radius: %3px; padding: 0px 5px; }"
                        " QLabel[btone=\"pu\"] { color: {{pu}}; } QLabel[btone=\"ac\"] { color: {{ac}}; }"
                        " QLabel[btone=\"okt\"] { color: {{okt}}; } QLabel[btone=\"evt\"] { color: {{evt}}; }"
                        " QLabel[btone=\"tx2\"] { color: {{tx2}}; } QLabel[btone=\"tx3\"] { color: {{tx3}}; }"
                        // 상태 점 — 위의 camrow QLabel(투명) 보다 구체적이어야 칠해진다
                        " QFrame[camrow=\"true\"] QLabel[dot=\"on\"] { background: {{ok}}; border: none; border-radius: 3px; }"
                        " QFrame[camrow=\"true\"] QLabel[dot=\"off\"] { background: transparent; border: 1px solid {{tx3}};"
                        " border-radius: 3px; }"
                        " QFrame[impact=\"bad\"] { background: {{bb}}; border: 1px solid {{bl}}; border-radius: %2px; }"
                        " QFrame[impact=\"ok\"] { background: {{okb}}; border: 1px solid {{ok}}; border-radius: %2px; }"
                        " QFrame[impact] QLabel { background: transparent; border: none; }"
                        " QPushButton[iconish=\"true\"] { padding: 0px; min-width: 0px; }"
                        " QFrame[dfoot=\"true\"] { background: transparent; border: none; border-top: 1px solid {{ln}}; }"
                        " QPushButton[link=\"true\"] { background: transparent; border: none; padding: 0px; color: {{ac}};"
                        " text-decoration: underline; min-height: 0px; }"
                        " QPushButton[link=\"true\"]:disabled { color: {{tx4}}; }")
             .arg(m::kRow)
             .arg(m::kRadiusMd)
             .arg(m::kRadiusXs);
}

QLabel* typeBadge(const QString& name, QWidget* parent) {
  auto* l = new QLabel(parent);
  l->setObjectName(name);
  l->setProperty("badge", true);
  l->setFont(ui::uiFont(m::kTextXs));
  l->setFixedHeight(18);
  return l;
}

void setBadge(QLabel* l, const QString& label) {
  l->setText(label);
  l->setProperty("btone", regionTypeTone(label));
  ui::kit::repolish(l);
  l->setVisible(!label.isEmpty());
}

QPushButton* linkButton(const QString& text, const QString& name, QWidget* parent) {
  auto* b = new QPushButton(text, parent);
  b->setObjectName(name);
  b->setProperty("link", true);
  b->setFlat(true);
  b->setCursor(Qt::PointingHandCursor);  // 링크만 손 모양(디자인 시스템 11절)
  return b;
}

// 좁은 열에서 말줄임(…)으로 줄어드는 한 줄 글 — 전체 글은 툴팁 · 접근 이름. 넓으면 전체를 보인다.
class ElideLabel : public QLabel {
 public:
  ElideLabel(const QString& text, QWidget* parent) : QLabel(parent) {
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    setFullText(text);
  }
  QString fullText() const { return full_; }
  void setFullText(const QString& text) {
    full_ = text;
    setToolTip(text);
    setAccessibleName(text);
    QLabel::setText(width() > 0 ? fontMetrics().elidedText(full_, Qt::ElideRight, contentsRect().width()) : text);
    updateGeometry();
  }
  QSize sizeHint() const override {
    return {fontMetrics().horizontalAdvance(full_) + contentsMargins().left() + contentsMargins().right(), QLabel::sizeHint().height()};
  }
  QSize minimumSizeHint() const override {
    return {fontMetrics().horizontalAdvance(QStringLiteral("…")) * 3, QLabel::minimumSizeHint().height()};
  }

 protected:
  void resizeEvent(QResizeEvent* event) override {
    QLabel::resizeEvent(event);
    QLabel::setText(fontMetrics().elidedText(full_, Qt::ElideRight, contentsRect().width()));
  }

 private:
  QString full_;
};

// 선 아이콘(캔버스 인라인 SVG 와 같은 24 격자 경로, 두께 2) — 공용 res/icons 에 휴지통 · ✕ 가 없어 여기서 그린다.
// 색은 토큰(고스트 버튼 글자 tx2)이고 테마가 바뀌면 다시 그린다.
enum class Glyph { Trash, Close };

QIcon lineIcon(Glyph g, int px) {
  const qreal dpr = 2.0;
  QPixmap pm(QSize(px, px) * dpr);
  pm.setDevicePixelRatio(dpr);
  pm.fill(Qt::transparent);
  QPainter p(&pm);
  p.setRenderHint(QPainter::Antialiasing, true);
  p.scale(px / 24.0, px / 24.0);
  p.setPen(QPen(ui::ThemeManager::instance().color(QStringLiteral("tx2")), 2, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
  QPainterPath path;
  if (g == Glyph::Trash) {  // M4 7h16 M9 7V4h6v3 M6 7l1 13h10l1-13
    path.moveTo(4, 7), path.lineTo(20, 7);
    path.moveTo(9, 7), path.lineTo(9, 4), path.lineTo(15, 4), path.lineTo(15, 7);
    path.moveTo(6, 7), path.lineTo(7, 20), path.lineTo(17, 20), path.lineTo(18, 7);
  } else {  // M6 6l12 12 M18 6L6 18
    path.moveTo(6, 6), path.lineTo(18, 18);
    path.moveTo(18, 6), path.lineTo(6, 18);
  }
  p.drawPath(path);
  return QIcon(pm);
}

void setLineIcon(QPushButton* b, Glyph g, int px) {
  b->setIcon(lineIcon(g, px));
  b->setIconSize(QSize(px, px));
  QObject::connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, b, [b, g, px] { b->setIcon(lineIcon(g, px)); });
}

// 확인 창 머리(아래 선): 제목 · ? · 늘림 · ✕(고스트 · 접근 이름 "닫기")
void dialogHead(QDialog* dlg, QLabel* title, ui::HelpButton* help, const QString& close_name, QVBoxLayout* col) {
  auto* frame = new QFrame(dlg);
  frame->setProperty("colhead", true);
  frame->setAttribute(Qt::WA_StyledBackground);
  auto* head = hbox(frame);
  head->setContentsMargins(14, 12, 14, 12);
  title->setParent(frame);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  head->addWidget(title);
  help->setParent(frame);
  head->addWidget(help);
  head->addStretch(1);
  col->addWidget(frame);
  auto* close = ui::kit::ghostButton(QString(), frame);
  setLineIcon(close, Glyph::Close, 16);
  close->setObjectName(close_name);
  close->setAccessibleName(QStringLiteral("닫기"));
  close->setToolTip(QStringLiteral("닫기 (Esc)"));
  close->setFixedSize(m::kControl, m::kControl);
  close->setProperty("iconish", true);
  QObject::connect(close, &QPushButton::clicked, dlg, &QDialog::reject);
  head->addWidget(close);
}

}  // namespace

RegionGroupPage::RegionGroupPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S11"));
  ui::kit::setThemedStyle(this, s11Style());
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
    connect(deps_.session, &net::SessionManager::stateChanged, this, [this](net::SessionManager::State s) {
      setSwitching(s == net::SessionManager::State::Reconnecting);
      if (!loaded_) return;
      rebuildRegions();
      rebuildGroups();
      rebuildUnassigned();
      refreshDetail();
      refreshState();
    });
  refreshState();
}

RegionGroupPage::~RegionGroupPage() {
  // 자식(트리 · 이름 칸)이 지워지며 내는 신호(현재 항목 바뀜 · 편집 끝)가 이미 지워진 다른 자식을 건드리지 않게 먼저 끊는다
  for (QObject* o : findChildren<QObject*>()) o->disconnect(this);
}

// ---------------------------------------------------------------- 구성

QWidget* RegionGroupPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S11-head"));
  auto* title = new QLabel(QStringLiteral("지역 · 그룹"), bar);
  title->setObjectName(QStringLiteral("S11-title"));
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  bar->addWidget(title);
  // 캔버스처럼 ? 는 제목 바로 뒤
  auto* help = new ui::HelpButton(
      QStringLiteral("S11 지역 · 그룹"),
      QStringLiteral("카메라를 지역 트리와 그룹에 끌어다 놓아 정리합니다. 카메라는 지역 1개와 그룹 여러 개에 들어갑니다."),
      QStringLiteral("권한 region.manage · group.manage 가 필요하며, 없으면 이 화면은 읽기 전용으로 열립니다(카메라를 지역에 넣고 "
                     "빼는 것은 camera.manage). 카메라 추가 마법사 3단계에서도 같은 화면을 씁니다. 순서는 끌어서 바꾸고, 모든 사용자의 "
                     "트리에 같은 순서로 보입니다. 이름은 F2, 지우기는 Delete. 끌기 대신 각 열의 맥락 메뉴(오른쪽 단추 · 메뉴 키 · "
                     "Shift+F10)로 다른 지역으로 옮기기 · 고른 지역에 배치 · 카메라 배정 · 그룹 삭제를 합니다."),
      bar);
  help->setObjectName(QStringLiteral("S11-help"));
  // 앱 QSS 의 원 모양은 objectName helpButton 에만 맞는다 — S11-help 로 이름을 바꿨으니 같은 모양을 위젯에 직접 준다
  ui::kit::setThemedStyle(help, QStringLiteral(
      "QToolButton { color: {{tx3}}; background: transparent; border: 1px solid {{ln3}}; border-radius: {{r-help}}; padding: 0px;"
      " min-width: {{h-help}}; max-width: {{h-help}}; min-height: {{h-help}}; max-height: {{h-help}}; font-size: {{t-xs}};"
      " font-weight: 600; } QToolButton:hover { color: {{ac}}; border-color: {{ac}}; }"));
  bar->addWidget(help);
  wizard_chip_ = camera_settings::chipLabel(QStringLiteral("S11-wizard"), bar);
  camera_settings::setChip(wizard_chip_, QStringLiteral("카메라 추가 3/5"), Tone::Normal);
  wizard_chip_->hide();
  bar->addWidget(wizard_chip_);
  // 저장 상태 — 칩이 아니라 기호 + 글자(12 · 600)
  status_ = new QLabel(bar);
  status_->setObjectName(QStringLiteral("S11-status"));
  status_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  status_->setAccessibleName(QStringLiteral("저장 상태"));
  bar->addWidget(status_);
  bar->addStretch();
  prev_ = ui::kit::secondaryButton(QStringLiteral("이전"), bar);
  prev_->setObjectName(QStringLiteral("S11-prev"));
  prev_->setToolTip(QStringLiteral("카메라 추가 2/5 · 기능 조사로"));
  connect(prev_, &QPushButton::clicked, this, [this] {
    setWizard(false);
    emit intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("discovery")}});
  });
  bar->addWidget(prev_);
  next_ = ui::kit::primaryButton(QStringLiteral("다음: 녹화 설정"), bar);
  next_->setObjectName(QStringLiteral("S11-next"));
  connect(next_, &QPushButton::clicked, this, [this] {
    setWizard(false);
    emit intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("camera")}});
  });
  bar->addWidget(next_);
  prev_->hide();
  next_->hide();
  return bar;
}

void RegionGroupPage::setWizard(bool on) {
  wizard_ = on;
  wizard_chip_->setVisible(on);
  prev_->setVisible(on);
  next_->setVisible(on);
}

void RegionGroupPage::setSwitching(bool on) {
  if (switching_ == on) return;
  switching_ = on;
  // 전환이 끝났다 — 응답 없음으로 실패한 변경은 한 번 자동으로 다시 보낸다
  const bool no_answer = std::any_of(failed_.begin(), failed_.end(), [](const Batch& b) { return b.status == 0; });
  if (!on && !busy_ && no_answer && !auto_retried_) {
    auto_retried_ = true;
    retry();
    return;
  }
  refreshState();
}

QWidget* RegionGroupPage::buildFailBand() {
  fail_band_ = new QFrame(this);
  fail_band_->setObjectName(QStringLiteral("S11-failed"));
  fail_band_->setProperty("strip", QStringLiteral("bad"));
  fail_band_->setAttribute(Qt::WA_StyledBackground);
  fail_band_->setAccessibleName(QStringLiteral("저장 실패"));
  // 캔버스 띠는 flex-wrap — 좁으면 다음 줄로(넘치지 않게)
  auto* row = new FlowLayout(fail_band_, m::kSpaceMd + 2, m::kSpaceSm);
  row->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceLg, m::kSpaceMd);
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
      QStringLiteral("변경은 서버가 Standby 노드에 복제하고 열린 클라이언트에 바로 알립니다. 실패한 변경은 이 화면에 남아 있으니 다시 "
                     "시도하거나 버립니다. 여러 요청으로 나뉜 변경(지역 삭제의 옮기기 등)은 성공한 것까지 반영되어 있고 다시 시도하면 "
                     "남은 것부터 보냅니다. 서버가 전환 중이면 전환이 끝난 뒤 자동으로 한 번 다시 보냅니다. 다른 관리자가 먼저 바꿔 "
                     "충돌하면 알리고 최신 상태를 다시 불러옵니다."),
      fail_band_));
  row->addStretch();
  retry_ = ui::kit::secondaryButton(QStringLiteral("다시 시도"), fail_band_);
  retry_->setObjectName(QStringLiteral("S11-retry"));
  retry_->setFixedHeight(m::kControlSmall);
  connect(retry_, &QPushButton::clicked, this, &RegionGroupPage::retry);
  row->addWidget(retry_);
  discard_ = ui::kit::ghostButton(QStringLiteral("변경 버리기"), fail_band_);
  discard_->setObjectName(QStringLiteral("S11-discard"));
  discard_->setFixedHeight(m::kControlSmall);
  connect(discard_, &QPushButton::clicked, this, &RegionGroupPage::discard);
  row->addWidget(discard_);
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
  // 끌기의 대안(WCAG 2.5.7) — 세 열 모두 맥락 메뉴(오른쪽 단추 · 메뉴 키 · Shift+F10). 키보드로 열면 현재 행 자리에 뜬다.
  // 메뉴의 주요 동작은 키로도 된다(eventFilter: Delete · Enter · Ctrl+Enter)
  for (DropTree* tree : {region_tree_, group_tree_, unassigned_}) {
    tree->installEventFilter(this);
    tree->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(tree, &QWidget::customContextMenuRequested, this, [this, tree](const QPoint& pos) {
      if (QMenu* menu = contextMenu(tree, tree->itemAt(pos))) menu->popup(tree->viewport()->mapToGlobal(pos));
    });
  }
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
      new ui::HelpButton(QStringLiteral("S11-01 지역 트리"),
                         QStringLiteral("사이트 · 건물 · 층 · 구역 · 호실로 계층을 만듭니다. 오른쪽 숫자는 하위를 포함한 카메라 수입니다."),
                         QStringLiteral("노드를 끌어 다른 노드 안(가운데)으로 옮기거나 위 · 아래 가장자리에 놓아 순서를 바꿉니다. 카메라를 "
                                        "다른 지역으로 옮기면 그 카메라를 볼 수 있는 사람이 바뀔 수 있어, 놓기 전에 변화를 보여 주고 "
                                        "확인을 받습니다. 지역 권한은 하위 지역 전체에 상속됩니다. 이름은 F2, 삭제는 Delete, 끌기 대신 "
                                        "맥락 메뉴(오른쪽 단추 · 메뉴 키)의 [다른 지역으로…].")));
  add_region_ = ui::kit::secondaryButton(QStringLiteral("+ 하위 지역"), frame);
  add_region_->setObjectName(QStringLiteral("S11-01-add"));
  connect(add_region_, &QPushButton::clicked, this, &RegionGroupPage::addRegion);
  head->addWidget(add_region_);
  region_tree_ = makeTree(QStringLiteral("S11-01-tree"), QStringLiteral("지역"), frame);
  region_tree_->setSelectionBar(true);
  // 캔버스 region[n].pick: 카메라 행을 눌러도 고른 지역(강조 · 2px 막대)은 그대로 — 현재 항목만 옮겨 끌기 · 메뉴 대상
  region_tree_->setSelectableKinds(QStringLiteral("r"));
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
      new ui::HelpButton(QStringLiteral("S11-02 그룹"),
                         QStringLiteral("지역과 상관없이 업무 단위로 카메라를 묶습니다. 한 카메라가 여러 그룹에 들어갈 수 있습니다."),
                         QStringLiteral("그룹은 권한 범위로도 쓸 수 있습니다(S12). 카메라를 그룹에서 빼도(Delete) 지역 배치와 녹화는 "
                                        "그대로입니다. 카메라를 지역 트리 · 미배치 · 다른 그룹에서 끌어다 놓거나 맥락 메뉴(오른쪽 단추 · 메뉴 "
                                        "키)의 [카메라 배정…] 으로 고르고, 그룹은 위 · 아래 가장자리에 놓아 순서를 바꾸거나 다른 그룹 가운데에 놓아 그 안에 넣습니다(1단계까지).")));
  add_group_ = ui::kit::secondaryButton(QStringLiteral("+ 그룹"), frame);
  add_group_->setObjectName(QStringLiteral("S11-02-add"));
  connect(add_group_, &QPushButton::clicked, this, &RegionGroupPage::addGroup);
  head->addWidget(add_group_);
  group_tree_ = makeTree(QStringLiteral("S11-02-tree"), QStringLiteral("그룹"), frame);
  group_tree_->setHandler([this](const DropTree::Drag& d, QTreeWidgetItem* t, Where w, bool drop) {
    return groupDrop(d.kind, d.id, t, int(w), drop);
  });
  // 카메라를 끄는 동안 놓을 그룹의 구성원 맨 아래에 "＋ 이름 놓는 중"(캔버스 Group1)
  group_tree_->setPlaceholder([this](const DropTree::Drag& d, QTreeWidgetItem* t, QString* text) -> QTreeWidgetItem* {
    if (d.kind != QLatin1Char('c') || !t) return nullptr;
    QTreeWidgetItem* g = t->data(0, kKindRole).toChar() == QLatin1Char('g') ? t : t->parent();
    if (!g) return nullptr;
    *text = QStringLiteral("＋ %1 놓는 중").arg(cameraName(d.id));
    return g;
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
      QStringLiteral("S11-03 미배치 카메라"),
      QStringLiteral("지역이 없는 카메라입니다. 지역 트리로 끌어다 놓으세요. 카메라가 알린 위치가 있으면 제안합니다."),
      QStringLiteral("미배치 카메라는 지역 권한으로 볼 수 없어 관리자에게만 보입니다. 녹화는 배치와 상관없이 등록 즉시 시작합니다. 조사에 "
                     "실패한 카메라도 배치는 할 수 있습니다. [제안대로](또는 Enter)는 제안된 지역에 바로 넣습니다. 지역 트리의 카메라를 "
                     "여기에 놓으면 미배치로 돌립니다. 끌기 대신 맥락 메뉴(오른쪽 단추 · 메뉴 키)의 [고른 지역에 배치…]."));
  QHBoxLayout* head = columnHead(col, frame, kUnassigned, help);
  unassigned_count_ = new QLabel(frame);
  unassigned_count_->setObjectName(QStringLiteral("S11-03-count"));
  unassigned_count_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  health::setTone(unassigned_count_, Tone::Warn);
  head->insertWidget(1, unassigned_count_);
  unassigned_ = makeTree(QStringLiteral("S11-03-list"), QStringLiteral("미배치 카메라"), frame);
  unassigned_->setCardMode(true);
  connect(unassigned_, &DropTree::suggestClicked, this,
          [this](QTreeWidgetItem* it) { acceptSuggestion(it->data(0, kIdRole).toString()); });
  unassigned_->setHandler([this](const DropTree::Drag& d, QTreeWidgetItem*, Where, bool drop) {
    return unassignedDrop(d.kind, d.id, drop);
  });
  col->addWidget(unassigned_, 1);
  return frame;
}

QWidget* RegionGroupPage::buildDetail(QWidget* parent) {
  auto* scroll = new QScrollArea;
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);  // 캔버스 상세는 세로로만 넘긴다
  auto* body = new QWidget(scroll);
  body->setObjectName(QStringLiteral("S11-04"));
  auto* col = new QVBoxLayout(body);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceXl, m::kSpaceXl, m::kSpaceXl);
  col->setSpacing(m::kSpaceLg + 2);

  auto* head = hbox();
  detail_type_ = typeBadge(QStringLiteral("S11-04-badge"), body);
  head->addWidget(detail_type_);
  detail_name_ = new QLabel(body);
  detail_name_->setObjectName(QStringLiteral("S11-04-title"));
  detail_name_->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  head->addWidget(detail_name_);
  detail_path_ = new ElideLabel(QString(), body);
  detail_path_->setProperty("muted", true);
  detail_path_->setObjectName(QStringLiteral("S11-04-path"));
  // 좁은 열에서는 경로가 말줄임(…)으로 줄어든다(전체는 툴팁) — 줄지 않으면 본문이 열보다 넓어져 카메라 줄이 잘리고 가로 막대가 생긴다
  head->addWidget(detail_path_, 0);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("S11-04 지역 상세"), QStringLiteral("이름 · 유형 · 평면도를 바꾸고, 이 지역에 걸린 권한 규칙을 확인합니다."),
      QStringLiteral("이름을 바꿔도 권한 규칙은 지역 ID 로 묶여 있어 그대로 유지됩니다. 이름은 Enter 나 칸을 떠날 때 저장됩니다. "
                     "평면도는 E-map(S17)에서 카메라 아이콘과 함께 편집합니다. 서버가 지역 유형(type) · 평면도(map_name)를 주지 않으면 "
                     "그 칸은 서버 준비 중으로 보입니다."),
      body));
  head->addStretch(1);
  delete_region_ = ui::kit::ghostButton(QStringLiteral("지역 삭제"), body);
  setLineIcon(delete_region_, Glyph::Trash, 14);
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
  name_edit_->setMinimumWidth(160);  // 넓으면 320 까지, 좁은 열에서는 줄어 본문이 열 안에 든다
  name_edit_->setMaximumWidth(320);
  name_edit_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  connect(name_edit_, &QLineEdit::editingFinished, this, [this] {
    if (!filling_ && !name_region_.isEmpty()) renameRegion(name_region_, name_edit_->text());
  });
  kv->addWidget(name_edit_, r++, 1, Qt::AlignLeft);
  label(QStringLiteral("유형"));
  type_ = new QComboBox(body);
  type_->setObjectName(QStringLiteral("S11-04-type"));
  type_->setAccessibleName(QStringLiteral("지역 유형"));
  type_->addItem(QStringLiteral("—"), QString());
  for (const QString& code : regionTypeCodes()) type_->addItem(regionTypeLabel(code), code);
  type_->setFixedWidth(160);
  connect(type_, &QComboBox::activated, this, [this](int i) {
    if (!filling_ && !region_.isEmpty()) setRegionType(region_, type_->itemData(i).toString());
  });
  kv->addWidget(type_, r++, 1, Qt::AlignLeft);
  label(QStringLiteral("카메라"));
  count_ = new QLabel(body);
  count_->setObjectName(QStringLiteral("S11-04-count"));
  kv->addWidget(count_, r++, 1);
  label(QStringLiteral("평면도"));
  auto* map_row = hbox();
  map_ = new QLabel(body);
  map_->setObjectName(QStringLiteral("S11-04-map"));
  map_row->addWidget(map_);
  // 연결된 평면도는 링크(캔버스 "본관동_1F.png") — E-map(S17)으로 연다
  map_link_ = linkButton(QString(), QStringLiteral("S11-04-map-open"), body);
  map_link_->setToolTip(QStringLiteral("E-map(S17)에서 열기 — 카메라 아이콘과 함께 편집합니다"));
  connect(map_link_, &QPushButton::clicked, this, [this] {
    emit intentRequested(QStringLiteral("emap.open"), {{QStringLiteral("region_id"), region_}});
  });
  map_row->addWidget(map_link_);
  map_row->addStretch(1);
  kv->addLayout(map_row, r++, 1);
  label(QStringLiteral("권한 규칙"));
  auto* rules_row = hbox();
  rules_row->setSpacing(m::kSpaceXs);
  rules_ = new QLabel(body);
  rules_->setObjectName(QStringLiteral("S11-04-rules"));
  rules_row->addWidget(rules_);
  rules_link_ = linkButton(QStringLiteral("보기"), QStringLiteral("S11-04-rules-open"), body);
  rules_link_->setToolTip(QStringLiteral("사용자 · 권한(S12)에서 이 지역을 범위로 쓰는 규칙 보기"));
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

void RegionGroupPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  // 다른 관리자가 바꾼 것을 보이게 열 때마다 새로 받는다(보내는 중 · 실패해 남은 변경이 있으면 그대로 둔다)
  if (!busy_) reload();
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
  types_supported_ = regionsHaveField(load_regions_.body, "type");
  maps_supported_ = regionsHaveField(load_regions_.body, "map_name");
  groups_nested_ = regionsHaveField(load_groups_.body, "parent_id");
  applyModel();
  if (!select_after_region_.isEmpty() && index_.find(select_after_region_)) region_ = select_after_region_;
  if (!select_after_group_.isEmpty() && group(select_after_group_)) group_ = select_after_group_;
  const bool new_region = focus_name_after_ && !select_after_region_.isEmpty() && region_ == select_after_region_;
  const bool new_group = !select_after_group_.isEmpty() && group_ == select_after_group_;
  select_after_region_.clear();
  select_after_group_.clear();
  focus_name_after_ = false;
  loaded_ = true;
  // 서버와 맞춘 시각 — 아직 이 화면에서 저장한 것이 없으면 불러온 때("✓ 저장됨 14:31")
  if (!saved_at_.isValid()) saved_at_ = QDateTime::currentDateTime();
  redraw();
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

void RegionGroupPage::applyModel() {
  json regions = load_regions_.body, cams = load_cameras_.body, groups = load_groups_.body;
  // 실패해 남은 변경을 덮는다 — 이 화면은 변경을 유지해 보이고, 다른 사용자 화면은 아직 서버 값(띠 ? 안내)
  for (const Batch& b : failed_) applyOps(b.ops, &regions, &cams, &groups);
  region_list_ = regionsFromJson(regions);
  index_ = RegionIndex(region_list_);
  groups_ = groupsFromJson(groups);
  cameras_ = camerasFromJson(cams);
  server_order_.clear();
  for (int i = 0; i < cameras_.size(); ++i) server_order_.insert(cameras_[i].id, i);
  std::stable_sort(cameras_.begin(), cameras_.end(), [](const Camera& a, const Camera& b) { return a.name < b.name; });
}

void RegionGroupPage::redraw() {
  if (!index_.find(region_)) {
    const QStringList top = index_.children(QString());
    region_ = top.isEmpty() ? QString() : top.first();
  }
  // 그룹은 미리 고르지 않는다(캔버스 그룹 열에 강조 없음) — 누르거나 메뉴를 열 때 고른다
  if (!group(group_)) group_.clear();
  rebuildRegions();
  rebuildGroups();
  rebuildUnassigned();
  refreshDetail();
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
    // 유형 배지 — 색만으로 가르지 않게 글자(사이트 · 건물 …)를 함께
    if (types_supported_ && !r->type.isEmpty()) {
      const QString label = regionTypeLabel(r->type);
      it->setData(0, kBadgeRole, label);
      it->setData(0, kBadgeToneRole, regionTypeTone(label));
    }
    it->setText(1, QString::number(totalCameraCount(index_, cameras_, id)));
    it->setForeground(1, ui::ThemeManager::instance().color(QStringLiteral("tx4")));
    it->setFont(1, ui::uiFont(m::kTextXs));
    it->setToolTip(0, regionLabel(id));
    it->setToolTip(1, QStringLiteral("하위 포함 카메라 %1대").arg(it->text(1)));
    parent ? parent->addChild(it) : region_tree_->addTopLevelItem(it);
    for (const Camera& c : cameras_)
      if (c.region == id) {
        QTreeWidgetItem* ci = DropTree::makeItem(QLatin1Char('c'), c.id, c.name);
        ci->setData(0, kBadgeRole, QStringLiteral("카메라"));
        ci->setData(0, kBadgeToneRole, QStringLiteral("tx3"));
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
  std::function<void(QTreeWidgetItem*, const Group&)> add = [&](QTreeWidgetItem* parent, const Group& g) {
    QTreeWidgetItem* it = DropTree::makeItem(QLatin1Char('g'), g.id, g.name);
    if (editable) it->setFlags(it->flags() | Qt::ItemIsEditable);
    QFont f = it->font(0);
    f.setWeight(QFont::DemiBold);
    it->setFont(0, f);
    if (!g.description.isEmpty()) it->setData(0, kMetaRole, QStringLiteral("· ") + g.description);
    it->setText(1, QString::number(g.members.size()));
    it->setForeground(1, ui::ThemeManager::instance().color(QStringLiteral("tx4")));
    parent ? parent->addChild(it) : group_tree_->addTopLevelItem(it);
    // 하위 그룹(1단계) 먼저, 그다음 카메라
    for (const QString& sub : groupChildren(groups_, g.id))
      if (const Group* sg = group(sub)) add(it, *sg);
    for (const QString& cam : g.members) {
      const Camera* c = camera(cam);
      QTreeWidgetItem* ci = DropTree::makeItem(QLatin1Char('c'), cam, c ? c->name : cam);
      // 어느 지역의 카메라인지 — 이름에 지역이 드러나지 않을 때만 마지막 두 단계(캔버스: "BulletCam1 · 정문 › 101호",
      // "정문 PTZ-01" · "별관 BulletCam5" 는 덧붙임 없음)
      if (c && index_.find(c->region) && !cameraNameShowsRegion(c->name, index_.pathNames(c->region))) {
        ci->setData(0, kMetaRole, QStringLiteral("· ") + shortPath(c->region));
        ci->setData(0, kMetaToneRole, QStringLiteral("tx4"));
      }
      ci->setToolTip(0, c ? regionLabel(c->region) : QString());
      it->addChild(ci);
    }
    it->setExpanded(!collapsed_.contains(QStringLiteral("g") + g.id));
  };
  for (const QString& id : groupChildren(groups_, QString()))
    if (const Group* g = group(id)) add(nullptr, *g);
  if (QTreeWidgetItem* cur = group_tree_->findItem(QLatin1Char('g'), group_)) group_tree_->setCurrentItem(cur);
  filling_ = false;
}

void RegionGroupPage::rebuildUnassigned() {
  filling_ = true;
  const QString keep = unassigned_->currentItem() ? unassigned_->currentItem()->data(0, kIdRole).toString() : QString();
  unassigned_->clear();
  QList<Camera> list = unassignedCameras(index_, cameras_);
  // 서버 목록 순서(이름 순이 아니라 — 캔버스처럼 마법사에서 막 등록한 카메라가 그 순서대로)
  std::stable_sort(list.begin(), list.end(),
                   [this](const Camera& a, const Camera& b) { return server_order_.value(a.id) < server_order_.value(b.id); });
  for (const Camera& c : list) {
    QTreeWidgetItem* it = DropTree::makeItem(QLatin1Char('c'), c.id, c.name);
    it->setData(0, kCardRole, true);
    // 조사 실패도 배치는 할 수 있다 — 글로 알린다(색만으로 가르지 않게 ✕)
    const bool failed = c.probe_state == QLatin1String("failed");
    it->setData(0, kSubRole, failed ? QStringLiteral("✕ 조사 실패 · 배치만") : c.host);
    it->setData(0, kSubToneRole, failed ? QStringLiteral("rect") : QStringLiteral("tx3"));
    it->setData(0, kSubMonoRole, !failed);
    // 카메라가 알린 위치로 서버가 고른 지역 — 칩 + [제안대로]
    if (!c.suggested_region.isEmpty() && index_.find(c.suggested_region)) {
      QStringList path = index_.pathNames(c.suggested_region);
      while (path.size() > 2) path.removeFirst();
      it->setData(0, kSuggestRole, QStringLiteral("제안 · ") + path.join(QStringLiteral(" › ")));
    }
    it->setToolTip(0, failed ? QStringLiteral("%1 · 조사 실패 — 배치는 할 수 있습니다").arg(c.host) : c.host);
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
  setBadge(detail_type_, types_supported_ ? regionTypeLabel(r->type) : QString());
  // 유형: 서버가 type 을 주면 고를 수 있고, 아니면 서버 준비 중
  type_->setCurrentIndex(std::max(0, type_->findData(regionTypeCode(r->type))));
  type_->setToolTip(types_supported_ ? QString() : QStringLiteral("서버 준비 중 — 지역에 유형(type) 필드가 없습니다"));
  // 평면도: 서버가 map_name 을 주면 이름(E-map 에서 편집), 아니면 서버 준비 중
  const bool has_map = maps_supported_ && !r->map_name.isEmpty();
  map_->setVisible(!has_map);
  map_link_->setVisible(has_map);
  map_link_->setText(has_map ? r->map_name : QString());
  if (!maps_supported_) {
    map_->setText(QStringLiteral("서버 준비 중"));
    map_->setToolTip(QStringLiteral("지역에 평면도 연결(map_name) 필드가 없습니다"));
  } else {
    map_->setText(QStringLiteral("없음"));
    map_->setToolTip(QStringLiteral("평면도는 E-map(S17)에서 카메라 아이콘과 함께 연결합니다"));
  }
  health::setTone(map_, Tone::Muted);
  detail_name_->setText(r->name);
  QStringList path = index_.pathNames(region_);
  path.removeLast();
  static_cast<ElideLabel*>(detail_path_)->setFullText(path.join(QStringLiteral(" › ")));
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
    rules_->setText(QStringLiteral("%1개 ·").arg(ruleCount(roles_, "region", region_)));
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
      // 연결 상태 점(서버가 state 를 줄 때만) — 채운 점 = 연결됨, 빈 점 = 끊김. 글자는 접근 설명 · 툴팁에
      if (!c.state.isEmpty()) {
        const bool on = cameraOnline(c.state);
        auto* dot = new QLabel(row);
        dot->setFixedSize(7, 7);
        dot->setProperty("dot", on ? QStringLiteral("on") : QStringLiteral("off"));
        dot->setToolTip(on ? QStringLiteral("● 연결됨") : QStringLiteral("○ 끊김 · %1").arg(c.state));
        dot->setAccessibleDescription(dot->toolTip());
        h->addWidget(dot);
      }
      // 좁은 열(설정 목록 · 도크 옆)에서는 이름 · 어디가 말줄임으로 줄어 [다른 지역으로] 가 잘리지 않는다
      auto* name = new ElideLabel(c.name, row);
      name->setObjectName(QStringLiteral("S11-04-cam-name"));
      h->addWidget(name);
      auto* where = new ElideLabel(rid == region_ ? QStringLiteral("직접") : index_.find(rid)->name, row);
      where->setProperty("muted", true);
      where->setFont(ui::uiFont(m::kTextSm));
      h->addWidget(where);
      h->addStretch(1);
      auto* move = ui::kit::ghostButton(QStringLiteral("다른 지역으로"), row);
      move->setObjectName(QStringLiteral("S11-04-move-%1").arg(i++));
      move->setFixedHeight(m::kControlSmall);
      const QString id = c.id;
      connect(move, &QPushButton::clicked, this, [this, id] { askMoveCamera(id, QString(), true); });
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
  // 실패한 변경이 남아도 다른 편집은 된다(캔버스 저장 실패 상태) — 막는 것은 보내는 중 · 서버 전환 중뿐
  const bool free = !busy_ && !switching_;
  const bool regions_ok = canEditRegions(), groups_ok = canEditGroups(), cams_ok = canMoveCameras();
  QString state, text;
  Tone tone = Tone::Normal;
  if (!regions_ok && !groups_ok) {
    text = QStringLiteral("읽기 전용 · region.manage 필요"), tone = Tone::Muted, state = QStringLiteral("readonly");
  } else if (busy_) {
    text = QStringLiteral("⟳ 저장 중…"), tone = Tone::Normal, state = QStringLiteral("saving");
  } else if (switching_) {
    text = failed_.isEmpty() ? QStringLiteral("⟳ 서버 전환 중 · 변경 잠김") : QStringLiteral("⟳ 서버 전환 중 · 전환 뒤 다시 보냄");
    tone = Tone::Warn, state = QStringLiteral("switching");
  } else if (!failed_.isEmpty()) {
    text = QStringLiteral("✕ 저장 안 됨 %1건").arg(failed_.size()), tone = Tone::Bad, state = QStringLiteral("failed");
  } else {
    text = QStringLiteral("✓ 저장됨 %1").arg(saved_at_.toString(QStringLiteral("HH:mm")));
    tone = Tone::Ok, state = QStringLiteral("saved");
  }
  status_->setText(text);
  health::setTone(status_, tone);
  status_->setProperty("saveState", state);
  status_->setVisible(loaded_);

  fail_band_->setVisible(!failed_.isEmpty());
  if (!failed_.isEmpty()) {
    const Batch& last = failed_.last();
    fail_what_->setText(failed_.size() > 1 ? QStringLiteral("%1 외 %2건").arg(last.label).arg(failed_.size() - 1) : last.label);
    QStringList all;
    for (const Batch& b : failed_) all << b.full;
    fail_what_->setToolTip(all.join(QLatin1Char('\n')));
    fail_text_->setText(QStringLiteral("%1 · %2").arg(last.reason, last.at.toString(QStringLiteral("HH:mm:ss"))));
  }
  retry_->setEnabled(free);
  discard_->setEnabled(!busy_);

  auto gate = [&](QWidget* w, bool perm_ok, const QString& perm, bool extra = true) {
    w->setEnabled(perm_ok && free && extra);
    w->setToolTip(perm_ok ? QString() : ui::kit::permissionTooltip(perm));
  };
  gate(add_region_, regions_ok, kRegionManage);
  gate(delete_region_, regions_ok, kRegionManage, !region_.isEmpty());
  gate(add_group_, groups_ok, kGroupManage);
  name_edit_->setReadOnly(!regions_ok || !free);
  type_->setEnabled(types_supported_ && regions_ok && free && !region_.isEmpty());
  if (types_supported_) type_->setToolTip(regions_ok ? QString() : ui::kit::permissionTooltip(kRegionManage));
  prev_->setEnabled(!busy_);
  next_->setEnabled(!busy_);
  next_->setToolTip(failed_.isEmpty() ? QString() : QStringLiteral("저장 안 된 변경이 있습니다 — 다시 시도하거나 버린 뒤 넘어가도 됩니다"));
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

QString RegionGroupPage::regionName(const QString& id) const {
  const Region* r = index_.find(id);
  return r ? r->name : kUnassigned;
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
  if (busy_ || switching_) return false;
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
  if (busy_ || switching_ || !canEditGroups()) return false;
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
    if (!group(id)) return false;
    QString parent, before;
    if (target) {
      if (target->data(0, kKindRole).toChar() != QLatin1Char('g')) return false;
      const QString tid = target->data(0, kIdRole).toString();
      if (where == Where::On) {
        // 가운데 = 그 그룹 안(하위 그룹 1단계) — 서버가 parent_id 를 다룰 때만
        if (!groups_nested_) return false;
        parent = tid;
      } else {
        parent = groupParent(groups_, tid);
        const QStringList sib = groupChildren(groups_, parent);
        const int at = int(sib.indexOf(tid)) + (where == Where::After ? 1 : 0);
        for (int i = at; i < sib.size(); ++i)
          if (sib[i] != id) {
            before = sib[i];
            break;
          }
      }
    } else {
      parent.clear();  // 빈 곳 = 최상위 끝
    }
    if (!parent.isEmpty() && !groups_nested_) return false;
    if (parent != groupParent(groups_, id) && !groups_nested_) return false;
    if (moveGroupOps(groups_, id, parent, before).isEmpty()) return false;
    if (drop) nestGroup(id, parent, before);
    return true;
  }
  return false;
}

bool RegionGroupPage::unassignedDrop(QChar kind, const QString& id, bool drop) {
  if (busy_ || switching_ || kind != QLatin1Char('c') || !canMoveCameras()) return false;
  const Camera* c = camera(id);
  if (!c || !index_.find(c->region)) return false;
  if (drop) askMoveCamera(id, QString());
  return true;
}

// ---------------------------------------------------------------- 동작

namespace {
// 새 변경이 실패해 남은 변경을 갈음하는가 — 같은 대상(method · 경로)의 같은 칸을 모두 다시 쓴다
bool supersedes(const QList<Op>& next, const QList<Op>& old) {
  return std::any_of(old.begin(), old.end(), [&](const Op& o) {
    return std::any_of(next.begin(), next.end(), [&](const Op& n) {
      if (n.method != o.method || n.path != o.path) return false;
      if (!o.body.is_object()) return true;
      for (auto it = o.body.begin(); it != o.body.end(); ++it)
        if (!n.body.is_object() || !n.body.contains(it.key())) return false;
      return true;
    });
  });
}
}  // namespace

void RegionGroupPage::run(QList<Op> ops, const QString& label, std::function<void(const json&)> done, const QString& full) {
  if (ops.isEmpty() || busy_ || switching_ || !deps_.rest) return;
  failed_.erase(std::remove_if(failed_.begin(), failed_.end(), [&](const Batch& b) { return supersedes(ops, b.ops); }),
                failed_.end());
  auto_retried_ = false;
  reload_after_ = false;
  Batch batch;
  batch.ops = std::move(ops);
  batch.label = label;
  batch.full = full.isEmpty() ? label : full;
  batch.done = std::move(done);
  queue_ << std::move(batch);
  step();
}

void RegionGroupPage::step() {
  if (queue_.isEmpty()) {
    busy_ = false;
    refreshState();
    // 서버가 바뀐 것이 있으면 다시 받는다(실패해 남은 변경은 받은 값 위에 다시 덮는다). 모두 실패했으면 받지 않고
    // 실패한 변경을 화면에 덮는다(변경 유지). 다시 받기가 실패하면 직전 값을 흐리게 두고 띠로 알린다(ScreenState).
    if (reload_after_) {
      reload_after_ = false;
      reload();
    } else if (loaded_ && !failed_.isEmpty()) {
      applyModel();
      redraw();
    }
    return;
  }
  busy_ = true;
  refreshState();
  const Op op = queue_.first().ops.first();
  QPointer<RegionGroupPage> self(this);
  deps_.rest->request(op.method, op.path, op.body.is_null() ? std::nullopt : std::optional<json>(op.body), [self, op](net::ApiResult r) {
    if (!self || self->queue_.isEmpty()) return;
    Batch& b = self->queue_.first();
    if (r.ok) {
      self->reload_after_ = true;
      b.ops.removeFirst();
      if (b.ops.isEmpty()) {
        if (b.done) b.done(r.body);
        self->saved_at_ = QDateTime::currentDateTime();
        self->queue_.removeFirst();
      }
      return self->step();
    }
    if (r.status == 409) {
      // 다른 곳에서 먼저 바뀌었다 — 이 변경은 버리고 최신을 다시 받는다
      self->reload_after_ = true;
      self->queue_.removeFirst();
      emit self->notice(QStringLiteral("다른 곳에서 먼저 바뀌어 최신 지역 · 그룹을 다시 불러왔습니다 — %1").arg(failReason(r, permOf(op))));
      return self->step();
    }
    b.reason = failReason(r, permOf(op));
    b.status = r.error.http_status;
    b.at = QDateTime::currentDateTime();
    self->failed_ << std::move(b);
    self->queue_.removeFirst();
    self->step();
  });
}

void RegionGroupPage::retry() {
  if (busy_ || failed_.isEmpty() || switching_) return;
  queue_ = std::move(failed_);
  failed_.clear();
  reload_after_ = false;
  step();
}

void RegionGroupPage::discard() {
  if (busy_) return;
  failed_.clear();
  // 곧바로 서버 값으로 되돌려 보이고, 그사이 바뀐 것이 있을 수 있어 다시 받는다
  if (loaded_) {
    applyModel();
    redraw();
  }
  refreshState();
  reload();
}

void RegionGroupPage::addRegion() {
  if (!canEditRegions()) return;
  const QString parent = index_.find(region_) ? region_ : QString();
  json body{{"name", "새 지역"}, {"parent_id", ss(parent)}, {"sort", index_.children(parent).size()}};
  QPointer<RegionGroupPage> self(this);
  run({Op{"POST", kRegions, body}}, QStringLiteral("새 지역 → %1").arg(parent.isEmpty() ? QStringLiteral("최상위") : regionName(parent)),
      [self](const json& b) {
        if (!self || !b.is_object()) return;
        self->select_after_region_ = qs(b.value("id", std::string()));
        self->focus_name_after_ = true;
      },
      QStringLiteral("새 지역 → %1").arg(parent.isEmpty() ? QStringLiteral("최상위") : regionLabel(parent)));
}

void RegionGroupPage::renameRegion(const QString& id, const QString& name) {
  const Region* r = index_.find(id);
  const QString n = name.trimmed();
  if (!r || n == r->name) return;
  if (n.isEmpty() || !canEditRegions() || busy_ || switching_) {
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
  const QString to = new_parent.isEmpty() ? QStringLiteral("최상위") : regionName(new_parent);
  const QString to_full = new_parent.isEmpty() ? QStringLiteral("최상위") : regionLabel(new_parent);
  run(moveRegionOps(index_, id, new_parent, before),
      reparent ? QStringLiteral("%1 → %2").arg(r->name, to) : QStringLiteral("%1 순서").arg(r->name), {},
      reparent ? QStringLiteral("%1 → %2").arg(regionLabel(id), to_full) : QString());
}

QString RegionGroupPage::shortPath(const QString& id) const {
  if (!index_.find(id)) return kUnassigned;
  QStringList path = index_.pathNames(id);
  while (path.size() > 2) path.removeFirst();
  return path.join(QStringLiteral(" › "));
}

void RegionGroupPage::fetchPreview(const QString& path, QObject* guard, std::function<void(PreviewState, const AccessPreview&, const QString&)> done) {
  if (!deps_.rest) return done(PreviewState::Pending, {}, QString());
  QPointer<QObject> alive(guard);
  deps_.rest->get(path, [alive, done](net::ApiResult r) {
    if (!alive) return;
    if (r.ok) return done(PreviewState::Ready, accessPreviewFromJson(r.body), QString());
    const int s = r.error.http_status;
    if (s == 404 || s == 405 || s == 501) return done(PreviewState::Pending, {}, QString());
    done(PreviewState::Failed, {}, failReason(r, QStringLiteral("camera.manage")));
  });
}

QDialog* RegionGroupPage::askMoveCamera(const QString& camera_id, const QString& target_in, bool choose) {
  const Camera* cam = camera(camera_id);
  if (!cam || !canMoveCameras() || busy_ || switching_) return nullptr;
  const QString from = index_.find(cam->region) ? cam->region : QString();
  // [다른 지역으로] — 캔버스처럼 옮길 곳이 정해진 채(굵은 이름 · − + = 상자) 열고, [바꾸기] 로 목록을 연다
  const QString target = choose ? defaultMoveTarget(index_, from, region_) : (index_.find(target_in) ? target_in : QString());
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S11-04-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setWindowTitle(QStringLiteral("카메라 이동"));
  dlg->setAccessibleName(QStringLiteral("카메라 이동 확인"));
  dlg->setFixedWidth(480);
  ui::kit::setThemedStyle(dlg, s11Style());
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  dialogHead(dlg, new QLabel(QStringLiteral("카메라 이동"), dlg),
             new ui::HelpButton(
                 QStringLiteral("이동하면 권한이 바뀝니다"),
                 QStringLiteral("지역 권한은 하위 전체에 상속되므로, 카메라의 지역이 바뀌면 그 카메라를 볼 수 있는 사람이 달라집니다."),
                 QStringLiteral("계산 규칙: 사용자별로 옮기기 전과 후의 지역 규칙(하위 상속 · deny 우선)과 그룹 · 카메라 규칙을 다시 평가합니다. "
                                "그룹 규칙으로 보는 사람은 그대로입니다. 옮기면 볼 수 없게 된 사용자의 라이브 · 재생 세션은 바로 끊기고, "
                                "녹화와 저장된 영상은 영향이 없습니다. 변화 계산은 서버가 합니다: %1")
                     .arg(kAccessPreview)),
             QStringLiteral("S11-04-dialog-close"), col);

  auto* body = new QWidget(dlg);
  auto* bc = new QVBoxLayout(body);
  bc->setContentsMargins(14, 14, 14, 14);
  bc->setSpacing(m::kSpaceLg);
  auto* what = hbox();
  auto* name = new QLabel(cam->name, body);
  name->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  what->addWidget(name);
  what->addWidget(health::mutedLabel(shortPath(from), body));
  auto* arrow = new QLabel(QStringLiteral("→"), body);
  what->addWidget(arrow);
  // 옮길 곳은 굵은 이름(캔버스). [다른 지역으로] 로 열었으면 [바꾸기] 가 목록을 연다.
  auto* to_name = new QLabel(body);
  to_name->setObjectName(QStringLiteral("S11-04-target-name"));
  to_name->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  what->addWidget(to_name);
  auto* to = new QComboBox(body);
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
  to->hide();
  to_name->setText(regionName(target));
  to_name->setToolTip(regionLabel(target));
  what->addWidget(to, 1);
  QPushButton* change = nullptr;
  if (choose) {
    change = linkButton(QStringLiteral("바꾸기"), QStringLiteral("S11-04-target-change"), body);
    change->setToolTip(QStringLiteral("옮길 지역을 목록에서 고릅니다"));
    what->addWidget(change);
    connect(change, &QPushButton::clicked, to, [to, to_name, change] {
      to_name->hide();
      change->hide();
      to->show();
      to->setFocus();
    });
  }
  auto* stretch = new QWidget(body);
  stretch->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
  what->addWidget(stretch, 1);
  bc->addLayout(what);
  // 볼 수 있는 사람 변화 — 서버 계산을 받아 채운다
  auto* impact = new QWidget(body);
  impact->setObjectName(QStringLiteral("S11-04-impact-area"));
  auto* ic = new QVBoxLayout(impact);
  ic->setContentsMargins(0, 0, 0, 0);
  ic->setSpacing(m::kSpaceLg);
  bc->addWidget(impact);
  col->addWidget(body);

  auto* foot = new QFrame(dlg);
  foot->setProperty("dfoot", true);
  auto* fl = new QHBoxLayout(foot);
  fl->setContentsMargins(14, 12, 14, 12);
  fl->setSpacing(m::kSpaceMd);
  fl->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), foot);
  cancel->setObjectName(QStringLiteral("S11-04-dialog-cancel"));
  cancel->setDefault(true);
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  fl->addWidget(cancel);
  auto* ok = ui::kit::primaryButton(QStringLiteral("옮기기"), foot);
  ok->setObjectName(QStringLiteral("S11-04-dialog-ok"));
  ok->setAutoDefault(false);
  connect(ok, &QPushButton::clicked, dlg, &QDialog::accept);
  fl->addWidget(ok);
  col->addWidget(foot);

  auto seq = std::make_shared<int>(0);
  auto clear = [ic] {
    while (QLayoutItem* item = ic->takeAt(0)) {
      if (item->widget()) item->widget()->deleteLater();
      delete item;
    }
  };
  auto box = [impact](const QString& obj, const QString& kind, const QString& title, Tone tone,
                      const QList<AccessPreview::Person>& people) {
    auto* f = new QFrame(impact);
    f->setObjectName(obj);
    f->setProperty("impact", kind);
    f->setAttribute(Qt::WA_StyledBackground);
    auto* v = new QVBoxLayout(f);
    v->setContentsMargins(10, 8, 10, 8);
    v->setSpacing(m::kSpaceXs);
    auto* t = new QLabel(title, f);
    t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
    health::setTone(t, tone);
    v->addWidget(t);
    for (const AccessPreview::Person& p : people) {
      auto* row = new QHBoxLayout;
      row->setSpacing(m::kSpaceSm);
      // 이름 · 역할 · 규칙은 서버 글 — 서식으로 해석하지 않는다(리뷰 ca9b MINOR)
      auto* name = new QLabel(p.user, f);
      name->setTextFormat(Qt::PlainText);
      row->addWidget(name);
      auto* d = health::mutedLabel(p.detail, f);
      d->setTextFormat(Qt::PlainText);
      d->setFont(ui::uiFont(m::kTextSm));
      row->addWidget(d);
      row->addStretch(1);
      v->addLayout(row);
    }
    return f;
  };
  QPointer<QDialog> guard(dlg);
  auto refresh = [this, guard, seq, clear, box, ic, impact, to, ok, from, camera_id] {
    if (!guard) return;
    const QString dest = to->currentData().toString();
    ok->setEnabled(dest != from);
    ok->setToolTip(dest == from ? QStringLiteral("지금 지역과 같습니다") : QString());
    clear();
    const int my = ++*seq;
    if (dest == from) return;
    auto* wait = health::mutedLabel(QStringLiteral("볼 수 있는 사람 변화 계산 중…"), impact);
    wait->setObjectName(QStringLiteral("S11-04-impact-loading"));
    ic->addWidget(wait);
    fetchPreview(kCameras + QLatin1Char('/') + camera_id + QStringLiteral("/access-preview?region_id=") + dest, guard,
                 [seq, my, clear, box, ic, impact](PreviewState st, const AccessPreview& pv, const QString& reason) {
                   if (my != *seq) return;
                   clear();
                   if (st != PreviewState::Ready) {
                     auto* card = new Card(impact);
                     card->setObjectName(QStringLiteral("S11-04-impact"));
                     health::setTone(card, Tone::Warn);
                     auto* t = new QLabel(st == PreviewState::Pending ? QStringLiteral("▲ 볼 수 있는 사람 변화 · 서버 준비 중")
                                                                      : QStringLiteral("▲ 볼 수 있는 사람 변화를 확인하지 못했습니다"),
                                          card);
                     t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
                     health::setTone(t, Tone::Warn);
                     card->box()->addWidget(t);
                     auto* note = health::mutedLabel(
                         st == PreviewState::Pending
                             ? QStringLiteral("옮기면 이 카메라를 볼 수 있는 사람이 바뀔 수 있습니다. 그룹 규칙으로 보는 사람은 그대로입니다.")
                             : reason,
                         card);
                     note->setWordWrap(true);
                     card->box()->addWidget(note);
                     ic->addWidget(card);
                     return;
                   }
                   ic->addWidget(box(QStringLiteral("S11-04-lose"), QStringLiteral("bad"),
                                     QStringLiteral("− 볼 수 없게 됨 %1").arg(pv.lose_count), Tone::Bad, pv.lose));
                   ic->addWidget(box(QStringLiteral("S11-04-gain"), QStringLiteral("ok"),
                                     QStringLiteral("+ 새로 볼 수 있음 %1").arg(pv.gain_count), Tone::Ok, pv.gain));
                   if (pv.names_hidden) {
                     auto* hidden = health::mutedLabel(QStringLiteral("이름은 사용자 · 역할 관리 권한이 있어야 보입니다"), impact);
                     hidden->setObjectName(QStringLiteral("S11-04-names-hidden"));
                     hidden->setFont(ui::uiFont(m::kTextSm));
                     ic->addWidget(hidden);
                   }
                   if (pv.same >= 0) {
                     auto* same = health::mutedLabel(
                         pv.same_note.isEmpty() ? QStringLiteral("= 그대로 %1명").arg(pv.same)
                                                : QStringLiteral("= 그대로 %1명 (%2)").arg(pv.same).arg(pv.same_note),
                         impact);
                     same->setObjectName(QStringLiteral("S11-04-same"));
                     same->setFont(ui::uiFont(m::kTextSm));
                     ic->addWidget(same);
                   }
                 });
  };
  connect(to, &QComboBox::currentIndexChanged, dlg, refresh);
  refresh();
  cancel->setFocus();
  connect(dlg, &QDialog::accepted, this, [this, to, camera_id, from] {
    const QString dest = to->currentData().toString();
    if (dest == from) return;
    // 띠에는 짧게("BulletCam1 → 별관동"), 전체 경로는 툴팁
    run({Op{"PUT", kCameras + QLatin1Char('/') + camera_id, json{{"region_id", ss(dest)}}}},
        QStringLiteral("%1 → %2").arg(cameraName(camera_id), regionName(dest)), {},
        QStringLiteral("%1 → %2").arg(cameraName(camera_id), regionLabel(dest)));
  });
  dlg->open();
  return dlg;
}

QDialog* RegionGroupPage::askDeleteRegion() {
  const Region* r = index_.find(region_);
  if (!r || !canEditRegions() || busy_ || switching_) return nullptr;
  const DeletePlan plan = deletePlan(index_, cameras_, region_);
  const bool has_inside = plan.subtree_regions > 0 || plan.subtree_cameras > 0;
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S11-05-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setWindowTitle(QStringLiteral("지역 삭제"));
  dlg->setAccessibleName(QStringLiteral("지역 삭제 확인"));
  dlg->setFixedWidth(480);
  ui::kit::setThemedStyle(dlg, s11Style());
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  auto* title = new QLabel(QStringLiteral("지역 삭제 · %1").arg(r->name), dlg);
  title->setObjectName(QStringLiteral("S11-05-title"));
  dialogHead(dlg, title,
             new ui::HelpButton(QStringLiteral("S11-05 지역 삭제"),
                                QStringLiteral("지역은 비어 있을 때만 지웁니다. 안에 있는 하위 지역과 카메라는 먼저 상위 지역으로 옮깁니다."),
                                QStringLiteral("이 지역을 범위로 쓰는 권한 규칙은 함께 지워지므로 볼 수 있는 사람이 바뀔 수 있습니다. 녹화와 "
                                               "저장된 영상은 영향이 없습니다. 삭제는 감사 기록에 남고 되돌릴 수 없습니다. 다시 쓰려면 지역을 "
                                               "새로 만들고 규칙을 다시 겁니다.")),
             QStringLiteral("S11-05-close"), col);

  auto* body = new QWidget(dlg);
  auto* bc = new QVBoxLayout(body);
  bc->setContentsMargins(14, 14, 14, 14);
  bc->setSpacing(m::kSpaceMd + 2);
  auto* kv = new QGridLayout;
  kv->setHorizontalSpacing(m::kSpaceLg);
  kv->setVerticalSpacing(m::kSpaceMd + 2);
  kv->setColumnMinimumWidth(0, 110);
  kv->setColumnStretch(1, 1);
  int row = 0;
  auto add = [&](const QString& label, QWidget* value) {
    kv->addWidget(camera_settings::fieldLabel(label, body), row, 0);
    kv->addWidget(value, row++, 1);
  };
  auto* inside = new QLabel(QStringLiteral("하위 지역 %1 · 카메라 %2대").arg(plan.subtree_regions).arg(plan.subtree_cameras), body);
  inside->setObjectName(QStringLiteral("S11-05-inside"));
  add(QStringLiteral("안에 있는 것"), inside);
  auto* target = new QWidget(body);
  auto* tl = hbox(target);
  tl->setSpacing(m::kSpaceSm);
  auto* target_name = new QLabel(plan.parent.isEmpty() ? QStringLiteral("(최상위)") : index_.find(plan.parent)->name, target);
  target_name->setObjectName(QStringLiteral("S11-05-target"));
  tl->addWidget(target_name);
  auto* target_note = health::mutedLabel(plan.parent.isEmpty() ? QStringLiteral("카메라는 미배치로") : QStringLiteral("(상위 지역)"), target);
  target_note->setFont(ui::uiFont(m::kTextSm));
  tl->addWidget(target_note);
  tl->addStretch(1);
  add(QStringLiteral("옮길 곳"), target);
  auto* rules = new QLabel(body);
  rules->setObjectName(QStringLiteral("S11-05-rules"));
  if (roles_status_ == 200) {
    const int n = ruleCount(roles_, "region", region_);
    rules->setText(n > 0 ? QStringLiteral("⚠ %1개 함께 삭제").arg(n) : QStringLiteral("없음"));
    health::setTone(rules, n > 0 ? Tone::Warn : Tone::Muted);
  } else {
    rules->setText(QStringLiteral("확인 못 함 · role.manage 필요"));
    health::setTone(rules, Tone::Muted);
  }
  add(QStringLiteral("권한 규칙"), rules);
  auto* people = new QWidget(body);
  auto* pl = hbox(people);
  pl->setSpacing(m::kSpaceXs);
  auto* lose = new QLabel(QStringLiteral("계산 중…"), people);
  lose->setObjectName(QStringLiteral("S11-05-lose"));
  health::setTone(lose, Tone::Muted);
  auto* sep = health::mutedLabel(QStringLiteral("·"), people);
  auto* gain = health::mutedLabel(QString(), people);
  gain->setObjectName(QStringLiteral("S11-05-gain"));
  sep->hide();
  gain->hide();
  pl->addWidget(lose);
  pl->addWidget(sep);
  pl->addWidget(gain);
  pl->addStretch(1);
  add(QStringLiteral("볼 수 있는 사람"), people);
  auto* map = health::mutedLabel(!maps_supported_         ? QStringLiteral("서버 준비 중")
                                 : r->map_name.isEmpty() ? QStringLiteral("없음")
                                                         : QStringLiteral("연결 해제 · 파일은 보관"),
                                 body);
  map->setObjectName(QStringLiteral("S11-05-map"));
  add(QStringLiteral("평면도"), map);
  // 공통 규칙 위험 동작 — 사유(감사 기록) + 2차 확인(아래 체크)
  auto* reason = new QLineEdit(body);
  reason->setObjectName(QStringLiteral("S11-05-reason"));
  reason->setAccessibleName(QStringLiteral("삭제 사유"));
  reason->setPlaceholderText(QStringLiteral("감사 기록에 남습니다"));
  add(QStringLiteral("사유"), reason);
  bc->addLayout(kv);
  auto* confirm = new QCheckBox(QStringLiteral("되돌릴 수 없음을 확인했습니다"), body);
  confirm->setObjectName(QStringLiteral("S11-05-ok"));
  bc->addSpacing(m::kSpaceXs);
  bc->addWidget(confirm);
  col->addWidget(body);

  auto* foot = new QFrame(dlg);
  foot->setProperty("dfoot", true);
  auto* fl = new QHBoxLayout(foot);
  fl->setContentsMargins(14, 12, 14, 12);
  fl->setSpacing(m::kSpaceMd);
  fl->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), foot);
  cancel->setObjectName(QStringLiteral("S11-05-cancel"));
  cancel->setDefault(true);  // 위험 확인의 기본 버튼 = 취소(Enter 로 지워지지 않게)
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  fl->addWidget(cancel);
  auto* execute = ui::kit::primaryButton(has_inside ? QStringLiteral("옮기고 삭제") : QStringLiteral("삭제"), foot);
  execute->setObjectName(QStringLiteral("S11-05-execute"));
  execute->setProperty("kind", QStringLiteral("danger"));
  execute->setAutoDefault(false);
  connect(execute, &QPushButton::clicked, dlg, &QDialog::accept);
  fl->addWidget(execute);
  col->addWidget(foot);
  auto sync = [execute, confirm, reason] {
    const bool has_reason = !reason->text().trimmed().isEmpty();
    execute->setEnabled(confirm->isChecked() && has_reason);
    execute->setToolTip(!confirm->isChecked() ? QStringLiteral("확인란을 먼저 체크하세요")
                        : !has_reason        ? QStringLiteral("사유를 적으세요 — 감사 기록에 남습니다")
                                             : QString());
  };
  connect(confirm, &QCheckBox::toggled, dlg, sync);
  connect(reason, &QLineEdit::textChanged, dlg, sync);
  sync();

  fetchPreview(kRegions + QLatin1Char('/') + region_ + QStringLiteral("/access-preview"), dlg,
               [lose, sep, gain](PreviewState st, const AccessPreview& pv, const QString&) {
                 if (st != PreviewState::Ready) {
                   lose->setText(st == PreviewState::Pending ? QStringLiteral("서버 준비 중") : QStringLiteral("확인 못 함"));
                   return;
                 }
                 lose->setText(QStringLiteral("− %1").arg(pv.lose_count));
                 health::setTone(lose, pv.lose_count == 0 ? Tone::Muted : Tone::Bad);
                 gain->setText(QStringLiteral("+ %1").arg(pv.gain_count));
                 health::setTone(gain, pv.gain_count == 0 ? Tone::Muted : Tone::Ok);
                 sep->show();
                 gain->show();
               });

  cancel->setFocus();
  const QString name = r->name, parent = plan.parent;
  const QList<Op> ops = plan.ops;
  const QString label = regionLabel(region_);
  connect(dlg, &QDialog::accepted, this, [this, ops, name, parent, reason, label] {
    QList<Op> send = ops;
    send.last().body = json{{"reason", ss(reason->text().trimmed())}};  // DELETE 본문 — 서버가 감사에 남긴다
    // 상위 지역은 모두 성공했을 때만 고른다(캔버스 confirmDelete sel = 상위). 일부만 되면 지역이 남아 그대로 고른다.
    QPointer<RegionGroupPage> self(this);
    run(send, QStringLiteral("지역 삭제 · %1").arg(name),
        [self, parent](const json&) {
          if (self) self->select_after_region_ = parent;
        },
        QStringLiteral("지역 삭제 · %1").arg(label));
  });
  dlg->open();
  return dlg;
}

void RegionGroupPage::setRegionType(const QString& id, const QString& code) {
  const Region* r = index_.find(id);
  if (!r || !types_supported_ || !canEditRegions() || regionTypeCode(r->type) == code) return;
  if (busy_ || switching_) return refreshDetail();
  run({Op{"PUT", kRegions + QLatin1Char('/') + id, json{{"type", code.isEmpty() ? json(nullptr) : json(ss(code))}}}},
      QStringLiteral("%1 → 유형 %2").arg(r->name, code.isEmpty() ? QStringLiteral("없음") : regionTypeLabel(code)));
}

void RegionGroupPage::acceptSuggestion(const QString& camera_id) {
  const Camera* c = camera(camera_id);
  if (!c || !canMoveCameras() || index_.find(c->region) || !index_.find(c->suggested_region)) return;
  run({Op{"PUT", kCameras + QLatin1Char('/') + camera_id, json{{"region_id", ss(c->suggested_region)}}}},
      QStringLiteral("%1 → %2").arg(c->name, regionName(c->suggested_region)), {},
      QStringLiteral("%1 → %2").arg(c->name, regionLabel(c->suggested_region)));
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
  if (n.isEmpty() || !canEditGroups() || busy_ || switching_) {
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

void RegionGroupPage::nestGroup(const QString& id, const QString& parent, const QString& before) {
  const Group* g = group(id);
  if (!g || !canEditGroups()) return;
  const bool reparent = groupParent(groups_, id) != parent;
  if (reparent && !groups_nested_) return;
  const Group* p = group(parent);
  run(moveGroupOps(groups_, id, parent, before),
      reparent ? QStringLiteral("%1 → %2").arg(g->name, p ? p->name : QStringLiteral("최상위")) : QStringLiteral("%1 순서").arg(g->name));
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
  if (!g || !canEditGroups() || busy_ || switching_) return nullptr;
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
  if (!g || !canEditGroups() || busy_ || switching_) return nullptr;
  QStringList lines;
  lines << QStringLiteral("카메라 %1대의 이 그룹 배정이 풀립니다 — 지역 배치와 녹화는 그대로입니다.").arg(g->members.size());
  const int subs = int(groupChildren(groups_, g->id).size());
  if (subs > 0) lines << QStringLiteral("하위 그룹 %1개는 최상위로 올립니다.").arg(subs);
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
    run(deleteGroupOps(groups_, id), QStringLiteral("그룹 삭제 · %1").arg(name));
  });
  dlg->open();
  return dlg;
}

// ---------------------------------------------------------------- 키(맥락 메뉴의 주요 동작)

bool RegionGroupPage::eventFilter(QObject* watched, QEvent* event) {
  if (event->type() != QEvent::KeyPress || !loaded_) return QWidget::eventFilter(watched, event);
  auto* tree = qobject_cast<DropTree*>(watched);
  if (!tree || (tree != region_tree_ && tree != group_tree_ && tree != unassigned_)) return QWidget::eventFilter(watched, event);
  const auto* key = static_cast<QKeyEvent*>(event);
  const bool enter = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
  const bool ctrl = key->modifiers() & Qt::ControlModifier;
  const bool del = key->key() == Qt::Key_Delete && !(key->modifiers() & ~Qt::KeypadModifier);
  if (!enter && !del) return QWidget::eventFilter(watched, event);
  QTreeWidgetItem* it = tree->currentItem();
  const QChar kind = it ? it->data(0, kKindRole).toChar() : QChar();
  const QString id = it ? it->data(0, kIdRole).toString() : QString();
  if (tree == region_tree_) {
    if (del && kind == QLatin1Char('r')) return askDeleteRegion(), true;
    if (enter && ctrl && kind == QLatin1Char('c')) return askMoveCamera(id, QString(), true), true;
  } else if (tree == group_tree_) {
    QTreeWidgetItem* g = !it ? nullptr : kind == QLatin1Char('g') ? it : it->parent();
    if (g) selectGroup(g->data(0, kIdRole).toString());
    if (del && kind == QLatin1Char('g')) return askDeleteGroup(), true;
    if (del && kind == QLatin1Char('c') && g) return removeFromGroup(group_, id), true;
    if (enter && ctrl && g) return askGroupMembers(), true;
  } else if (kind == QLatin1Char('c')) {
    if (enter && ctrl) return askMoveCamera(id, region_), true;  // 고른 지역에 배치
    if (enter) return acceptSuggestion(id), true;                // 제안대로
  }
  return QWidget::eventFilter(watched, event);
}

// ---------------------------------------------------------------- 맥락 메뉴(끌기 · 바닥 버튼 대신)

QMenu* RegionGroupPage::contextMenu(DropTree* tree, QTreeWidgetItem* item) {
  if (!tree || !loaded_) return nullptr;
  const QChar kind = item ? item->data(0, kKindRole).toChar() : QChar();
  const QString id = item ? item->data(0, kIdRole).toString() : QString();
  if (kind == QLatin1Char('p')) return nullptr;
  auto* menu = new QMenu(this);
  menu->setObjectName(QStringLiteral("S11-menu"));
  menu->setAttribute(Qt::WA_DeleteOnClose);
  menu->setToolTipsVisible(true);
  const bool free = !busy_ && !switching_;
  // 권한이 없으면 꺼짐 + "권한: … 필요"(공통 규칙), 보내는 중 · 전환 중이면 꺼짐
  auto add = [&](const QString& name, const QString& text, bool perm_ok, const QString& perm, std::function<void()> fn,
                 bool extra = true, const QString& why = QString()) {
    QAction* a = menu->addAction(text);
    a->setObjectName(name);
    a->setEnabled(perm_ok && free && extra);
    a->setToolTip(!perm_ok ? ui::kit::permissionTooltip(perm) : extra ? QString() : why);
    connect(a, &QAction::triggered, this, std::move(fn));
  };
  // 메뉴를 고른 뒤 트리가 다시 그려졌을 수 있다 — 항목은 종류 · id 로 다시 찾는다
  auto edit = [this, tree, kind, id] {
    if (QTreeWidgetItem* it = tree->findItem(kind, id)) tree->editItem(it, 0);
  };
  if (tree == region_tree_) {
    if (kind == QLatin1Char('r')) {
      selectRegion(id);
      add(QStringLiteral("S11-menu-add-region"), QStringLiteral("하위 지역 추가"), canEditRegions(), kRegionManage, [this] { addRegion(); });
      add(QStringLiteral("S11-menu-rename"), QStringLiteral("이름 바꾸기\tF2"), canEditRegions(), kRegionManage, edit);
      add(QStringLiteral("S11-menu-delete-region"), QStringLiteral("지역 삭제…\tDelete"), canEditRegions(), kRegionManage,
          [this] { askDeleteRegion(); });
    } else if (kind == QLatin1Char('c')) {
      add(QStringLiteral("S11-menu-move"), QStringLiteral("다른 지역으로…\tCtrl+Enter"), canMoveCameras(), kCameraManage,
          [this, id] { askMoveCamera(id, QString(), true); });
    } else {
      add(QStringLiteral("S11-menu-add-region"), QStringLiteral("지역 추가"), canEditRegions(), kRegionManage, [this] { addRegion(); });
    }
  } else if (tree == group_tree_) {
    QTreeWidgetItem* g = !item ? nullptr : kind == QLatin1Char('g') ? item : item->parent();
    const QString gid = g ? g->data(0, kIdRole).toString() : QString();
    if (!gid.isEmpty()) {
      selectGroup(gid);
      add(QStringLiteral("S11-menu-members"), QStringLiteral("카메라 배정…\tCtrl+Enter"), canEditGroups(), kGroupManage, [this] { askGroupMembers(); });
      if (kind == QLatin1Char('c'))
        add(QStringLiteral("S11-menu-remove"), QStringLiteral("그룹에서 빼기\tDelete"), canEditGroups(), kGroupManage,
            [this, gid, id] { removeFromGroup(gid, id); });
      if (kind == QLatin1Char('g')) {
        add(QStringLiteral("S11-menu-rename"), QStringLiteral("이름 바꾸기\tF2"), canEditGroups(), kGroupManage, edit);
        add(QStringLiteral("S11-menu-delete-group"), QStringLiteral("그룹 삭제…\tDelete"), canEditGroups(), kGroupManage,
            [this] { askDeleteGroup(); });
      }
    } else {
      add(QStringLiteral("S11-menu-add-group"), QStringLiteral("그룹 추가"), canEditGroups(), kGroupManage, [this] { addGroup(); });
    }
  } else if (tree == unassigned_ && kind == QLatin1Char('c')) {
    filling_ = true;
    unassigned_->setCurrentItem(item);
    filling_ = false;
    add(QStringLiteral("S11-menu-assign"),
        index_.find(region_) ? QStringLiteral("%1에 배치…\tCtrl+Enter").arg(regionName(region_)) : QStringLiteral("고른 지역에 배치…"),
        canMoveCameras(), kCameraManage, [this, id] { askMoveCamera(id, region_); }, index_.find(region_) != nullptr,
        QStringLiteral("지역 트리에서 지역을 먼저 고릅니다"));
    const Camera* c = camera(id);
    if (c && index_.find(c->suggested_region))
      add(QStringLiteral("S11-menu-suggest"), QStringLiteral("제안대로 · %1\tEnter").arg(regionName(c->suggested_region)), canMoveCameras(),
          kCameraManage, [this, id] { acceptSuggestion(id); });
  }
  if (menu->actions().isEmpty()) {
    delete menu;
    return nullptr;
  }
  return menu;
}

void WizardEntry::onIntent(const QString& id, const QVariantMap& args) {
  if (id == QLatin1String("settings.open") && args.value(QStringLiteral("page")).toString() == QLatin1String("region_group") && open_)
    open_();
}

}  // namespace nvr::client::screens::region_group
