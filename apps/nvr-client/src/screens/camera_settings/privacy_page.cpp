#include "screens/camera_settings/privacy_page.h"

#include <algorithm>
#include <tuple>
#include <utility>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeySequence>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QShortcut>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "gridview/live_source.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/camera_settings/mask_canvas.h"
#include "screens/camera_settings/settings_widgets.h"
#include "ui/help_button.h"
#include "ui/kit/buttons.h"
#include "ui/kit/danger_confirm.h"
#include "ui/kit/require_permission.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/kit/toolbar.h"
#include "ui/metrics.h"
#include "ui/theme.h"
#include "video/video_widget.h"

namespace nvr::client::screens::camera_settings {

namespace m = ui::metrics;
using nlohmann::json;

namespace {

const QString kCameras = QStringLiteral("/api/v1/cameras");
const QString kManage = QStringLiteral("camera.manage");
constexpr int kSideWidth = 340;

json field(const json& j, const char* key) { return j.is_object() && j.contains(key) ? j.at(key) : json(); }
QString jstr(const json& j, const char* key) {
  const json v = field(j, key);
  return v.is_string() ? qs(v.get<std::string>()) : QString();
}

QString failReason(const net::ApiResult& r) {
  if (r.error.http_status == 0) return QStringLiteral("서버 응답 없음");
  if (r.error.http_status == 403) return QStringLiteral("권한 없음 · camera.manage 필요");
  return r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status) : r.error.message;
}

QFrame* sideSection(const QString& name, QWidget* parent) {
  auto* f = new QFrame(parent);
  f->setObjectName(name);
  f->setProperty("section", true);
  auto* col = new QVBoxLayout(f);
  col->setContentsMargins(m::kSpaceLg + 2, m::kSpaceLg, m::kSpaceLg + 2, m::kSpaceLg);
  col->setSpacing(m::kSpaceMd);
  return f;
}

QHBoxLayout* sectionHead(QFrame* section, const QString& title, const QString& help_title, const QString& body,
                         const QString& detail) {
  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceMd);
  auto* t = new QLabel(title, section);
  t->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  row->addWidget(t);
  row->addStretch(1);
  row->addWidget(new ui::HelpButton(help_title, body, detail, section));
  qobject_cast<QVBoxLayout*>(section->layout())->addLayout(row);
  return row;
}

}  // namespace

// ---------------------------------------------------------------- 영상 판

// 영상(있으면)과 마스크 편집을 같은 사각형(녹화 해상도 비율)에 겹쳐 둔다 — 마스크 좌표가 영상 기준이 되게.
class VideoStage : public QWidget {
 public:
  explicit VideoStage(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("S22-01-stage"));
    setMinimumHeight(420);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    video_ = new video::VideoWidget(this);
    video_->setObjectName(QStringLiteral("S22-01-video"));
    video_->hide();
    canvas_ = new MaskCanvas(this);
    canvas_->raise();
    label_ = new QLabel(this);
    label_->setObjectName(QStringLiteral("S22-01-resolution"));
    QFont f = ui::uiFont(m::kTextXs);
    ui::setTabularNumbers(f);
    label_->setFont(f);
    QPalette pal = label_->palette();
    pal.setColor(QPalette::WindowText, ui::videoColor(u"vtx"));
    label_->setPalette(pal);
    label_->setAttribute(Qt::WA_TransparentForMouseEvents);
  }

  MaskCanvas* canvas() const { return canvas_; }
  video::VideoWidget* video() const { return video_; }
  void setAspect(QSize size) {
    aspect_ = size.isValid() && !size.isEmpty() ? size : QSize(16, 9);
    relayout();
  }
  void setLabel(const QString& text) {
    label_->setText(text);
    label_->adjustSize();
    relayout();
  }
  void setPlaceholder(const QString& text) {
    placeholder_ = text;
    update();
  }
  QRect videoRect() const {
    const QSize s = aspect_.scaled(size(), Qt::KeepAspectRatio);
    return QRect(QPoint((width() - s.width()) / 2, (height() - s.height()) / 2), s);
  }

 protected:
  void resizeEvent(QResizeEvent*) override { relayout(); }
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.fillRect(rect(), ui::videoColor(u"vbg"));
    if (!video_->pipeline() && !placeholder_.isEmpty()) {
      p.setPen(ui::videoColor(u"vtx3"));
      p.setFont(ui::uiFont(m::kTextSm));
      p.drawText(videoRect(), Qt::AlignCenter, placeholder_);
    }
  }

 private:
  void relayout() {
    const QRect r = videoRect();
    video_->setGeometry(r);
    canvas_->setGeometry(r);
    label_->move(r.left() + m::kSpaceMd, r.bottom() - label_->height() - m::kSpaceSm);
    label_->raise();
  }

  video::VideoWidget* video_;
  MaskCanvas* canvas_;
  QLabel* label_;
  QSize aspect_{16, 9};
  QString placeholder_;
};

// ---------------------------------------------------------------- 화면

PrivacyPage::PrivacyPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S22"));
  ui::kit::setThemedStyle(this, settingsStyle() + QStringLiteral(" #S22-side { background: {{pn}}; border-left: 1px solid {{ln}}; }"
                                                                 " QFrame[section=\"true\"] { border: none; border-bottom: 1px solid {{ln}}; }"
                                                                 " #S22-01-list { background: transparent; border: none; }"));
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar());
  col->addWidget(buildPending());
  auto* body = new QWidget;
  auto* split = new QHBoxLayout(body);
  split->setContentsMargins(0, 0, 0, 0);
  split->setSpacing(0);
  split->addWidget(buildMain(body), 1);
  split->addWidget(buildSide(body));
  state_ = new ui::kit::ScreenState(body, this);
  state_->setObjectName(QStringLiteral("S22-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, [this] {
    camera_.isEmpty() ? refreshCameras() : loadCamera(camera_);
  });
  connect(state_, &ui::kit::ScreenState::actionRequested, this, [this] { emit intentRequested(QStringLiteral("camera.add"), {}); });
  col->addWidget(state_, 1);

  auto* save_key = new QShortcut(QKeySequence::Save, this);
  save_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(save_key, &QShortcut::activated, this, &PrivacyPage::save);
  auto* undo_key = new QShortcut(QKeySequence::Undo, this);
  undo_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(undo_key, &QShortcut::activated, this, &PrivacyPage::revert);
  refreshState();
}

PrivacyPage::~PrivacyPage() { closeLive(); }

QWidget* PrivacyPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S22-head"));
  auto* path = new QLabel(QStringLiteral("설정 › 카메라 ›"), bar);
  path->setProperty("muted", true);
  bar->addWidget(path);
  camera_box_ = new QComboBox(bar);
  camera_box_->setObjectName(QStringLiteral("S22-camera"));
  camera_box_->setAccessibleName(QStringLiteral("카메라"));
  camera_box_->setMinimumWidth(180);
  bar->addWidget(camera_box_);
  connect(camera_box_, &QComboBox::activated, this, [this] { setCamera(camera_box_->currentData().toString()); });
  auto* title = new QLabel(QStringLiteral("› PTZ · 마스킹"), bar);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  bar->addWidget(title);
  bar->addStretch();
  status_ = chipLabel(QStringLiteral("S22-status"), bar);
  bar->addWidget(status_);
  revert_ = ui::kit::ghostButton(QStringLiteral("되돌리기"), bar);
  revert_->setObjectName(QStringLiteral("S22-revert"));
  revert_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("되돌리기"), QKeySequence::Undo));
  connect(revert_, &QPushButton::clicked, this, &PrivacyPage::revert);
  bar->addWidget(revert_);
  save_ = ui::kit::primaryButton(QStringLiteral("저장"), bar);
  save_->setObjectName(QStringLiteral("S22-save"));
  connect(save_, &QPushButton::clicked, this, &PrivacyPage::save);
  bar->addWidget(save_);
  bar->setHelp(QStringLiteral("프라이버시 마스킹 · PTZ 제한"),
               QStringLiteral("설치 목적 밖의 영역을 가리고, PTZ 가 비출 수 있는 범위를 제한합니다."),
               QStringLiteral("camera.manage 권한이 필요하며, 없으면 읽기 전용으로 보입니다. 바꾼 값은 저장해야 반영되고, 저장 실패 시 "
                              "변경은 화면에 남습니다. 저장 Ctrl+S · 되돌리기 Ctrl+Z."));
  return bar;
}

QWidget* PrivacyPage::buildPending() {
  auto* wrap = new QWidget(this);
  auto* col = new QVBoxLayout(wrap);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  pending_ = new QFrame(wrap);
  pending_->setObjectName(QStringLiteral("S22-pending"));
  pending_->setProperty("strip", QStringLiteral("warn"));
  pending_->setProperty("screenState", QStringLiteral("server_pending"));
  pending_->setAttribute(Qt::WA_StyledBackground);
  auto* row = new QHBoxLayout(pending_);
  row->setContentsMargins(m::kSpaceLg + 2, m::kSpaceMd, m::kSpaceLg + 2, m::kSpaceMd);
  row->setSpacing(m::kSpaceMd + 2);
  auto* head = new QLabel(QStringLiteral("▲ 서버 준비 중"), pending_);
  head->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  health::setTone(head, Tone::Warn);
  row->addWidget(head);
  auto* text = new QLabel(QStringLiteral("마스크 · PTZ 제한을 아직 서버에 저장할 수 없습니다 · 그린 영역은 이 화면에만 남습니다"), pending_);
  text->setObjectName(QStringLiteral("S22-pending-text"));
  row->addWidget(text);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("서버 준비 중"), QStringLiteral("이 서버의 카메라 정보에 마스크 · PTZ 제한 항목이 없습니다."),
      QStringLiteral("필요한 서버 항목: PUT /api/v1/cameras/{id} 의 privacy_masks(정규화 좌표 다각형 · 적용 범위 · 원본 입힘) · "
                     "ptz_limits(팬 · 틸트 범위 · 허용 프리셋 · 홈 복귀 초), 해상도 변경 감지(마스크 위치 재확인), UNMASK 권한 · "
                     "해제 기록. 서버가 이 항목을 돌려주기 시작하면 저장이 풀립니다."),
      pending_));
  row->addStretch(1);
  col->addWidget(pending_);
  pending_->hide();

  fail_band_ = new QFrame(wrap);
  fail_band_->setObjectName(QStringLiteral("S22-failed"));
  fail_band_->setProperty("strip", QStringLiteral("bad"));
  fail_band_->setAttribute(Qt::WA_StyledBackground);
  auto* frow = new QHBoxLayout(fail_band_);
  frow->setContentsMargins(m::kSpaceLg + 2, m::kSpaceMd, m::kSpaceLg + 2, m::kSpaceMd);
  frow->setSpacing(m::kSpaceMd + 2);
  auto* fhead = new QLabel(QStringLiteral("✕ 저장 실패"), fail_band_);
  fhead->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  health::setTone(fhead, Tone::Bad);
  frow->addWidget(fhead);
  fail_text_ = new QLabel(fail_band_);
  fail_text_->setObjectName(QStringLiteral("S22-failed-text"));
  frow->addWidget(fail_text_);
  frow->addStretch(1);
  auto* retry = ui::kit::primaryButton(QStringLiteral("다시 시도"), fail_band_);
  retry->setObjectName(QStringLiteral("S22-retry"));
  connect(retry, &QPushButton::clicked, this, &PrivacyPage::save);
  frow->addWidget(retry);
  auto* discard = ui::kit::ghostButton(QStringLiteral("버리기"), fail_band_);
  discard->setObjectName(QStringLiteral("S22-discard"));
  connect(discard, &QPushButton::clicked, this, &PrivacyPage::revert);
  frow->addWidget(discard);
  col->addWidget(fail_band_);
  fail_band_->hide();
  return wrap;
}

QWidget* PrivacyPage::buildMain(QWidget* parent) {
  auto* main = new QWidget(parent);
  auto* col = new QVBoxLayout(main);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg + 2, m::kSpaceXl, m::kSpaceLg + 2);
  col->setSpacing(m::kSpaceMd + 2);

  auto* head = new QHBoxLayout;
  head->setSpacing(m::kSpaceMd);
  auto* title = new QLabel(QStringLiteral("마스크 영역"), main);
  title->setObjectName(QStringLiteral("S22-01"));
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  head->addWidget(title);
  head->addStretch(1);
  tools_ = new QButtonGroup(main);
  const std::tuple<MaskCanvas::Tool, const char*, const char*, const char*> tools[] = {
      {MaskCanvas::Tool::Select, "선택", "select", "V"},
      {MaskCanvas::Tool::Rect, "사각형", "rect", "R"},
      {MaskCanvas::Tool::Polygon, "다각형", "poly", "P"}};
  for (const auto& [tool, label, id, key] : tools) {
    auto* b = health::segButton(QString::fromUtf8(label), QStringLiteral("S22-01-%1").arg(QLatin1String(id)), main);
    b->setToolTip(ui::kit::tooltipWithKey(QString::fromUtf8(label), QKeySequence(QString::fromLatin1(key))));
    tools_->addButton(b, static_cast<int>(tool));
    head->addWidget(b);
    editors_ << b;
    // 단축키는 편집 영역에 포커스가 있을 때만(입력 칸의 글자를 가로채지 않게)
    auto* sc = new QShortcut(QKeySequence(QString::fromLatin1(key)), main);
    sc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(sc, &QShortcut::activated, b, &QToolButton::click);
  }
  tools_->button(static_cast<int>(MaskCanvas::Tool::Select))->setChecked(true);
  delete_ = ui::kit::ghostButton(QStringLiteral("지우기"), main);
  delete_->setObjectName(QStringLiteral("S22-01-delete"));
  delete_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("고른 마스크 지우기"), QKeySequence(QKeySequence::Delete)));
  head->addWidget(delete_);
  editors_ << delete_;
  head->addWidget(new ui::HelpButton(
      QStringLiteral("마스크 영역"), QStringLiteral("영상 위에 사각형이나 다각형을 그려 가릴 곳을 정합니다."),
      QStringLiteral("사각형은 끌어 그리고, 끌지 않고 누르면 그 자리에 기본 크기로 놓입니다. 다각형은 점을 차례로 찍고 첫 점을 다시 "
                     "누르거나 두 번 눌러 닫습니다(Esc = 그리던 것 버림). Del 은 고른 마스크를 지우고, 저장 전까지 되돌리기로 살릴 수 "
                     "있습니다. 좌표는 영상 기준 비율이라 해상도가 바뀌어도 같은 자리를 가리킵니다."),
      main));
  col->addLayout(head);

  stage_ = new VideoStage(main);
  canvas_ = stage_->canvas();
  col->addWidget(stage_, 1);
  connect(tools_, &QButtonGroup::idClicked, this, [this](int t) { canvas_->setTool(static_cast<MaskCanvas::Tool>(t)); });
  connect(delete_, &QPushButton::clicked, this, [this] { canvas_->removeSelected(); });
  connect(canvas_, &MaskCanvas::masksChanged, this, [this] {
    draft_.masks = canvas_->masks();
    fail_reason_.clear();
    refreshList();
    refreshState();
  });
  // 목록 항목을 고를 때도 이 신호가 오므로 목록을 다시 만들지 않고 고른 표시만 맞춘다
  connect(canvas_, &MaskCanvas::selectionChanged, this, [this](const QString& id) {
    const QSignalBlocker block(mask_list_);
    for (int i = 0; i < mask_list_->count(); ++i)
      if (mask_list_->item(i)->data(Qt::UserRole).toString() == id) mask_list_->setCurrentRow(i);
    if (id.isEmpty()) mask_list_->clearSelection();
    refreshState();
  });

  // 적용 범위
  auto* scope = new Card(main);
  scope->setObjectName(QStringLiteral("S22-02"));
  cardHead(scope, QStringLiteral("적용 범위"), nullptr, QStringLiteral("적용 범위"),
           QStringLiteral("마스크를 어디에 입힐지 고릅니다. 라이브 · 재생은 화면에서 가리고, 원본 녹화는 그대로 둡니다."),
           QStringLiteral("MP4 내보내기는 기본이 재인코딩 없는 리먹스입니다. 마스크를 내보내기에 입히면 그 작업만 디코딩 · 재인코딩하므로 "
                          "시간이 더 걸리고 화질이 약간 떨어집니다. 마스크를 입히지 못하면 작업을 실패로 끝내고 가리지 않은 원본을 "
                          "내보내지 않습니다. 원본 녹화에 입히기는 카메라 쪽 마스킹이라 되돌릴 수 없어 확인 단계를 거칩니다."));
  auto* row = new QHBoxLayout;
  row->setSpacing(m::kSpaceXl + 2);
  auto check = [&](const QString& text, const QString& name, bool PrivacyDraft::*flag) {
    auto* c = new QCheckBox(text, scope);
    c->setObjectName(name);
    row->addWidget(c);
    editors_ << c;
    connect(c, &QCheckBox::toggled, this, [this, flag](bool on) {
      if (filling_) return;
      draft_.*flag = on;
      refreshState();
    });
    return c;
  };
  scope_live_ = check(QStringLiteral("라이브"), QStringLiteral("S22-02-live"), &PrivacyDraft::live);
  scope_playback_ = check(QStringLiteral("재생"), QStringLiteral("S22-02-playback"), &PrivacyDraft::playback);
  scope_export_ = check(QStringLiteral("내보내기 MP4"), QStringLiteral("S22-02-export"), &PrivacyDraft::exporting);
  export_warn_ = chipLabel(QStringLiteral("S22-02-export-warn"), scope);
  setChip(export_warn_, QStringLiteral("▲ 재인코딩 · 시간 · 화질 영향"), Tone::Warn);
  row->addWidget(export_warn_);
  row->addStretch(1);
  burn_ = ui::kit::secondaryButton(QStringLiteral("원본 녹화에 입히기…"), scope);
  burn_->setObjectName(QStringLiteral("S22-02-burn"));
  editors_ << burn_;
  connect(burn_, &QPushButton::clicked, this, [this] { askBurnIn(); });
  row->addWidget(burn_);
  burn_on_ = new QWidget(scope);
  auto* brow = new QHBoxLayout(burn_on_);
  brow->setContentsMargins(0, 0, 0, 0);
  brow->setSpacing(m::kSpaceMd);
  auto* chip = chipLabel(QStringLiteral("S22-02-burn-on"), burn_on_);
  setChip(chip, QStringLiteral("● 원본에 입힘 · 저장 시 적용"), Tone::Bad);
  brow->addWidget(chip);
  auto* cancel = ui::kit::ghostButton(QStringLiteral("취소"), burn_on_);
  cancel->setObjectName(QStringLiteral("S22-02-burn-cancel"));
  connect(cancel, &QPushButton::clicked, this, [this] {
    draft_.burn_in = base_draft_.burn_in;
    burn_reason_.clear();
    refreshState();
  });
  brow->addWidget(cancel);
  row->addWidget(burn_on_);
  scope->box()->addLayout(row);
  col->addWidget(scope);
  return main;
}

QWidget* PrivacyPage::buildSide(QWidget* parent) {
  auto* side = new QFrame(parent);
  side->setObjectName(QStringLiteral("S22-side"));
  side->setAttribute(Qt::WA_StyledBackground);
  side->setFixedWidth(kSideWidth);
  auto* col = new QVBoxLayout(side);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);

  // 마스크 목록
  auto* list = sideSection(QStringLiteral("S22-01-panel"), side);
  auto* lhead = new QHBoxLayout;
  auto* lt = new QLabel(QStringLiteral("마스크"), list);
  lt->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  lhead->addWidget(lt);
  mask_count_ = health::mutedLabel(QStringLiteral("0"), list);
  mask_count_->setObjectName(QStringLiteral("S22-01-count"));
  lhead->addWidget(mask_count_);
  lhead->addStretch(1);
  qobject_cast<QVBoxLayout*>(list->layout())->addLayout(lhead);
  mask_list_ = new QListWidget(list);
  mask_list_->setObjectName(QStringLiteral("S22-01-list"));
  mask_list_->setAccessibleName(QStringLiteral("마스크 목록"));
  mask_list_->setMaximumHeight(m::kRow * 5 + 4);
  list->layout()->addWidget(mask_list_);
  no_masks_ = health::mutedLabel(QStringLiteral("마스크 없음 · 도구로 그리기"), list);
  no_masks_->setObjectName(QStringLiteral("S22-01-empty"));
  list->layout()->addWidget(no_masks_);
  connect(mask_list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* it) {
    if (it) canvas_->select(it->data(Qt::UserRole).toString());
  });
  col->addWidget(list);

  // 마스크 해제 — 서버에 UNMASK 권한 · 해제 기록이 없다
  auto* unmask = sideSection(QStringLiteral("S22-03"), side);
  sectionHead(unmask, QStringLiteral("마스크 해제"), QStringLiteral("마스크 해제"),
              QStringLiteral("UNMASK 권한이 있는 사용자만 재생 화면에서 마스크를 잠시 걷을 수 있습니다."),
              QStringLiteral("누를 때마다 사유를 입력하고 감사 로그에 남습니다. 라이브에서는 기본으로 해제할 수 없고, 허용 스위치를 켤 "
                             "때만 가능합니다. 권한 부여는 역할 · 권한에서 합니다."));
  auto* unmask_state = new ui::kit::ScreenState(nullptr, unmask);
  unmask_state->setObjectName(QStringLiteral("S22-03-state"));
  unmask_state->showServerPending({QStringLiteral("UNMASK 권한(역할 · 권한)"), QStringLiteral("privacy_masks.live_unmask"),
                                   QStringLiteral("감사 security/unmask 기록")});
  unmask->layout()->addWidget(unmask_state);
  col->addWidget(unmask);

  col->addWidget(buildPtz(side));

  // 녹음 잠금
  auto* audio = sideSection(QStringLiteral("S22-05"), side);
  auto* arow = new QHBoxLayout;
  arow->setSpacing(m::kSpaceMd);
  auto* at = new QLabel(QStringLiteral("녹음"), audio);
  at->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  arow->addWidget(at);
  auto* lock = chipLabel(QStringLiteral("S22-05-lock"), audio);
  setChip(lock, QStringLiteral("잠김"), Tone::Warn);
  arow->addWidget(lock);
  arow->addStretch(1);
  auto* settings = ui::kit::ghostButton(QStringLiteral("카메라 설정"), audio);
  settings->setObjectName(QStringLiteral("S22-05-settings"));
  connect(settings, &QPushButton::clicked, this,
          [this] { emit intentRequested(QStringLiteral("settings.open"), {{QStringLiteral("page"), QStringLiteral("camera")}}); });
  arow->addWidget(settings);
  arow->addWidget(new ui::HelpButton(
      QStringLiteral("녹음 잠금"), QStringLiteral("공개된 장소의 영상정보처리기기는 녹음 기능을 쓸 수 없습니다."),
      QStringLiteral("개인정보보호법 제25조 제5항. 비공개 장소이거나 법적 근거가 있을 때만 시스템관리자가 사유와 함께 카메라 설정에서 "
                     "해제를 요청합니다."),
      audio));
  qobject_cast<QVBoxLayout*>(audio->layout())->addLayout(arow);
  audio->setProperty("section", false);
  col->addWidget(audio);
  col->addStretch(1);
  return side;
}

QWidget* PrivacyPage::buildPtz(QWidget* parent) {
  auto* sec = sideSection(QStringLiteral("S22-04"), parent);
  sectionHead(sec, QStringLiteral("PTZ 제한"), QStringLiteral("PTZ 제한"),
              QStringLiteral("설치 목적 밖을 비추지 않도록 팬 · 틸트 범위와 쓸 수 있는 프리셋을 묶습니다."),
              QStringLiteral("개인정보보호법 제25조: 설치 목적과 다른 목적으로 임의 조작하거나 다른 곳을 비추면 안 됩니다. 범위 밖 명령은 "
                             "서버가 거부하고, 모든 PTZ 명령(누가 · 어디로)을 감사 로그에 남깁니다. 조작이 없으면 정해진 시간 뒤 홈 "
                             "프리셋으로 돌아갑니다. 프리셋 목록은 기능 조사 결과입니다."));
  auto* content = new QWidget;
  auto* grid = new QGridLayout(content);
  grid->setContentsMargins(0, 0, 0, 0);
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceMd);
  auto range = [&](int r, const QString& label, const QString& name, int limit, QSpinBox** lo, QSpinBox** hi,
                   int PtzLimits::*lo_f, int PtzLimits::*hi_f) {
    grid->addWidget(fieldLabel(label, content), r, 0);
    auto* box = new QHBoxLayout;
    box->setSpacing(m::kSpaceSm);
    auto spin = [&](const QString& suffix, int PtzLimits::*f) {
      auto* s = new QSpinBox(content);
      s->setObjectName(name + suffix);
      s->setAccessibleName(label + (suffix == QLatin1String("-min") ? QStringLiteral(" 최소") : QStringLiteral(" 최대")));
      s->setRange(-limit, limit);
      s->setSuffix(QStringLiteral("°"));
      editors_ << s;
      connect(s, &QSpinBox::valueChanged, this, [this, f](int v) {
        if (filling_) return;
        ptz_.*f = v;
        refreshState();
      });
      return s;
    };
    *lo = spin(QStringLiteral("-min"), lo_f);
    *hi = spin(QStringLiteral("-max"), hi_f);
    box->addWidget(*lo);
    box->addWidget(health::mutedLabel(QStringLiteral("~"), content));
    box->addWidget(*hi);
    box->addStretch(1);
    grid->addLayout(box, r, 1);
  };
  range(0, QStringLiteral("팬"), QStringLiteral("S22-04-pan"), 180, &pan_min_, &pan_max_, &PtzLimits::pan_min, &PtzLimits::pan_max);
  range(1, QStringLiteral("틸트"), QStringLiteral("S22-04-tilt"), 90, &tilt_min_, &tilt_max_, &PtzLimits::tilt_min, &PtzLimits::tilt_max);
  grid->addWidget(fieldLabel(QStringLiteral("홈 복귀"), content), 2, 0);
  home_ = new QComboBox(content);
  home_->setObjectName(QStringLiteral("S22-04-home"));
  home_->setAccessibleName(QStringLiteral("홈 복귀"));
  home_->addItem(QStringLiteral("2분 뒤"), 120);
  home_->addItem(QStringLiteral("5분 뒤"), 300);
  home_->addItem(QStringLiteral("안 함"), 0);
  editors_ << home_;
  connect(home_, &QComboBox::currentIndexChanged, this, [this] {
    if (filling_) return;
    ptz_.home_return_s = home_->currentData().toInt();
    refreshState();
  });
  grid->addWidget(home_, 2, 1);
  grid->addWidget(fieldLabel(QStringLiteral("허용 프리셋"), content), 3, 0, Qt::AlignTop);
  presets_ = new QWidget(content);
  presets_->setObjectName(QStringLiteral("S22-04-presets"));
  presets_box_ = new QVBoxLayout(presets_);
  presets_box_->setContentsMargins(0, 0, 0, 0);
  presets_box_->setSpacing(m::kSpaceXs);
  grid->addWidget(presets_, 3, 1);
  grid->addWidget(fieldLabel(QStringLiteral("조작 기록"), content), 4, 0);
  auto* audit = new QLabel(QStringLiteral("✓ 켜짐 · 늘 기록"), content);
  health::setTone(audit, Tone::Ok);
  grid->addWidget(audit, 4, 1);
  grid->setColumnStretch(1, 1);
  ptz_state_ = new ui::kit::ScreenState(content, sec);
  ptz_state_->setObjectName(QStringLiteral("S22-04-state"));
  sec->layout()->addWidget(ptz_state_);
  return sec;
}

// ---------------------------------------------------------------- 불러오기

void PrivacyPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (!loaded_) refreshCameras();
  openLive();
}

void PrivacyPage::hideEvent(QHideEvent* event) {
  QWidget::hideEvent(event);
  // 보이지 않는 동안 카메라 세션을 붙잡지 않는다
  closeLive();
}

void PrivacyPage::refreshCameras() {
  if (!deps_.rest) return;
  loaded_ = true;
  if (camera_.isEmpty()) state_->showLoading();
  QPointer<PrivacyPage> self(this);
  deps_.rest->get(kCameras, [self](net::ApiResult r) {
    if (!self) return;
    if (!r.ok) return self->state_->showError(QStringLiteral("카메라 목록을 받지 못했습니다 — %1").arg(failReason(r)));
    self->cameras_ = r.body.is_array() ? r.body : json::array();
    {
      const QSignalBlocker block(self->camera_box_);
      self->camera_box_->clear();
      for (const json& c : self->cameras_) self->camera_box_->addItem(jstr(c, "name"), jstr(c, "id"));
    }
    if (self->cameras_.empty()) {
      self->camera_.clear();
      return self->state_->showEmpty(QStringLiteral("등록된 카메라가 없습니다"), QStringLiteral("카메라 추가 마법사로 등록합니다"),
                                     QStringLiteral("카메라 추가"));
    }
    const QString want = self->camera_;
    if (want.isEmpty() || self->camera_box_->findData(want) < 0) {
      self->camera_.clear();
      return self->setCamera(jstr(self->cameras_.front(), "id"));
    }
    self->camera_box_->setCurrentIndex(self->camera_box_->findData(want));
    if (!self->camera_json_.is_object()) self->loadCamera(want);
  });
}

void PrivacyPage::setCamera(const QString& id) {
  if (id.isEmpty() || (id != camera_ && (dirtyCount() > 0 || saving_))) {
    camera_box_->setCurrentIndex(camera_box_->findData(camera_));
    return;
  }
  if (camera_box_->findData(id) >= 0) camera_box_->setCurrentIndex(camera_box_->findData(id));
  if (id == camera_ && camera_json_.is_object()) return;
  if (!loaded_) {
    // 목록을 받기 전에 불렸으면 목록을 받은 뒤 이 카메라를 연다
    camera_ = id;
    return refreshCameras();
  }
  loadCamera(id);
}

void PrivacyPage::loadCamera(const QString& id) {
  if (!deps_.rest) return;
  const int gen = ++generation_;
  closeLive();
  camera_ = id;
  camera_json_ = json();
  fail_reason_.clear();
  burn_reason_.clear();
  state_->showLoading();
  refreshState();
  QPointer<PrivacyPage> self(this);
  deps_.rest->get(kCameras + QLatin1Char('/') + id, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    if (!r.ok || !r.body.is_object()) {
      if (r.status == 403) return self->state_->showNoPermission(kManage);
      return self->state_->showError(QStringLiteral("카메라 정보를 받지 못했습니다 — %1").arg(failReason(r)));
    }
    self->camera_json_ = r.body;
    self->base_draft_ = privacyFromJson(field(r.body, "privacy_masks"));
    self->base_ptz_ = ptzFromJson(field(r.body, "ptz_limits"));
    self->draft_ = self->base_draft_;
    self->ptz_ = self->base_ptz_;
    const json ptz = field(field(r.body, "capabilities"), "ptz");
    self->has_ptz_ = field(ptz, "supported").is_boolean() && ptz.at("supported").get<bool>();
    self->fillFields();
    self->state_->showReady();
    self->refreshState();
    if (self->isVisible()) self->openLive();
  });
}

void PrivacyPage::fillFields() {
  filling_ = true;
  canvas_->setMasks(draft_.masks);
  scope_live_->setChecked(draft_.live);
  scope_playback_->setChecked(draft_.playback);
  scope_export_->setChecked(draft_.exporting);
  pan_min_->setValue(ptz_.pan_min);
  pan_max_->setValue(ptz_.pan_max);
  tilt_min_->setValue(ptz_.tilt_min);
  tilt_max_->setValue(ptz_.tilt_max);
  if (home_->findData(ptz_.home_return_s) < 0) home_->addItem(QStringLiteral("%1초 뒤").arg(ptz_.home_return_s), ptz_.home_return_s);
  home_->setCurrentIndex(home_->findData(ptz_.home_return_s));
  fillPresets();
  // 영상 판 비율 · 해상도 = 녹화 프로파일
  const json* rec = findProfile(camera_json_, jstr(camera_json_, "record_profile"));
  const int w = rec && field(*rec, "width").is_number() ? rec->at("width").get<int>() : 0;
  const int h = rec && field(*rec, "height").is_number() ? rec->at("height").get<int>() : 0;
  stage_->setAspect(QSize(w, h));
  stage_->setLabel(w > 0 ? QStringLiteral("%1×%2 · 녹화 채널").arg(w).arg(h) : QStringLiteral("해상도 모름 · 기능 조사 필요"));
  filling_ = false;
  if (!has_ptz_) {
    ptz_state_->showEmpty(QStringLiteral("이 카메라는 PTZ 가 없습니다"), QStringLiteral("기능 조사 결과 PTZ 서비스가 없습니다"));
  } else {
    ptz_state_->showReady();
  }
  refreshList();
}

void PrivacyPage::fillPresets() {
  delete presets_->findChild<QWidget*>(QStringLiteral("S22-04-preset-list"), Qt::FindDirectChildrenOnly);
  auto* list = new QWidget(presets_);
  list->setObjectName(QStringLiteral("S22-04-preset-list"));
  auto* col = new QVBoxLayout(list);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(m::kSpaceXs);
  const json presets = field(field(field(camera_json_, "capabilities"), "ptz"), "presets");
  if (!presets.is_array() || presets.empty()) col->addWidget(health::mutedLabel(QStringLiteral("프리셋 없음"), list));
  for (const json& p : presets.is_array() ? presets : json::array()) {
    const QString token = jstr(p, "token");
    auto* c = new QCheckBox(QStringLiteral("%1 %2").arg(token, jstr(p, "name")).trimmed(), list);
    c->setObjectName(QStringLiteral("S22-04-preset-%1").arg(token));
    c->setChecked(!ptz_.restrict_presets || ptz_.presets.contains(token));
    c->setEnabled(!readOnly());
    connect(c, &QCheckBox::toggled, this, [this, list] {
      QStringList on;
      bool all = true;
      for (QCheckBox* b : list->findChildren<QCheckBox*>()) {
        const QString t = b->objectName().mid(QStringLiteral("S22-04-preset-").size());
        if (b->isChecked()) on << t;
        else all = false;
      }
      // 모두 켜면 제한 없음으로 되돌린다(나중에 생긴 프리셋도 허용)
      ptz_.restrict_presets = !all;
      ptz_.presets = all ? QStringList() : on;
      refreshState();
    });
    col->addWidget(c);
  }
  presets_box_->addWidget(list);
}

// ---------------------------------------------------------------- 상태

bool PrivacyPage::serverPending() const {
  if (!camera_json_.is_object()) return false;
  return !camera_json_.contains("privacy_masks") || (has_ptz_ && !camera_json_.contains("ptz_limits"));
}

int PrivacyPage::dirtyCount() const {
  if (!camera_json_.is_object()) return 0;
  const auto& a = draft_;
  const auto& b = base_draft_;
  return (a.masks != b.masks) + (a.live != b.live) + (a.playback != b.playback) + (a.exporting != b.exporting) +
         (a.burn_in != b.burn_in) + (has_ptz_ && ptz_ != base_ptz_);
}

bool PrivacyPage::readOnly() const { return deps_.session && !deps_.session->hasGlobalPermission(kManage); }

void PrivacyPage::refreshList() {
  const QSignalBlocker block(mask_list_);
  mask_list_->clear();
  for (const Mask& mk : draft_.masks) {
    auto* it = new QListWidgetItem(QStringLiteral("%1 · %2").arg(mk.name, maskKindName(mk.kind)), mask_list_);
    it->setData(Qt::UserRole, mk.id);
    it->setSizeHint(QSize(0, m::kRow));
    if (mk.id == canvas_->selected()) mask_list_->setCurrentItem(it);
  }
  mask_count_->setText(QString::number(draft_.masks.size()));
  no_masks_->setVisible(draft_.masks.empty());
  mask_list_->setVisible(!draft_.masks.empty());
  delete_->setEnabled(!canvas_->selected().isEmpty() && !readOnly());
}

void PrivacyPage::refreshState() {
  const bool have = camera_json_.is_object();
  const int dirty = dirtyCount();
  const bool ro = readOnly();
  const bool pending = serverPending();
  QString state;
  if (!have) {
    status_->hide();
  } else {
    status_->show();
    if (ro) setChip(status_, QStringLiteral("읽기 전용 · camera.manage 필요"), Tone::Muted), state = QStringLiteral("readonly");
    else if (saving_) setChip(status_, QStringLiteral("저장 중…"), Tone::Normal), state = QStringLiteral("saving");
    else if (!fail_reason_.isEmpty()) setChip(status_, QStringLiteral("✕ 저장 실패"), Tone::Bad), state = QStringLiteral("failed");
    else if (dirty > 0) setChip(status_, QStringLiteral("● 저장 안 됨 · %1").arg(dirty), Tone::Warn), state = QStringLiteral("dirty");
    else setChip(status_, QStringLiteral("✓ 저장됨"), Tone::Ok), state = QStringLiteral("saved");
  }
  status_->setProperty("saveState", state);
  pending_->setVisible(have && pending);
  fail_band_->setVisible(!fail_reason_.isEmpty());
  fail_text_->setText(QStringLiteral("%1 · 변경 %2개 유지").arg(fail_reason_).arg(dirty));
  save_->setEnabled(have && dirty > 0 && !ro && !saving_ && !pending);
  save_->setToolTip(pending ? QStringLiteral("서버 준비 중 — privacy_masks · ptz_limits")
                            : ro ? ui::kit::permissionTooltip(kManage) : ui::kit::tooltipWithKey(QStringLiteral("저장"), QKeySequence::Save));
  revert_->setEnabled(have && dirty > 0 && !saving_);
  camera_box_->setEnabled(dirty == 0 && !saving_);
  for (QWidget* w : editors_) w->setEnabled(have && !ro && !saving_);
  canvas_->setReadOnly(!have || ro || saving_);
  export_warn_->setVisible(draft_.exporting);
  burn_->setVisible(!draft_.burn_in);
  burn_on_->setVisible(draft_.burn_in);
  delete_->setEnabled(have && !canvas_->selected().isEmpty() && !ro && !saving_);
}

void PrivacyPage::revert() {
  if (saving_) return;
  draft_ = base_draft_;
  ptz_ = base_ptz_;
  fail_reason_.clear();
  burn_reason_.clear();
  fillFields();
  refreshState();
}

void PrivacyPage::save() {
  if (!deps_.rest || saving_ || readOnly() || serverPending() || dirtyCount() == 0) return;
  json body = {{"privacy_masks", privacyToJson(draft_)}};
  if (has_ptz_) body["ptz_limits"] = ptzToJson(ptz_);
  if (!burn_reason_.isEmpty()) body["reason"] = ss(burn_reason_);
  saving_ = true;
  fail_reason_.clear();
  refreshState();
  const int gen = generation_;
  QPointer<PrivacyPage> self(this);
  deps_.rest->put(kCameras + QLatin1Char('/') + camera_, body, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->saving_ = false;
    // 서버가 모르는 키는 조용히 버리고 200 을 준다 — 돌려준 카메라에 필드가 없으면 저장되지 않은 것이다
    if (r.ok && r.body.is_object() && !r.body.contains("privacy_masks")) {
      self->camera_json_ = r.body;
      self->fail_reason_ = QStringLiteral("서버 준비 중 · privacy_masks 를 저장하지 않았습니다");
      return self->refreshState();
    }
    if (!r.ok) {
      self->fail_reason_ = failReason(r);
      return self->refreshState();
    }
    self->camera_json_ = r.body;
    self->base_draft_ = privacyFromJson(field(r.body, "privacy_masks"));
    self->base_ptz_ = ptzFromJson(field(r.body, "ptz_limits"));
    self->draft_ = self->base_draft_;
    self->ptz_ = self->base_ptz_;
    self->burn_reason_.clear();
    self->fillFields();
    self->refreshState();
    emit self->notice(QStringLiteral("저장했습니다"));
  });
}

ui::kit::DangerConfirm* PrivacyPage::askBurnIn() {
  if (!camera_json_.is_object() || readOnly()) return nullptr;
  const QString name = jstr(camera_json_, "name");
  auto* dlg = new ui::kit::DangerConfirm(
      QStringLiteral("원본 녹화에 마스크 입히기"),
      QStringLiteral("✕ 되돌릴 수 없음 — 마스크 %1개 · 이후 녹화에서 이 영역은 영구히 가려집니다. 나중에 마스크를 지워도 그 사이 "
                     "녹화는 복구할 수 없고, 이미 저장된 녹화에는 소급되지 않습니다. 실제 반영은 저장을 누를 때입니다.")
          .arg(draft_.masks.size()),
      name.isEmpty() ? camera_ : name, QStringLiteral("원본에 입히기"), this);
  dlg->setObjectName(QStringLiteral("S22-02-burn-confirm"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  QPointer<PrivacyPage> self(this);
  connect(dlg, &QDialog::accepted, this, [self, dlg] {
    if (!self) return;
    self->burn_reason_ = dlg->reason();
    self->draft_.burn_in = true;
    self->refreshState();
  });
  dlg->open();
  return dlg;
}

// ---------------------------------------------------------------- 라이브

void PrivacyPage::openLive() {
  if (!deps_.live || live_ || camera_.isEmpty() || !camera_json_.is_object()) {
    stage_->setPlaceholder(deps_.live ? QString() : QStringLiteral("영상 없음"));
    return;
  }
  const QSize px = stage_->videoRect().size() * devicePixelRatioF();
  live_ = deps_.live->open(camera_, px, this);
  stage_->video()->setPipeline(live_ ? live_->pipeline() : nullptr);
  stage_->video()->setVisible(!live_.isNull());
  stage_->setPlaceholder(live_ ? QString() : QStringLiteral("영상을 열지 못했습니다"));
}

void PrivacyPage::closeLive() {
  if (!live_) return;
  stage_->video()->setPipeline(nullptr);
  stage_->video()->hide();
  if (deps_.live) deps_.live->close(live_);
  live_->deleteLater();
  live_ = nullptr;
}

}  // namespace nvr::client::screens::camera_settings
