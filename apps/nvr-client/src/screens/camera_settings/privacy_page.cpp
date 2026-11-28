#include "screens/camera_settings/privacy_page.h"

#include <algorithm>
#include <memory>
#include <tuple>
#include <utility>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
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
constexpr int kSideWidth = 320;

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

// "프리셋 1 정문 전경" — 기능 조사의 프리셋 이름(없으면 token 만)
QString presetText(const json& camera, const QString& token) {
  const json presets = field(field(field(camera, "capabilities"), "ptz"), "presets");
  for (const json& p : presets.is_array() ? presets : json::array())
    if (jstr(p, "token") == token) return QStringLiteral("프리셋 %1 %2").arg(token, jstr(p, "name")).trimmed();
  return QStringLiteral("프리셋 %1").arg(token);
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
  // ? 는 와이어프레임 .ch 처럼 제목 바로 뒤
  row->addWidget(new ui::HelpButton(help_title, body, detail, section));
  row->addStretch(1);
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
                                                                 " #S22-01-list { background: transparent; border: none; }"
                                                                 " #S22-01-list::item { border: 1px solid transparent; border-radius: 6px; }"
                                                                 " #S22-01-list::item:selected { background: {{sel}}; border-color: {{ac}}; }"
                                                                 " QFrame[maskSwatch=\"true\"] { border: 2px solid {{pu}}; border-radius: 2px;"
                                                                 "   background: transparent; }"));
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
  // 왼쪽 설정 메뉴(PTZ · 마스킹 고름) · 화면 상태 틀
  auto* row = new QHBoxLayout;
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(0);
  nav_ = new CameraNav(QStringLiteral("S22"), this);
  nav_->setCurrent(QStringLiteral("privacy"));
  nav_->setPending(QStringLiteral("video"), QStringLiteral("서버 준비 중 — 영상(Imaging) 설정 엔드포인트가 없습니다"));
  connect(nav_, &CameraNav::picked, this, &PrivacyPage::pickNav);
  row->addWidget(nav_);
  row->addWidget(state_, 1);
  col->addLayout(row, 1);

  auto* save_key = new QShortcut(QKeySequence::Save, this);
  save_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(save_key, &QShortcut::activated, this, &PrivacyPage::save);
  auto* undo_key = new QShortcut(QKeySequence::Undo, this);
  undo_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(undo_key, &QShortcut::activated, this, &PrivacyPage::revert);
  if (deps_.session) {
    switching_ = deps_.session->state() == net::SessionManager::State::Reconnecting;
    connect(deps_.session, &net::SessionManager::stateChanged, this,
            [this](net::SessionManager::State s) { setServerSwitching(s == net::SessionManager::State::Reconnecting); });
  }
  nav_->refreshLinks(deps_.can_open);
  refreshState();
}

PrivacyPage::~PrivacyPage() { closeLive(); }

void PrivacyPage::pickNav(const QString& id) {
  nav_->setCurrent(QStringLiteral("privacy"));
  if (id == QLatin1String("privacy")) return;
  if (id == QLatin1String("stream") || id == QLatin1String("sec") || id == QLatin1String("general"))
    return emit cameraSettingsRequested(camera_, id);
  // 등록되지 않은 화면의 항목은 비활성(refreshLinks)이라 여기까지 오지 않는다
  const auto [intent, args] = CameraNav::link(id, camera_);
  if (intent.isEmpty() || (deps_.can_open && !deps_.can_open(intent, args))) return;
  emit intentRequested(intent, args);
}

void PrivacyPage::setServerSwitching(bool on) {
  if (switching_ == on) return refreshState();
  switching_ = on;
  refreshState();
  // 전환이 끝났다 — 전환 중에 누른 저장을 다시 보낸다(공통 규칙 "변경 잠김 · 전환 뒤 다시 보냄")
  if (!on && resend_pending_) {
    resend_pending_ = false;
    save();
  }
}

void PrivacyPage::confirmResolution() {
  if (!draft_.reviewPending() || readOnly() || saving_) return;
  draft_.review_from.clear();
  draft_.review_to.clear();
  review_confirmed_ = true;
  fail_reason_.clear();
  refreshState();
}

QWidget* PrivacyPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S22-head"));
  auto* path = new QLabel(QStringLiteral("설정 › 카메라 ›"), bar);
  path->setProperty("muted", true);
  bar->addWidget(path);
  camera_box_ = new QComboBox(bar);
  camera_box_->setObjectName(QStringLiteral("S22-camera"));
  camera_box_->setAccessibleName(QStringLiteral("카메라"));
  camera_box_->setToolTip(QStringLiteral("카메라 바꾸기"));
  // 와이어프레임 경로의 카메라는 흐린 글자 — 테두리 없이 글자처럼, 누르면 카메라 목록
  camera_box_->setProperty("flat", true);
  camera_box_->setProperty("muted", true);
  camera_box_->setCursor(Qt::PointingHandCursor);
  // 카메라 목록은 페이지가 보인 뒤에 온다 — 기본(처음 보일 때 한 번)이면 빈 목록 폭에 머물러 이름이 잘린다(U-056 「rea」)
  camera_box_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
  bar->addWidget(camera_box_);
  connect(camera_box_, &QComboBox::activated, this, [this] { setCamera(camera_box_->currentData().toString()); });
  auto* sep = new QLabel(QStringLiteral("›"), bar);
  sep->setProperty("muted", true);
  bar->addWidget(sep);
  auto* title = new QLabel(QStringLiteral("PTZ · 마스킹"), bar);
  title->setObjectName(QStringLiteral("S22-title"));
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  bar->addWidget(title);
  bar->addWidget(new ui::HelpButton(
      QStringLiteral("S22 프라이버시 마스킹 · PTZ 제한"),
      QStringLiteral("설치 목적 밖의 영역을 가리고, PTZ 가 비출 수 있는 범위를 제한합니다."),
      QStringLiteral("camera.manage 권한이 필요하며, 없으면 읽기 전용으로 보입니다. 바꾼 값은 저장해야 반영되고, 저장 실패 시 "
                     "변경은 화면에 남습니다. 저장 Ctrl+S · 되돌리기 Ctrl+Z. 안내판 문구 · 운영 방침(설치 목적 · 장소 · 촬영 범위 · "
                     "보관 기간 · 담당자)도 카메라 · 지역에 기록해 보고서로 출력합니다."),
      bar));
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

  // S22-06 해상도 변경 재확인
  review_ = new QFrame(wrap);
  review_->setObjectName(QStringLiteral("S22-06"));
  review_->setProperty("strip", QStringLiteral("warn"));
  review_->setAttribute(Qt::WA_StyledBackground);
  review_->setAccessibleName(QStringLiteral("해상도 바뀜"));
  auto* rrow = new QHBoxLayout(review_);
  rrow->setContentsMargins(m::kSpaceLg + 2, m::kSpaceMd, m::kSpaceLg + 2, m::kSpaceMd);
  rrow->setSpacing(m::kSpaceMd + 2);
  auto* rhead = new QLabel(QStringLiteral("▲ 해상도 바뀜"), review_);
  rhead->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  health::setTone(rhead, Tone::Warn);
  rrow->addWidget(rhead);
  review_text_ = new QLabel(review_);
  review_text_->setObjectName(QStringLiteral("S22-06-text"));
  {
    QFont f = ui::uiFont(m::kTextBody);
    ui::setTabularNumbers(f);
    review_text_->setFont(f);
  }
  rrow->addWidget(review_text_);
  auto* rnote = new QLabel(QStringLiteral("마스크 위치 확인 전 · 내보내기 막힘"), review_);
  rrow->addWidget(rnote);
  rrow->addWidget(new ui::HelpButton(
      QStringLiteral("S22-06 해상도 변경 재확인"),
      QStringLiteral("녹화 해상도나 화각이 바뀌면 마스크가 원래 자리를 벗어날 수 있습니다. 위치를 확인할 때까지 이 카메라의 마스크 "
                     "내보내기를 막습니다."),
      QStringLiteral("펌웨어 업데이트 · 프로파일 변경 · 장치 교체(SB10) 때 서버가 해상도 차이를 감지해 이 상태로 바꿉니다"
                     "(privacy_masks.resolution_review). 라이브 · 재생 가림은 계속되며, 마스크 좌표는 영상 기준 비율이라 같은 비율이면 "
                     "비례로 옮겨진 자리에 보입니다. 확인은 저장할 때 반영되고 감사 로그에 남습니다."),
      review_));
  rrow->addStretch(1);
  auto* rconfirm = ui::kit::primaryButton(QStringLiteral("위치 확인 완료"), review_);
  rconfirm->setObjectName(QStringLiteral("S22-06-confirm"));
  connect(rconfirm, &QPushButton::clicked, this, &PrivacyPage::confirmResolution);
  editors_ << rconfirm;
  rrow->addWidget(rconfirm);
  col->addWidget(review_);
  review_->hide();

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
    b->setAccessibleName(b->toolTip());
    editors_ << b;
    // 단축키는 편집 영역에 포커스가 있을 때만(입력 칸의 글자를 가로채지 않게)
    auto* sc = new QShortcut(QKeySequence(QString::fromLatin1(key)), main);
    sc->setContext(Qt::WidgetWithChildrenShortcut);
    connect(sc, &QShortcut::activated, b, &QToolButton::click);
  }
  tools_->button(static_cast<int>(MaskCanvas::Tool::Select))->setChecked(true);
  head->addWidget(segFrame(tools_, main, QStringLiteral("그리기 도구")));
  // 지우기 = 고스트 아이콘 단추(접근 이름 · 툴팁)
  delete_ = new QToolButton(main);
  delete_->setObjectName(QStringLiteral("S22-01-delete"));
  delete_->setProperty("kind", QStringLiteral("ghost"));
  delete_->setAccessibleName(QStringLiteral("고른 마스크 지우기"));
  delete_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("고른 마스크 지우기"), QKeySequence(QKeySequence::Delete)));
  delete_->setAutoRaise(true);
  delete_->setFixedSize(30, 30);
  delete_->setIconSize(QSize(m::kIcon, m::kIcon));
  auto paintTrash = [this] { delete_->setIcon(glyphIcon(Glyph::Trash, ui::ThemeManager::instance().color(u"tx2"), m::kIcon)); };
  paintTrash();
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, delete_, paintTrash);
  editors_ << delete_;
  // 머리줄: 제목 · ? | 늘림 | 도구 · 지우기
  head->insertWidget(1, new ui::HelpButton(
      QStringLiteral("마스크 영역"), QStringLiteral("영상 위에 사각형이나 다각형을 그려 가릴 곳을 정합니다."),
      QStringLiteral("사각형은 끌어 그리고, 끌지 않고 누르면 그 자리에 기본 크기로 놓입니다. 다각형은 점을 차례로 찍고 첫 점을 다시 "
                     "누르거나 두 번 눌러 닫습니다(Esc = 그리던 것 버림). Del 은 고른 마스크를 지우고, 저장 전까지 되돌리기로 살릴 수 "
                     "있습니다. 좌표는 영상 기준 비율이라 해상도가 바뀌어도 같은 자리를 가리킵니다. PTZ 카메라는 마스크를 팬 · 틸트 · "
                     "줌 좌표에 고정하고, 카메라가 자체 마스킹을 지원하면 카메라에도 설정합니다."),
      main));
  head->addWidget(delete_);
  col->addLayout(head);

  stage_ = new VideoStage(main);
  canvas_ = stage_->canvas();
  col->addWidget(stage_, 1);
  connect(tools_, &QButtonGroup::idClicked, this, [this](int t) { canvas_->setTool(static_cast<MaskCanvas::Tool>(t)); });
  connect(delete_, &QToolButton::clicked, this, [this] { canvas_->removeSelected(); });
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
  row->setSpacing(m::kSpaceLg);
  auto check =[&](const QString& text, const QString& name, bool PrivacyDraft::*flag) {
    auto* item = new QHBoxLayout;
    item->setSpacing(m::kSpaceMd);
    auto* c = new SwitchButton(name, text, scope);
    item->addWidget(c);
    item->addWidget(new QLabel(text, scope));
    row->addLayout(item);
    editors_ << c;
    connect(c, &QAbstractButton::toggled, this, [this, flag](bool on) {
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
  // 원본에 입히기는 스위치 줄 오른쪽 끝(와이어프레임 .row 의 flex-grow 뒤)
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
  // 높이는 행 수만큼(refreshList) — 목록 아래에 빈 자리가 생기지 않게
  mask_list_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
  mask_list_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  list->layout()->addWidget(mask_list_);
  no_masks_ = health::mutedLabel(QStringLiteral("마스크 없음 · 도구로 그리기"), list);
  no_masks_->setObjectName(QStringLiteral("S22-01-empty"));
  list->layout()->addWidget(no_masks_);
  connect(mask_list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* it) {
    if (it) canvas_->select(it->data(Qt::UserRole).toString());
  });
  col->addWidget(list);

  // 마스크 해제(S22-03) — UNMASK 권한 · 라이브 해제 스위치(privacy_masks.live_unmask) · 최근 해제(GET /audit?action=unmask)
  auto* unmask = sideSection(QStringLiteral("S22-03"), side);
  sectionHead(unmask, QStringLiteral("마스크 해제"), QStringLiteral("S22-03 마스크 해제"),
              QStringLiteral("UNMASK 권한이 있는 사용자만 재생 화면에서 마스크를 잠시 걷을 수 있습니다."),
              QStringLiteral("누를 때마다 사유를 입력하고 감사 로그(S20)에 남습니다. 라이브에서는 기본으로 해제할 수 없고, 아래 스위치로 "
                             "허용할 때만 가능합니다. 권한 부여는 역할 · 권한(S12)에서 합니다."));
  auto* ugrid = new QGridLayout;
  ugrid->setHorizontalSpacing(m::kSpaceLg);
  ugrid->setVerticalSpacing(m::kSpaceMd);
  ugrid->addWidget(health::mutedLabel(QStringLiteral("권한"), unmask), 0, 0);
  roles_link_ = new QPushButton(QStringLiteral("UNMASK · 역할 · 권한"), unmask);
  roles_link_->setObjectName(QStringLiteral("S22-03-roles"));
  roles_link_->setProperty("link", true);
  roles_link_->setCursor(Qt::PointingHandCursor);
  connect(roles_link_, &QPushButton::clicked, this, [this] {
    const QVariantMap args{{QStringLiteral("page"), QStringLiteral("roles")}};
    if (deps_.can_open && !deps_.can_open(QStringLiteral("settings.open"), args)) return;
    emit intentRequested(QStringLiteral("settings.open"), args);
  });
  ugrid->addWidget(roles_link_, 0, 1, Qt::AlignLeft);
  ugrid->addWidget(health::mutedLabel(QStringLiteral("라이브 해제"), unmask), 1, 0);
  auto* lrow = new QHBoxLayout;
  lrow->setSpacing(m::kSpaceMd);
  live_unmask_ = new SwitchButton(QStringLiteral("S22-03-live"), QStringLiteral("라이브에서 해제 허용"), unmask);
  editors_ << live_unmask_;
  lrow->addWidget(live_unmask_);
  live_unmask_label_ = new QLabel(QStringLiteral("허용 안 함"), unmask);
  live_unmask_label_->setObjectName(QStringLiteral("S22-03-live-label"));
  lrow->addWidget(live_unmask_label_, 1);
  ugrid->addLayout(lrow, 1, 1);
  connect(live_unmask_, &QAbstractButton::toggled, this, [this](bool on) {
    if (filling_) return;
    draft_.live_unmask = on;
    refreshState();
  });
  ugrid->addWidget(health::mutedLabel(QStringLiteral("최근"), unmask), 2, 0);
  unmask_recent_ = new QLabel(QStringLiteral("—"), unmask);
  unmask_recent_->setObjectName(QStringLiteral("S22-03-recent"));
  {
    QFont f = ui::uiFont(m::kTextSm);
    ui::setTabularNumbers(f);
    unmask_recent_->setFont(f);
  }
  ugrid->addWidget(unmask_recent_, 2, 1);
  ugrid->setColumnStretch(1, 1);
  qobject_cast<QVBoxLayout*>(unmask->layout())->addLayout(ugrid);
  col->addWidget(unmask);

  col->addWidget(buildPtz(side));

  // 녹음 잠금
  auto* audio = sideSection(QStringLiteral("S22-05"), side);
  auto* arow = new QHBoxLayout;
  arow->setSpacing(m::kSpaceMd);
  auto* at = new QLabel(QStringLiteral("녹음"), audio);
  at->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  arow->addWidget(at);
  audio_lock_ = glyphChipLabel(QStringLiteral("S22-05-lock"), Glyph::Lock, audio);
  setChip(audio_lock_, QStringLiteral("잠김"), Tone::Warn);
  arow->addWidget(audio_lock_);
  arow->addStretch(1);
  auto* settings = ui::kit::ghostButton(QStringLiteral("카메라 설정"), audio);
  settings->setObjectName(QStringLiteral("S22-05-settings"));
  connect(settings, &QPushButton::clicked, this, [this] { emit cameraSettingsRequested(camera_, QStringLiteral("stream")); });
  // 와이어프레임 순서: 녹음 · 잠김 · ? | 늘림 | [카메라 설정]
  arow->insertWidget(2, new ui::HelpButton(
      QStringLiteral("S22-05 녹음 잠금"), QStringLiteral("공개된 장소의 영상정보처리기기는 녹음 기능을 쓸 수 없습니다."),
      QStringLiteral("개인정보보호법 제25조 제5항. 비공개 장소이거나 법적 근거가 있을 때만 시스템관리자가 사유와 함께 카메라 설정(S10-06)"
                     "에서 해제를 요청합니다."),
      audio));
  arow->addWidget(settings);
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
      // 와이어프레임: 화살표 없는 64px 글자 칸("-60" · "+75"), ° 는 칸 밖
      QSpinBox* s = degreeBox(name + suffix, limit, content);
      s->setAccessibleName(label + (suffix == QLatin1String("-min") ? QStringLiteral(" 최소") : QStringLiteral(" 최대")));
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
    box->addWidget(health::mutedLabel(QStringLiteral("°"), content));
    box->addStretch(1);
    grid->addLayout(box, r, 1);
  };
  range(0, QStringLiteral("팬"), QStringLiteral("S22-04-pan"), 180, &pan_min_, &pan_max_, &PtzLimits::pan_min, &PtzLimits::pan_max);
  range(1, QStringLiteral("틸트"), QStringLiteral("S22-04-tilt"), 90, &tilt_min_, &tilt_max_, &PtzLimits::tilt_min, &PtzLimits::tilt_max);
  grid->addWidget(fieldLabel(QStringLiteral("홈 복귀"), content), 2, 0);
  home_ = new QComboBox(content);
  home_->setObjectName(QStringLiteral("S22-04-home"));
  home_->setAccessibleName(QStringLiteral("홈 복귀"));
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
  auto* audit = new QLabel(QStringLiteral("✓ 켜짐"), content);
  audit->setObjectName(QStringLiteral("S22-04-audit"));
  audit->setToolTip(QStringLiteral("모든 PTZ 명령(누가 · 어디로)은 늘 감사 로그에 남습니다"));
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
  nav_->refreshLinks(deps_.can_open);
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
  resend_pending_ = false;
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
    self->review_confirmed_ = false;
    self->fillFields();
    self->state_->showReady();
    self->refreshState();
    self->loadUnmaskAudit();
    self->loadUnmaskHolders();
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
  {
    // 홈 복귀 — "2분 뒤 · 프리셋 1"(홈 프리셋 ptz_limits.home_preset 이 있을 때) · "5분 뒤 · …" · "안 함"
    home_->clear();
    QList<int> values = {120, 300, 0};
    if (!values.contains(ptz_.home_return_s)) values.insert(values.size() - 1, ptz_.home_return_s);
    const QString home = ptz_.home_preset.isEmpty() ? QString() : QStringLiteral(" · 프리셋 %1").arg(ptz_.home_preset);
    for (int v : values) {
      const QString when = v == 0 ? QStringLiteral("안 함")
                         : v % 60 == 0 ? QStringLiteral("%1분 뒤").arg(v / 60)
                                       : QStringLiteral("%1초 뒤").arg(v);
      home_->addItem(v == 0 ? when : when + home, v);
    }
    home_->setCurrentIndex(home_->findData(ptz_.home_return_s));
  }
  fillPresets();
  // 영상 판 비율 · 해상도 = 녹화 프로파일
  const json* rec = findProfile(camera_json_, jstr(camera_json_, "record_profile"));
  const int w = rec && field(*rec, "width").is_number() ? rec->at("width").get<int>() : 0;
  const int h = rec && field(*rec, "height").is_number() ? rec->at("height").get<int>() : 0;
  stage_->setAspect(QSize(w, h));
  live_unmask_->setChecked(draft_.live_unmask);
  {
    // 녹음(S22-05) = 카메라 audio_policy(R8.10). 없거나 disabled = 자물쇠 + 잠김
    const QString audio = jstr(camera_json_, "audio_policy");
    const bool locked = audio.isEmpty() || audio == QLatin1String("disabled");
    audio_lock_->setProperty("glyph", locked);
    ui::kit::repolish(audio_lock_);
    setChip(audio_lock_,
            locked ? QStringLiteral("잠김")
                   : audio == QLatin1String("live_only") ? QStringLiteral("▲ 청취만 허용") : QStringLiteral("▲ 녹음 · 청취 허용"),
            Tone::Warn);
    audio_lock_->setAccessibleName(QStringLiteral("녹음 %1").arg(audio_lock_->text()));
  }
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
  // 허용 프리셋 = 고를 수 있는 칩(켜짐 = 허용). 와이어프레임 flex-wrap 처럼 줄마다 왼쪽부터 채우고 두 개씩 줄을 바꾼다
  // (격자로 두면 첫 칸 너비가 가장 긴 칩에 맞춰져 둘째 칩이 멀리 밀린다)
  auto* col = new QVBoxLayout(list);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(m::kSpaceXs);
  const json presets = field(field(field(camera_json_, "capabilities"), "ptz"), "presets");
  if (!presets.is_array() || presets.empty()) col->addWidget(health::mutedLabel(QStringLiteral("프리셋 없음"), list));
  int n = 0;
  QHBoxLayout* line = nullptr;
  for (const json& p : presets.is_array() ? presets : json::array()) {
    const QString token = jstr(p, "token");
    auto* c = chipButton(QStringLiteral("%1 %2").arg(token, jstr(p, "name")).trimmed(), QStringLiteral("S22-04-preset-%1").arg(token), list);
    c->setAccessibleName(QStringLiteral("허용 프리셋 %1").arg(c->text()));
    c->setChecked(!ptz_.restrict_presets || ptz_.presets.contains(token));
    c->setEnabled(!readOnly());
    if (n % 2 == 0) {
      line = new QHBoxLayout;
      line->setSpacing(m::kSpaceXs);
      col->addLayout(line);
    }
    line->addWidget(c);
    ++n;
    connect(c, &QToolButton::toggled, this, [this, list] {
      QStringList on;
      bool all = true;
      for (QToolButton* b : list->findChildren<QToolButton*>()) {
        const QString t = b->objectName().mid(QStringLiteral("S22-04-preset-").size());
        if (b->isChecked()) on << t;
        else all = false;
      }
      // 모두 켜면 제한 없음으로 되돌린다(나중에 생긴 프리셋도 허용)
      ptz_.restrict_presets = !all;
      ptz_.presets = all ? QStringList() : on;
      refreshState();
    });
  }
  for (int i = 0; i < col->count(); ++i)
    if (auto* l = qobject_cast<QHBoxLayout*>(col->itemAt(i)->layout())) l->addStretch(1);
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
         (a.burn_in != b.burn_in) + (a.live_unmask != b.live_unmask) +
         (a.review_from != b.review_from || a.review_to != b.review_to) + (has_ptz_ && ptz_ != base_ptz_);
}

bool PrivacyPage::readOnly() const { return deps_.session && !deps_.session->hasGlobalPermission(kManage); }

void PrivacyPage::refreshList() {
  const QSignalBlocker block(mask_list_);
  mask_list_->clear();
  for (const Mask& mk : draft_.masks) {
    // 항목 글(접근 · 검색용)은 "이름 · 종류", 보이는 줄은 [□ 이름 ……… 종류]
    auto* it = new QListWidgetItem(mask_list_);
    it->setData(Qt::AccessibleTextRole, QStringLiteral("%1 · %2").arg(mk.name, maskKindName(mk.kind)));
    it->setToolTip(mk.name);
    it->setData(Qt::UserRole, mk.id);
    it->setSizeHint(QSize(0, m::kRow + 4));
    auto* row = new QWidget;
    row->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto* box = new QHBoxLayout(row);
    box->setContentsMargins(m::kSpaceMd, 0, m::kSpaceMd, 0);
    box->setSpacing(m::kSpaceMd);
    auto* sw = new QFrame(row);
    sw->setProperty("maskSwatch", true);
    sw->setFixedSize(10, 10);
    box->addWidget(sw);
    auto* name = new QLabel(mk.name, row);
    name->setFont(ui::uiFont(m::kTextSm + 1));
    box->addWidget(name, 1);
    auto* kind = health::mutedLabel(maskKindName(mk.kind), row);
    kind->setFont(ui::uiFont(m::kTextSm));
    box->addWidget(kind);
    mask_list_->setItemWidget(it, row);
    if (mk.id == canvas_->selected()) mask_list_->setCurrentItem(it);
  }
  {
    // 다섯 줄까지는 행 수만큼, 넘으면 다섯 줄 높이에서 스크롤
    const int rows = std::clamp(static_cast<int>(draft_.masks.size()), 1, 5);
    mask_list_->setFixedHeight(rows * (m::kRow + 4) + 2 * mask_list_->frameWidth());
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
  const bool locked = switching_;
  QString state;
  if (!have) {
    status_->hide();
  } else {
    status_->show();
    if (ro) setChip(status_, QStringLiteral("읽기 전용 · camera.manage 필요"), Tone::Muted), state = QStringLiteral("readonly");
    else if (saving_) setChip(status_, QStringLiteral("저장 중…"), Tone::Normal), state = QStringLiteral("saving");
    else if (!fail_reason_.isEmpty()) setChip(status_, QStringLiteral("✕ 저장 실패"), Tone::Bad), state = QStringLiteral("failed");
    else if (locked && resend_pending_)
      setChip(status_, QStringLiteral("● 저장 대기 · 전환 뒤 보냄"), Tone::Warn), state = QStringLiteral("queued");
    else if (locked) setChip(status_, QStringLiteral("● 저장 잠김 · 서버 전환 중"), Tone::Warn), state = QStringLiteral("locked");
    else if (dirty > 0) setChip(status_, QStringLiteral("● 저장 안 됨 · %1").arg(dirty), Tone::Warn), state = QStringLiteral("dirty");
    else setChip(status_, QStringLiteral("✓ 저장됨"), Tone::Ok), state = QStringLiteral("saved");
  }
  status_->setProperty("saveState", state);
  pending_->setVisible(have && pending);
  fail_band_->setVisible(!fail_reason_.isEmpty());
  fail_text_->setText(QStringLiteral("%1 · 변경 %2개 유지").arg(fail_reason_).arg(dirty));
  // 와이어프레임처럼 "✓ 저장됨" 에서도 저장 단추는 기본(파란) 모양 — 바꾼 것이 없으면 눌러도 아무 일 없다(save 가 무시)
  save_->setEnabled(have && !ro && !saving_ && !pending && !(locked && resend_pending_));
  save_->setToolTip(pending  ? QStringLiteral("서버 준비 중 — privacy_masks · ptz_limits")
                    : locked ? QStringLiteral("서버 전환 중 — 누르면 전환이 끝난 뒤 보냅니다")
                    : ro     ? ui::kit::permissionTooltip(kManage)
                             : ui::kit::tooltipWithKey(QStringLiteral("저장"), QKeySequence::Save));
  revert_->setEnabled(have && dirty > 0 && !saving_);
  camera_box_->setEnabled(dirty == 0 && !saving_ && !locked);
  fitFlatCombo(camera_box_);
  const bool editable = have && !ro && !saving_ && !locked;
  const QString lock_tip = locked ? QStringLiteral("서버 전환 중 · 변경 잠김") : ro ? ui::kit::permissionTooltip(kManage) : QString();
  for (QWidget* w : editors_) {
    w->setEnabled(editable);
    if (!w->property("baseTip").isValid()) w->setProperty("baseTip", w->toolTip());
    w->setToolTip(editable || lock_tip.isEmpty() ? w->property("baseTip").toString() : lock_tip);
  }
  canvas_->setReadOnly(!editable);
  for (QToolButton* chip : presets_->findChildren<QToolButton*>()) {
    chip->setEnabled(editable);
    chip->setToolTip(lock_tip);
  }
  {
    const QVariantMap roles{{QStringLiteral("page"), QStringLiteral("roles")}};
    const bool can = !deps_.can_open || deps_.can_open(QStringLiteral("settings.open"), roles);
    roles_link_->setEnabled(can);
    roles_link_->setText(unmask_holders_ >= 0 ? QStringLiteral("UNMASK · %1명").arg(unmask_holders_)
                                              : QStringLiteral("UNMASK · 역할 · 권한"));
    roles_link_->setToolTip(!can ? CameraNav::unavailableTip(QStringLiteral("settings.open"), roles)
                            : unmask_holders_ >= 0
                                ? QStringLiteral("이 카메라에 UNMASK 권한이 있는 사용자 %1명 — 역할 · 권한에서 줍니다").arg(unmask_holders_)
                                : QStringLiteral("역할 · 권한에서 UNMASK 권한을 줍니다"));
  }
  export_warn_->setVisible(draft_.exporting);
  burn_->setVisible(!draft_.burn_in);
  burn_on_->setVisible(draft_.burn_in);
  // S22-06 해상도 변경 재확인 띠 · 영상 판 해상도 표시
  review_->setVisible(have && draft_.reviewPending());
  review_text_->setText(QStringLiteral("%1 → %2").arg(draft_.review_from, draft_.review_to));
  {
    const json* rec = findProfile(camera_json_, jstr(camera_json_, "record_profile"));
    const int w = rec && field(*rec, "width").is_number() ? rec->at("width").get<int>() : 0;
    const int h = rec && field(*rec, "height").is_number() ? rec->at("height").get<int>() : 0;
    QString label = w > 0 ? QStringLiteral("%1×%2").arg(w).arg(h) : QStringLiteral("해상도 모름 · 기능 조사 필요");
    if (draft_.reviewPending() && !draft_.review_to.isEmpty()) label = draft_.review_to;
    if (review_confirmed_ && !draft_.reviewPending()) label += QStringLiteral(" · 확인됨");
    else if (!draft_.reviewPending() && w > 0) label += QStringLiteral(" · 녹화 채널");
    // PTZ 카메라: 마스크를 그린 프리셋(privacy_masks.preset) — "· 프리셋 1 정문 전경"
    if (has_ptz_ && !draft_.preset.isEmpty()) label += QStringLiteral(" · %1").arg(presetText(camera_json_, draft_.preset));
    stage_->setLabel(label);
  }
  live_unmask_label_->setText(draft_.live_unmask ? QStringLiteral("허용") : QStringLiteral("허용 안 함"));
  delete_->setEnabled(editable && !canvas_->selected().isEmpty());
}

void PrivacyPage::revert() {
  if (saving_) return;
  draft_ = base_draft_;
  ptz_ = base_ptz_;
  fail_reason_.clear();
  burn_reason_.clear();
  review_confirmed_ = false;
  resend_pending_ = false;
  fillFields();
  refreshState();
}

// 최근 해제 기록 — GET /audit?action=unmask&target=<카메라>&limit=1(audit.view). 없거나 못 보면 그 까닭을 짧게.
void PrivacyPage::loadUnmaskAudit() {
  unmask_recent_->setText(QStringLiteral("—"));
  if (!deps_.rest || camera_.isEmpty()) return;
  const int gen = generation_;
  QPointer<PrivacyPage> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/audit?action=unmask&target=%1&limit=1").arg(camera_), [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    if (r.status == 403) return self->unmask_recent_->setText(ui::kit::permissionTooltip(QStringLiteral("audit.view")));
    if (!r.ok || !r.body.is_array()) return self->unmask_recent_->setText(QStringLiteral("—"));
    const json* last = nullptr;
    for (const json& e : r.body)
      if (field(e, "ts_us").is_number() && (!last || e.at("ts_us").get<qint64>() > last->at("ts_us").get<qint64>())) last = &e;
    if (!last) return self->unmask_recent_->setText(QStringLiteral("기록 없음"));
    const QDateTime at = QDateTime::fromMSecsSinceEpoch(last->at("ts_us").get<qint64>() / 1000);
    self->unmask_recent_->setText(QStringLiteral("%1 · %2").arg(at.toString(QStringLiteral("MM-dd HH:mm")), jstr(*last, "username")));
  });
}

void PrivacyPage::loadUnmaskHolders() {
  unmask_holders_ = -1;
  if (!deps_.rest || camera_.isEmpty()) return;
  const int gen = generation_;
  const QString cam = camera_;
  QPointer<PrivacyPage> self(this);
  deps_.rest->get(QStringLiteral("/api/v1/users"), [self, gen, cam](net::ApiResult r) {
    if (!self || gen != self->generation_ || !r.ok || !r.body.is_array()) return;
    QStringList ids;
    for (const json& u : r.body) {
      const json enabled = field(u, "enabled");
      if (enabled.is_boolean() && !enabled.get<bool>()) continue;  // 비활성 계정은 세지 않는다
      if (!jstr(u, "id").isEmpty()) ids << jstr(u, "id");
    }
    if (ids.isEmpty()) {
      self->unmask_holders_ = 0;
      return self->refreshState();
    }
    struct Tally {
      int left = 0, count = 0;
      bool failed = false;
    };
    auto tally = std::make_shared<Tally>();
    tally->left = static_cast<int>(ids.size());
    constexpr qint64 kUnmask = 256;  // PRD R8.2 카메라 권한 비트
    for (const QString& id : ids) {
      self->deps_.rest->get(QStringLiteral("/api/v1/users/%1/effective?camera=%2").arg(id, cam), [self, gen, tally](net::ApiResult e) {
        if (!self || gen != self->generation_) return;
        // 서버 꼴 {user, enabled, items:[{camera, perms, rules}]}(routes_effective.cpp) — 카메라 하나를 물었다
        const json items = e.ok ? field(e.body, "items") : json();
        const json perms = items.is_array() && items.size() == 1 ? field(items[0], "perms") : json();
        if (!perms.is_number_integer()) tally->failed = true;
        else if (perms.get<qint64>() & kUnmask) ++tally->count;
        if (--tally->left > 0 || tally->failed) return;
        self->unmask_holders_ = tally->count;
        self->refreshState();
      });
    }
  });
}

void PrivacyPage::save() {
  if (!deps_.rest || saving_ || readOnly() || serverPending() || dirtyCount() == 0) return;
  if (switching_) {
    // 서버 전환 중 — 전환이 끝나면 setServerSwitching(false) 가 다시 부른다
    resend_pending_ = true;
    return refreshState();
  }
  json body ={{"privacy_masks", privacyToJson(draft_)}};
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
