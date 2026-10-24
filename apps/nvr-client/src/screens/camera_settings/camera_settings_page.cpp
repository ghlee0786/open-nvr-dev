#include "screens/camera_settings/camera_settings_page.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include <QButtonGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "net/session_manager.h"
#include "screens/camera_settings/schedule_grid.h"
#include "screens/camera_settings/settings_widgets.h"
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

namespace nvr::client::screens::camera_settings {

namespace m = ui::metrics;
using nlohmann::json;
using ui::kit::Probe;

namespace {

const QString kCameras = QStringLiteral("/api/v1/cameras");
const QString kGroups = QStringLiteral("/api/v1/groups");
constexpr int kListWidth = 220;
constexpr int kIdRole = Qt::UserRole + 1;
const QString kManage = QStringLiteral("camera.manage");

struct ModeDef {
  const char* id;
  const char* label;
};
const ModeDef kModes[] = {{"continuous", "연속"}, {"schedule", "스케줄"}, {"event", "이벤트만"}, {"off", "끄기"}};
const int kSegmentPresets[] = {1, 2, 4, 6, 10, 30, 60};

json field(const json& j, const char* key) { return j.is_object() && j.contains(key) ? j.at(key) : json(); }
QString jstr(const json& j, const char* key) {
  const json v = field(j, key);
  return v.is_string() ? qs(v.get<std::string>()) : QString();
}
int jint(const json& j, const char* key, int def) {
  const json v = field(j, key);
  return v.is_number() ? v.get<int>() : def;
}

QString sizeOf(const json* profile) {
  if (!profile || jint(*profile, "width", 0) <= 0) return QStringLiteral("—");
  return QStringLiteral("%1×%2").arg(jint(*profile, "width", 0)).arg(jint(*profile, "height", 0));
}

QString failReason(const net::ApiResult& r) {
  if (r.error.http_status == 0) return QStringLiteral("서버 응답 없음");
  if (r.error.http_status == 403) return QStringLiteral("권한 없음 · camera.manage 필요");
  return r.error.message.isEmpty() ? QStringLiteral("HTTP %1").arg(r.error.http_status) : r.error.message;
}

QFont monoFont(int px, QFont::Weight w = QFont::Normal) {
  QFont f = ui::uiFont(px, w);
  ui::setTabularNumbers(f);
  return f;
}

// 범례 · 붓 견본
class CellSwatch : public QWidget {
 public:
  CellSwatch(char kind, QWidget* parent) : QWidget(parent), kind_(kind) { setFixedSize(12, 10); }

 protected:
  void paintEvent(QPaintEvent*) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    paintScheduleCell(p, QRectF(rect()), kind_);
  }

 private:
  char kind_;
};

QWidget* segRow(QButtonGroup* group, QWidget* parent) {
  auto* box = new QWidget(parent);
  auto* row = new QHBoxLayout(box);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(m::kSpace2xs);
  for (QAbstractButton* b : group->buttons()) {
    b->setParent(box);
    row->addWidget(b);
  }
  return box;
}

QFrame* strip(const QString& name, const char* tone, QWidget* parent) {
  auto* f = new QFrame(parent);
  f->setObjectName(name);
  f->setProperty("strip", QString::fromLatin1(tone));
  f->setAttribute(Qt::WA_StyledBackground);
  return f;
}

QHBoxLayout* hbox(QWidget* parent = nullptr) {
  auto* row = new QHBoxLayout(parent);
  row->setSpacing(m::kSpaceMd);
  if (parent) row->setContentsMargins(0, 0, 0, 0);
  return row;
}

}  // namespace

CameraSettingsPage::CameraSettingsPage(Deps deps, QWidget* parent) : QWidget(parent), deps_(std::move(deps)) {
  setObjectName(QStringLiteral("S10"));
  ui::kit::setThemedStyle(this, settingsStyle());
  auto* col = new QVBoxLayout(this);
  col->setContentsMargins(0, 0, 0, 0);
  col->setSpacing(0);
  col->addWidget(buildToolbar());
  col->addWidget(buildFailBand());
  auto* split = new QHBoxLayout;
  split->setSpacing(0);
  split->addWidget(buildList());
  state_ = new ui::kit::ScreenState(buildDetail(), this);
  state_->setObjectName(QStringLiteral("S10-state"));
  connect(state_, &ui::kit::ScreenState::retryRequested, this, [this] {
    camera_.isEmpty() ? refreshCameras() : loadCamera(camera_);
  });
  connect(state_, &ui::kit::ScreenState::actionRequested, this, [this] { emit intentRequested(QStringLiteral("camera.add"), {}); });
  split->addWidget(state_, 1);
  col->addLayout(split, 1);

  auto* save_key = new QShortcut(QKeySequence::Save, this);
  save_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(save_key, &QShortcut::activated, this, &CameraSettingsPage::save);
  auto* undo_key = new QShortcut(QKeySequence::Undo, this);
  undo_key->setContext(Qt::WidgetWithChildrenShortcut);
  connect(undo_key, &QShortcut::activated, this, &CameraSettingsPage::revert);
  if (deps_.session)
    connect(deps_.session, &net::SessionManager::stateChanged, this, [this] { refreshState(); });
  refreshState();
}

// ---------------------------------------------------------------- 구성

QWidget* CameraSettingsPage::buildToolbar() {
  auto* bar = new ui::kit::Toolbar(this);
  bar->setObjectName(QStringLiteral("S10-01"));
  auto* path = new QLabel(QStringLiteral("설정 › 카메라 ›"), bar);
  path->setProperty("muted", true);
  bar->addWidget(path);
  path_name_ = new QLabel(bar);
  path_name_->setObjectName(QStringLiteral("S10-path"));
  path_name_->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  bar->addWidget(path_name_);
  bar->addStretch();
  status_ = chipLabel(QStringLiteral("S10-status"), bar);
  bar->addWidget(status_);
  revert_ = ui::kit::ghostButton(QStringLiteral("되돌리기"), bar);
  revert_->setObjectName(QStringLiteral("S10-revert"));
  revert_->setToolTip(ui::kit::tooltipWithKey(QStringLiteral("되돌리기"), QKeySequence::Undo));
  connect(revert_, &QPushButton::clicked, this, &CameraSettingsPage::revert);
  bar->addWidget(revert_);
  save_ = ui::kit::primaryButton(QStringLiteral("저장"), bar);
  save_->setObjectName(QStringLiteral("S10-save"));
  connect(save_, &QPushButton::clicked, this, &CameraSettingsPage::save);
  bar->addWidget(save_);
  bar->setHelp(QStringLiteral("카메라 설정"),
               QStringLiteral("바꾼 값은 저장을 눌러야 서버에 반영됩니다. 바뀐 카드에는 변경됨 표시가 붙습니다."),
               QStringLiteral("저장 Ctrl+S · 되돌리기 Ctrl+Z. 바꾼 것이 있는 동안에는 다른 카메라를 고를 수 없습니다(저장하거나 되돌린 뒤 "
                              "고름). 저장에 실패하면 변경은 화면에 남고 다시 시도할 수 있습니다. 서버 전환 중에는 저장이 잠기고, "
                              "camera.manage 권한이 없으면 모든 칸이 읽기 전용입니다. 저장은 PUT /api/v1/cameras/{id} 한 번으로 "
                              "반영돼 일부만 바뀌는 일이 없습니다."));
  return bar;
}

QWidget* CameraSettingsPage::buildFailBand() {
  fail_band_ = strip(QStringLiteral("S10-failed"), "bad", this);
  fail_band_->setAccessibleName(QStringLiteral("저장 실패"));
  auto* row = new QHBoxLayout(fail_band_);
  row->setContentsMargins(m::kSpaceLg + 2, m::kSpaceMd, m::kSpaceLg + 2, m::kSpaceMd);
  row->setSpacing(m::kSpaceMd + 2);
  auto* head = new QLabel(QStringLiteral("✕ 저장 실패"), fail_band_);
  head->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  health::setTone(head, Tone::Bad);
  row->addWidget(head);
  fail_text_ = new QLabel(fail_band_);
  fail_text_->setObjectName(QStringLiteral("S10-failed-text"));
  row->addWidget(fail_text_);
  row->addWidget(new ui::HelpButton(
      QStringLiteral("저장 실패"), QStringLiteral("변경을 반영하지 못했습니다. 화면의 값은 그대로 남아 있습니다."),
      QStringLiteral("한 요청으로 보내므로 일부만 반영되는 일은 없습니다. 서버 전환 중이면 전환이 끝난 뒤 다시 시도하세요. "
                     "같은 그룹에 적용하다 실패한 카메라는 '적용 예정' 으로 남아 다시 시도할 때 보냅니다."),
      fail_band_));
  row->addStretch(1);
  auto* retry = ui::kit::primaryButton(QStringLiteral("다시 시도"), fail_band_);
  retry->setObjectName(QStringLiteral("S10-retry"));
  connect(retry, &QPushButton::clicked, this, &CameraSettingsPage::save);
  row->addWidget(retry);
  auto* discard = ui::kit::ghostButton(QStringLiteral("버리기"), fail_band_);
  discard->setObjectName(QStringLiteral("S10-discard"));
  connect(discard, &QPushButton::clicked, this, &CameraSettingsPage::revert);
  row->addWidget(discard);
  fail_band_->hide();
  return fail_band_;
}

QWidget* CameraSettingsPage::buildList() {
  auto* side = new QFrame(this);
  side->setObjectName(QStringLiteral("S10-side"));
  side->setFixedWidth(kListWidth);
  side->setAttribute(Qt::WA_StyledBackground);
  ui::kit::setThemedStyle(side, QStringLiteral("#S10-side { background: {{pn}}; border-right: 1px solid {{ln}}; }"
                                               " #S10-list { background: transparent; border: none; }"));
  auto* col = new QVBoxLayout(side);
  col->setContentsMargins(m::kSpaceMd, m::kSpaceMd, m::kSpaceMd, m::kSpaceMd);
  col->setSpacing(m::kSpaceSm);
  auto* head = hbox();
  auto* title = new QLabel(QStringLiteral("카메라"), side);
  title->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  title->setProperty("muted", true);
  head->addWidget(title, 1);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("카메라 목록"), QStringLiteral("설정을 볼 카메라를 고릅니다."),
      QStringLiteral("바꾼 것이 있으면 저장하거나 되돌린 뒤 다른 카메라를 고를 수 있습니다. 볼 권한이 있는 카메라만 보입니다."), side));
  col->addLayout(head);
  search_ = new QLineEdit(side);
  search_->setObjectName(QStringLiteral("S10-search"));
  search_->setPlaceholderText(QStringLiteral("이름 · 주소 검색"));
  search_->setClearButtonEnabled(true);
  col->addWidget(search_);
  list_ = new QListWidget(side);
  list_->setObjectName(QStringLiteral("S10-list"));
  list_->setAccessibleName(QStringLiteral("카메라 목록"));
  col->addWidget(list_, 1);
  connect(search_, &QLineEdit::textChanged, this, [this](const QString& text) {
    for (int i = 0; i < list_->count(); ++i) {
      QListWidgetItem* it = list_->item(i);
      it->setHidden(!text.isEmpty() && !it->text().contains(text, Qt::CaseInsensitive) &&
                    !it->toolTip().contains(text, Qt::CaseInsensitive));
    }
  });
  connect(list_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
    if (item) setCamera(item->data(kIdRole).toString());
  });
  return side;
}

QWidget* CameraSettingsPage::buildDetail() {
  auto* scroll = new QScrollArea;
  scroll->setObjectName(QStringLiteral("S10-scroll"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  body_ = new QWidget(scroll);
  body_->setObjectName(QStringLiteral("S10-body"));
  auto* col = new QVBoxLayout(body_);
  col->setContentsMargins(m::kSpaceXl, m::kSpaceLg + 2, m::kSpaceXl, m::kSpaceLg + 2);
  col->setSpacing(m::kSpaceLg + 2);
  col->addWidget(buildHead(body_));
  auto* row1 = hbox();
  row1->setSpacing(m::kSpaceLg + 2);
  row1->addWidget(buildChannels(body_), 1);
  row1->addWidget(buildSegment(body_), 1);
  col->addLayout(row1);
  col->addWidget(buildMode(body_));
  auto* row2 = hbox();
  row2->setSpacing(m::kSpaceLg + 2);
  row2->addWidget(buildBuffer(body_), 1);
  row2->addWidget(buildCipher(body_), 1);
  row2->addWidget(buildEvents(body_), 1);
  col->addLayout(row2);
  auto* row3 = hbox();
  row3->setSpacing(m::kSpaceLg + 2);
  row3->addWidget(buildGeneral(body_), 1);
  row3->addWidget(buildSecurity(body_), 1);
  col->addLayout(row3);
  col->addStretch(1);
  scroll->setWidget(body_);
  return scroll;
}

QWidget* CameraSettingsPage::buildHead(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-head"));
  card->box()->setContentsMargins(m::kSpaceLg + 2, m::kSpaceMd + 2, m::kSpaceLg + 2, m::kSpaceMd + 2);
  auto* row = hbox();
  row->setSpacing(m::kSpaceXl);
  head_name_ = new QLabel(card);
  head_name_->setObjectName(QStringLiteral("S10-head-name"));
  head_name_->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  row->addWidget(head_name_);
  head_meta_ = health::mutedLabel(QString(), card);
  head_meta_->setObjectName(QStringLiteral("S10-head-meta"));
  head_meta_->setFont(monoFont(m::kTextSm));
  row->addWidget(head_meta_);
  head_rec_ = new QLabel(card);
  head_rec_->setObjectName(QStringLiteral("S10-head-rec"));
  head_rec_->setFont(ui::uiFont(m::kTextSm, QFont::DemiBold));
  row->addWidget(head_rec_);
  row->addStretch(1);
  auto* diagnose = ui::kit::ghostButton(QStringLiteral("스트림 진단"), card);
  diagnose->setObjectName(QStringLiteral("S10-diagnose"));
  connect(diagnose, &QPushButton::clicked, this,
          [this] { emit intentRequested(QStringLiteral("camera.diagnose"), {{QStringLiteral("camera"), camera_}}); });
  row->addWidget(diagnose);
  auto* privacy = ui::kit::secondaryButton(QStringLiteral("PTZ · 마스킹"), card);
  privacy->setObjectName(QStringLiteral("S10-privacy"));
  connect(privacy, &QPushButton::clicked, this, [this] { emit privacyRequested(camera_); });
  row->addWidget(privacy);
  auto* replace = ui::kit::secondaryButton(QStringLiteral("장치 교체"), card);
  replace->setObjectName(QStringLiteral("S10-10"));
  connect(replace, &QPushButton::clicked, this, [this] { askReplace(); });
  editors_ << replace;
  row->addWidget(replace);
  card->box()->addLayout(row);
  return card;
}

QWidget* CameraSettingsPage::buildChannels(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-02"));
  channels_changed_ = changedLabel(QStringLiteral("S10-02-changed"), card);
  cardHead(card, QStringLiteral("채널"), channels_changed_, QStringLiteral("채널"),
           QStringLiteral("녹화 채널은 메인 스트림을 항상 받아 저장하고, 라이브 채널은 보는 사람이 있을 때만 서브 스트림을 엽니다."),
           QStringLiteral("사다리: 작은 타일은 라이브 채널, 1분할 · 전체 화면처럼 큰 타일은 녹화 채널 화질로 바꿉니다(서버가 나눠 "
                          "보내므로 카메라 세션은 늘지 않음). 전송은 TCP 가 기본이고 UDP 는 같은 망에서만 권장합니다. 프로파일 "
                          "목록은 기능 조사 결과입니다."));
  auto profileBox = [&](const QString& label, const QString& name, QComboBox** out) {
    card->box()->addWidget(fieldLabel(label, card));
    auto* c = new QComboBox(card);
    c->setObjectName(name);
    c->setAccessibleName(label);
    card->box()->addWidget(c);
    editors_ << c;
    *out = c;
  };
  profileBox(QStringLiteral("녹화 채널 · 항상"), QStringLiteral("S10-02-record"), &record_profile_);
  profileBox(QStringLiteral("라이브 채널 · 시청 시"), QStringLiteral("S10-02-live"), &live_profile_);
  auto pick = [this](QComboBox* c, const char* key) {
    connect(c, &QComboBox::currentIndexChanged, this, [this, c, key] {
      if (!filling_ && c->currentData().isValid()) setDraft(QString::fromLatin1(key), ss(c->currentData().toString()));
    });
  };
  pick(record_profile_, "record_profile");
  pick(live_profile_, "live_profile");

  // 사다리 미리보기
  auto* ladder = new QFrame(card);
  ladder->setObjectName(QStringLiteral("S10-03"));
  ladder->setProperty("card", true);
  auto* lc = new QGridLayout(ladder);
  lc->setContentsMargins(m::kSpaceMd + 2, m::kSpaceSm, m::kSpaceMd + 2, m::kSpaceSm);
  lc->setHorizontalSpacing(m::kSpaceMd);
  lc->addWidget(health::mutedLabel(QStringLiteral("작은 타일"), ladder), 0, 0);
  ladder_small_ = new QLabel(ladder);
  ladder_small_->setObjectName(QStringLiteral("S10-03-small"));
  lc->addWidget(ladder_small_, 0, 1);
  lc->addWidget(health::mutedLabel(QStringLiteral("1분할 · 전체 화면"), ladder), 1, 0);
  ladder_big_ = new QLabel(ladder);
  ladder_big_->setObjectName(QStringLiteral("S10-03-big"));
  lc->addWidget(ladder_big_, 1, 1);
  lc->setColumnStretch(1, 1);
  card->box()->addWidget(ladder);

  auto* row = hbox();
  row->addWidget(fieldLabel(QStringLiteral("전송"), card));
  transport_ = new QButtonGroup(card);
  transport_->addButton(health::segButton(QStringLiteral("TCP"), QStringLiteral("S10-03-tcp"), card), 0);
  transport_->addButton(health::segButton(QStringLiteral("UDP"), QStringLiteral("S10-03-udp"), card), 1);
  auto* multicast = health::segButton(QStringLiteral("멀티캐스트"), QStringLiteral("S10-03-multicast"), card);
  multicast->setEnabled(false);
  multicast->setToolTip(QStringLiteral("서버 준비 중 — rtsp_transport 는 tcp · udp 만 받습니다"));
  for (QAbstractButton* b : transport_->buttons()) editors_ << b;
  QWidget* segs = segRow(transport_, card);
  qobject_cast<QHBoxLayout*>(segs->layout())->addWidget(multicast);
  row->addWidget(segs);
  row->addStretch(1);
  card->box()->addLayout(row);
  connect(transport_, &QButtonGroup::idClicked, this,
          [this](int id) { setDraft(QStringLiteral("rtsp_transport"), id == 1 ? "udp" : "tcp"); });
  card->box()->addStretch(1);
  return card;
}

QWidget* CameraSettingsPage::buildSegment(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-05"));
  segment_changed_ = changedLabel(QStringLiteral("S10-05-changed"), card);
  cardHead(card, QStringLiteral("세그먼트 길이"), segment_changed_, QStringLiteral("세그먼트 길이"),
           QStringLiteral("녹화를 이 길이의 파일 단위로 닫습니다. 다음 세그먼트부터 적용됩니다."),
           QStringLiteral("세그먼트는 목표 길이를 넘긴 다음 I-frame 에서 닫히므로 GOP 만큼 길어질 수 있습니다. 짧을수록 탐색이 "
                          "빠르고 전원 차단 때 잃는 양이 줄지만 파일 · 인덱스가 늘어납니다. 기본 4초 · 범위 1~60초. 그룹 일괄 "
                          "적용은 대상 목록을 확인한 뒤 저장할 때 반영됩니다."));
  auto* row = hbox();
  auto step = [this](int delta) {
    const int v = jint(field(draft_, "recording"), "segment_seconds", kSegmentDefault) + delta;
    setRecording("segment_seconds", std::clamp(v, kSegmentMin, kSegmentMax));
  };
  auto* down = ui::kit::secondaryButton(QStringLiteral("−"), card);
  down->setObjectName(QStringLiteral("S10-05-down"));
  down->setAccessibleName(QStringLiteral("1초 줄이기"));
  down->setToolTip(QStringLiteral("1초 줄이기"));
  down->setFixedWidth(m::kControl + 2);
  connect(down, &QPushButton::clicked, this, [step] { step(-1); });
  segment_value_ = new QLabel(card);
  segment_value_->setObjectName(QStringLiteral("S10-05-value"));
  segment_value_->setFont(monoFont(m::kTextXl, QFont::Medium));
  segment_value_->setMinimumWidth(64);
  segment_value_->setAlignment(Qt::AlignCenter);
  auto* up = ui::kit::secondaryButton(QStringLiteral("+"), card);
  up->setObjectName(QStringLiteral("S10-05-up"));
  up->setAccessibleName(QStringLiteral("1초 늘리기"));
  up->setToolTip(QStringLiteral("1초 늘리기"));
  up->setFixedWidth(m::kControl + 2);
  connect(up, &QPushButton::clicked, this, [step] { step(1); });
  editors_ << down << up;
  row->addWidget(down);
  row->addWidget(segment_value_);
  row->addWidget(up);
  row->addStretch(1);
  auto* stats = new QGridLayout;
  stats->setHorizontalSpacing(m::kSpaceMd + 2);
  stats->setVerticalSpacing(m::kSpace2xs);
  auto stat = [&](int r, const QString& key, const QString& name, QLabel** out) {
    auto* k = health::mutedLabel(key, card);
    k->setFont(ui::uiFont(m::kTextSm));
    stats->addWidget(k, r, 0);
    *out = new QLabel(card);
    (*out)->setObjectName(name);
    (*out)->setFont(monoFont(m::kTextSm));
    stats->addWidget(*out, r, 1);
  };
  stat(0, QStringLiteral("실제"), QStringLiteral("S10-05-actual"), &segment_actual_);
  stat(1, QStringLiteral("하루"), QStringLiteral("S10-05-perday"), &segment_per_day_);
  stat(2, QStringLiteral("인덱스"), QStringLiteral("S10-05-index"), &segment_index_);
  row->addLayout(stats);
  card->box()->addLayout(row);

  segment_presets_ = new QButtonGroup(card);
  segment_presets_->setExclusive(false);
  for (int v : kSegmentPresets) {
    auto* b = health::segButton(QString::number(v), QStringLiteral("S10-05-p%1").arg(v), card);
    b->setToolTip(v == kSegmentDefault ? QStringLiteral("4초 (기본)") : QStringLiteral("%1초").arg(v));
    b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    segment_presets_->addButton(b, v);
    editors_ << b;
  }
  card->box()->addWidget(segRow(segment_presets_, card));
  connect(segment_presets_, &QButtonGroup::idClicked, this, [this](int v) { setRecording("segment_seconds", v); });

  auto* line = new QFrame(card);
  line->setObjectName(QStringLiteral("divider"));
  line->setFrameShape(QFrame::HLine);
  card->box()->addWidget(line);
  auto* grow = hbox();
  grow->addWidget(fieldLabel(QStringLiteral("같은 그룹"), card));
  group_label_ = health::mutedLabel(QStringLiteral("—"), card);
  group_label_->setObjectName(QStringLiteral("S10-05-groupname"));
  grow->addWidget(group_label_);
  grow->addStretch(1);
  group_apply_ = ui::kit::secondaryButton(QStringLiteral("그룹에 적용…"), card);
  group_apply_->setObjectName(QStringLiteral("S10-05-group"));
  connect(group_apply_, &QPushButton::clicked, this, [this] { askGroupApply(); });
  grow->addWidget(group_apply_);
  group_pending_box_ = new QWidget(card);
  auto* pending = hbox(group_pending_box_);
  group_pending_label_ = new QLabel(group_pending_box_);
  group_pending_label_->setObjectName(QStringLiteral("S10-05-group-pending"));
  group_pending_label_->setProperty("changed", true);
  pending->addWidget(group_pending_label_);
  auto* cancel = ui::kit::ghostButton(QStringLiteral("취소"), group_pending_box_);
  cancel->setObjectName(QStringLiteral("S10-05-group-cancel"));
  connect(cancel, &QPushButton::clicked, this, [this] {
    group_pending_ = false;
    refreshState();
  });
  pending->addWidget(cancel);
  group_pending_box_->hide();
  grow->addWidget(group_pending_box_);
  card->box()->addLayout(grow);
  return card;
}

QWidget* CameraSettingsPage::buildMode(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-04"));
  mode_changed_ = changedLabel(QStringLiteral("S10-04-changed"), card);
  QHBoxLayout* head = cardHead(
      card, QStringLiteral("녹화 모드"), mode_changed_, QStringLiteral("녹화 모드 · 주간 스케줄"),
      QStringLiteral("스케줄 모드에서는 요일 × 시간 칸마다 연속 · 이벤트 · 안 함을 칠합니다."),
      QStringLiteral("붓을 고른 뒤 칸을 누르거나 끌어 칠합니다. 스케줄로 녹화하지 않는 구간은 재생 레인에 스케줄 외로 표시되어 장애 "
                     "공백과 구분됩니다. 끄기는 녹화 공백을 만드는 위험 동작이라 사유 · 카메라 이름 확인을 거칩니다. 실제 반영은 "
                     "저장을 누를 때입니다."));
  modes_ = new QButtonGroup(card);
  for (int i = 0; i < 4; ++i) {
    auto* b = health::segButton(QString::fromUtf8(kModes[i].label), QStringLiteral("S10-04-%1").arg(QString::fromLatin1(kModes[i].id)), card);
    modes_->addButton(b, i);
    editors_ << b;
  }
  // 머리줄: 제목 · 변경됨 · 모드 | 늘림 | 붓 · ?
  head->insertWidget(2, segRow(modes_, card));
  brushes_ = new QButtonGroup(card);
  const std::pair<char, const char*> brushes[] = {{kContinuous, "연속"}, {kEvent, "이벤트"}, {kNone, "안 함"}};
  const char* brush_ids[] = {"c", "e", "n"};
  for (int i = 0; i < 3; ++i) {
    auto* b = health::segButton(QString::fromUtf8(brushes[i].second), QStringLiteral("S10-04-brush-%1").arg(QLatin1String(brush_ids[i])), card);
    b->setIcon([&] {
      QPixmap pm(12 * devicePixelRatio(), 10 * devicePixelRatio());
      pm.setDevicePixelRatio(devicePixelRatio());
      pm.fill(Qt::transparent);
      QPainter p(&pm);
      p.setRenderHint(QPainter::Antialiasing);
      paintScheduleCell(p, QRectF(0, 0, 12, 10), brushes[i].first);
      return QIcon(pm);
    }());
    b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    brushes_->addButton(b, brushes[i].first);
  }
  brushes_->button(kContinuous)->setChecked(true);
  const int at = head->count() - 1;
  head->insertWidget(at, fieldLabel(QStringLiteral("붓"), card));
  head->insertWidget(at + 1, segRow(brushes_, card));
  connect(modes_, &QButtonGroup::idClicked, this, [this](int i) {
    const QString mode = QString::fromLatin1(kModes[i].id);
    if (mode == QLatin1String("off")) {
      if (jstr(field(draft_, "recording"), "mode") != mode) askRecordingOff();
      return refreshMode();
    }
    if (mode == QLatin1String("schedule") && !field(field(draft_, "recording"), "schedule").is_object())
      draft_["recording"]["schedule"] = scheduleToJson(Schedule());
    setRecording("mode", ss(mode));
  });

  grid_ = new ScheduleGrid(card);
  card->box()->addWidget(grid_);
  connect(brushes_, &QButtonGroup::idClicked, this, [this](int kind) { grid_->setBrush(static_cast<char>(kind)); });
  connect(grid_, &ScheduleGrid::changed, this, [this] { setRecording("schedule", scheduleToJson(grid_->schedule())); });

  auto* legend = hbox();
  legend->setSpacing(m::kSpaceLg + 2);
  const std::pair<char, const char*> legends[] = {{kContinuous, "연속"}, {kEvent, "이벤트(빗금)"}, {kNone, "안 함(점선)"}};
  for (const auto& [kind, text] : legends) {
    auto* item = hbox();
    item->setSpacing(m::kSpaceXs + 1);
    item->addWidget(new CellSwatch(kind, card));
    auto* l = health::mutedLabel(QString::fromUtf8(text), card);
    l->setFont(ui::uiFont(m::kTextSm));
    item->addWidget(l);
    legend->addLayout(item);
  }
  legend->addStretch(1);
  schedule_note_ = health::mutedLabel(QStringLiteral("스케줄 모드에서만 적용"), card);
  schedule_note_->setObjectName(QStringLiteral("S10-04-note"));
  schedule_note_->setFont(ui::uiFont(m::kTextSm));
  legend->addWidget(schedule_note_);
  tz_ = health::mutedLabel(QString(), card);
  tz_->setObjectName(QStringLiteral("S10-04-tz"));
  tz_->setFont(monoFont(m::kTextSm));
  legend->addWidget(tz_);
  card->box()->addLayout(legend);
  return card;
}

QWidget* CameraSettingsPage::buildBuffer(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-06"));
  buffer_changed_ = changedLabel(QStringLiteral("S10-06-changed"), card);
  cardHead(card, QStringLiteral("버퍼 · 보존"), buffer_changed_, QStringLiteral("버퍼 · 보존"),
           QStringLiteral("사전 버퍼는 이벤트 앞, 사후 시간은 이벤트 뒤에 붙여 저장합니다."),
           QStringLiteral("보존 일수가 지나면 자정 파기(키 삭제)로 지워집니다. 운영 방침의 보존 기간보다 길게 둘 수 없습니다. 용량이 "
                          "모자라면 오래된 것부터 먼저 지우고 파기 기록에 남깁니다."));
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceMd);
  auto seconds = [&](int r, const QString& label, const QString& name, std::initializer_list<int> values, QComboBox** out,
                     const char* key) {
    grid->addWidget(fieldLabel(label, card), r, 0);
    auto* c = new QComboBox(card);
    c->setObjectName(name);
    c->setAccessibleName(label);
    for (int v : values) c->addItem(QStringLiteral("%1초").arg(v), v);
    grid->addWidget(c, r, 1);
    editors_ << c;
    *out = c;
    connect(c, &QComboBox::currentIndexChanged, this, [this, c, key] {
      if (!filling_) setRecording(key, c->currentData().toInt());
    });
  };
  seconds(0, QStringLiteral("사전 버퍼"), QStringLiteral("S10-06-pre"), {0, 3, 5, 10, 15, 30}, &pre_, "pre_event_s");
  seconds(1, QStringLiteral("사후 시간"), QStringLiteral("S10-06-post"), {5, 10, 20, 30, 60}, &post_, "post_event_s");
  grid->addWidget(fieldLabel(QStringLiteral("보존 일수"), card), 2, 0);
  retention_ = new QSpinBox(card);
  retention_->setObjectName(QStringLiteral("S10-06-retention"));
  retention_->setAccessibleName(QStringLiteral("보존 일수"));
  retention_->setRange(1, 3650);
  retention_->setSuffix(QStringLiteral("일"));
  editors_ << retention_;
  grid->addWidget(retention_, 2, 1);
  grid->setColumnStretch(1, 1);
  connect(retention_, &QSpinBox::valueChanged, this, [this](int v) {
    if (!filling_) setRecording("retention_days", v);
  });
  card->box()->addLayout(grid);

  auto* line = new QFrame(card);
  line->setObjectName(QStringLiteral("divider"));
  line->setFrameShape(QFrame::HLine);
  card->box()->addWidget(line);
  auto* audio = hbox();
  audio->addWidget(fieldLabel(QStringLiteral("녹음"), card));
  audio_lock_ = chipLabel(QStringLiteral("S10-06-audio-lock"), card);
  audio->addWidget(audio_lock_);
  audio->addWidget(new ui::HelpButton(
      QStringLiteral("녹음 잠금"), QStringLiteral("공개된 장소의 영상정보처리기기는 녹음할 수 없어 기본으로 잠겨 있습니다."),
      QStringLiteral("개인정보보호법 제25조 제5항. 비공개 장소이거나 법적 근거가 있을 때만 시스템관리자가 사유 · 근거 · 재인증과 함께 "
                     "해제를 요청하고, 승인 · 해제는 감사 로그에 남습니다. 서버 준비 중 — 카메라 audio_policy · site_type 필드와 "
                     "해제 요청 · 승인 흐름(PUT /api/v1/cameras/{id})이 아직 없습니다."),
      card));
  audio->addStretch(1);
  auto* request = ui::kit::ghostButton(QStringLiteral("해제 요청…"), card);
  request->setObjectName(QStringLiteral("S10-06-audio"));
  request->setEnabled(false);
  request->setToolTip(QStringLiteral("서버 준비 중 — audio_policy · 해제 승인 흐름"));
  audio->addWidget(request);
  card->box()->addLayout(audio);
  return card;
}

QWidget* CameraSettingsPage::buildCipher(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-07"));
  cipher_changed_ = changedLabel(QStringLiteral("S10-07-changed"), card);
  cardHead(card, QStringLiteral("암호 · 이중 녹화"), cipher_changed_, QStringLiteral("암호 · 이중 녹화"),
           QStringLiteral("세그먼트는 고른 암호 스위트로 저장됩니다. 이중 녹화를 켜면 대기 노드도 같은 카메라를 따로 녹화합니다."),
           QStringLiteral("ARIA-256-GCM 이 기본, LEA-256-GCM 은 처리량이 더 높습니다. 바꾸면 다음 날 키부터 적용되고 이전 녹화는 "
                          "원래 스위트로 그대로 열립니다. 이중 녹화는 카메라 세션이 하나 늘고 저장 용량이 두 배가 됩니다. 끄면 장애 "
                          "조치 때 전환 시간만큼 공백이 생길 수 있습니다."));
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceMd);
  grid->addWidget(fieldLabel(QStringLiteral("암호 스위트"), card), 0, 0);
  cipher_ = new QComboBox(card);
  cipher_->setObjectName(QStringLiteral("S10-07-cipher"));
  cipher_->setAccessibleName(QStringLiteral("암호 스위트"));
  cipher_->addItem(QStringLiteral("ARIA-256-GCM · 기본"), QStringLiteral("ARIA256-GCM"));
  cipher_->addItem(QStringLiteral("LEA-256-GCM · 고속"), QStringLiteral("LEA256-GCM"));
  editors_ << cipher_;
  grid->addWidget(cipher_, 0, 1);
  connect(cipher_, &QComboBox::currentIndexChanged, this, [this] {
    if (!filling_) setRecording("cipher_suite", ss(cipher_->currentData().toString()));
  });
  grid->addWidget(fieldLabel(QStringLiteral("이중 녹화"), card), 1, 0);
  auto* dual = hbox();
  dual_ = new QCheckBox(card);
  dual_->setObjectName(QStringLiteral("S10-07-dual"));
  dual_->setAccessibleName(QStringLiteral("이중 녹화"));
  editors_ << dual_;
  dual->addWidget(dual_);
  dual_label_ = new QLabel(card);
  dual_label_->setObjectName(QStringLiteral("S10-07-dual-label"));
  dual->addWidget(dual_label_, 1);
  grid->addLayout(dual, 1, 1);
  grid->setColumnStretch(1, 1);
  connect(dual_, &QCheckBox::toggled, this, [this](bool on) {
    if (!filling_) setRecording("dual_record", on);
  });
  card->box()->addLayout(grid);
  card->box()->addStretch(1);
  return card;
}

QWidget* CameraSettingsPage::buildEvents(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-08"));
  cardHead(card, QStringLiteral("이벤트 저장 · 사용량"), nullptr, QStringLiteral("이벤트 저장 · 예상 사용량"),
           QStringLiteral("이벤트 클립을 따로 저장할 곳과 이 카메라의 예상 저장 사용량입니다."),
           QStringLiteral("예상 사용량 = 실측 비트레이트(스트림 진단의 녹화 채널) × 보존 일수 × 이중 녹화(2). 서버 준비 중 — 이벤트 "
                          "저장 대상 목록(event_targets)과 업로드 대기 수를 주는 엔드포인트가 없어 지금 대상만 보입니다."));
  card->box()->addWidget(fieldLabel(QStringLiteral("이벤트 영상"), card));
  event_target_ = new QLabel(card);
  event_target_->setObjectName(QStringLiteral("S10-08-target"));
  card->box()->addWidget(event_target_);
  auto* line = new QFrame(card);
  line->setObjectName(QStringLiteral("divider"));
  line->setFrameShape(QFrame::HLine);
  card->box()->addWidget(line);
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceXs);
  auto row = [&](int r, const QString& key, const QString& name, QLabel** out) {
    grid->addWidget(health::mutedLabel(key, card), r, 0);
    *out = new QLabel(card);
    (*out)->setObjectName(name);
    (*out)->setFont(monoFont(m::kTextSm));
    grid->addWidget(*out, r, 1);
  };
  row(0, QStringLiteral("노드당"), QStringLiteral("S10-09-node"), &usage_node_);
  row(1, QStringLiteral("합계"), QStringLiteral("S10-09-total"), &usage_total_);
  grid->setColumnStretch(1, 1);
  card->box()->addLayout(grid);
  card->box()->addStretch(1);
  return card;
}

QWidget* CameraSettingsPage::buildGeneral(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-general"));
  general_changed_ = changedLabel(QStringLiteral("S10-general-changed"), card);
  cardHead(card, QStringLiteral("일반 · 장치"), general_changed_, QStringLiteral("일반 · 장치"),
           QStringLiteral("카메라 이름과 접속 주소입니다."),
           QStringLiteral("주소나 포트를 바꾸면 서버는 저장된 비밀번호를 버리므로 보안 · 계정에서 비밀번호도 함께 넣습니다. 같은 자리의 "
                          "장치를 바꿨다면 새로 등록하지 말고 [장치 교체]로 카메라 ID 를 유지합니다."));
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceMd);
  auto line = [&](int r, const QString& label, const QString& name, const char* key) {
    grid->addWidget(fieldLabel(label, card), r, 0);
    auto* e = new QLineEdit(card);
    e->setObjectName(name);
    e->setAccessibleName(label);
    grid->addWidget(e, r, 1);
    editors_ << e;
    connect(e, &QLineEdit::textEdited, this,
            [this, key](const QString& text) { setDraft(QString::fromLatin1(key), ss(text.trimmed())); });
    return e;
  };
  name_ = line(0, QStringLiteral("이름"), QStringLiteral("S10-name"), "name");
  host_ = line(1, QStringLiteral("주소"), QStringLiteral("S10-host"), "host");
  grid->addWidget(fieldLabel(QStringLiteral("HTTP 포트"), card), 2, 0);
  port_ = new QSpinBox(card);
  port_->setObjectName(QStringLiteral("S10-port"));
  port_->setAccessibleName(QStringLiteral("HTTP 포트"));
  port_->setRange(1, 65535);
  editors_ << port_;
  grid->addWidget(port_, 2, 1);
  grid->setColumnStretch(1, 1);
  connect(port_, &QSpinBox::valueChanged, this, [this](int v) {
    if (!filling_) setDraft(QStringLiteral("http_port"), v);
  });
  card->box()->addLayout(grid);
  card->box()->addStretch(1);
  return card;
}

QWidget* CameraSettingsPage::buildSecurity(QWidget* parent) {
  auto* card = new Card(parent);
  card->setObjectName(QStringLiteral("S10-sec"));
  security_changed_ = changedLabel(QStringLiteral("S10-sec-changed"), card);
  cardHead(card, QStringLiteral("보안 · 계정"), security_changed_, QStringLiteral("RTSP 인증"),
           QStringLiteral("카메라 인증은 Digest 를 씁니다. Basic 은 비밀번호가 사실상 평문으로 오가므로 기본으로 꺼져 있습니다."),
           QStringLiteral("비밀번호는 바꿀 때만 넣습니다(서버가 암호화해 저장하며 이 PC 에는 남지 않음). 서버 준비 중 — 카메라별 "
                          "allow_basic_auth 필드가 아직 없어 Basic 허용은 바꿀 수 없습니다."));
  auto* grid = new QGridLayout;
  grid->setHorizontalSpacing(m::kSpaceLg);
  grid->setVerticalSpacing(m::kSpaceMd);
  grid->addWidget(fieldLabel(QStringLiteral("계정"), card), 0, 0);
  user_ = new QLineEdit(card);
  user_->setObjectName(QStringLiteral("S10-sec-user"));
  user_->setAccessibleName(QStringLiteral("계정"));
  grid->addWidget(user_, 0, 1);
  connect(user_, &QLineEdit::textEdited, this, [this](const QString& t) { setDraft(QStringLiteral("username"), ss(t.trimmed())); });
  grid->addWidget(fieldLabel(QStringLiteral("비밀번호"), card), 1, 0);
  password_ = new QLineEdit(card);
  password_->setObjectName(QStringLiteral("S10-sec-password"));
  password_->setAccessibleName(QStringLiteral("비밀번호"));
  password_->setEchoMode(QLineEdit::Password);
  password_->setPlaceholderText(QStringLiteral("바꿀 때만 입력"));
  grid->addWidget(password_, 1, 1);
  connect(password_, &QLineEdit::textEdited, this, [this](const QString& t) { setDraft(QStringLiteral("password"), ss(t)); });
  editors_ << user_ << password_;
  grid->addWidget(fieldLabel(QStringLiteral("인증 방식"), card), 2, 0);
  auto* auth = new QLabel(QStringLiteral("Digest"), card);
  auth->setFont(monoFont(m::kTextSm));
  grid->addWidget(auth, 2, 1);
  grid->addWidget(fieldLabel(QStringLiteral("Basic 허용"), card), 3, 0);
  auto* basic = new QCheckBox(QStringLiteral("꺼짐 · 기본"), card);
  basic->setObjectName(QStringLiteral("S10-sec-basic"));
  basic->setEnabled(false);
  basic->setToolTip(QStringLiteral("서버 준비 중 — allow_basic_auth"));
  grid->addWidget(basic, 3, 1);
  grid->setColumnStretch(1, 1);
  card->box()->addLayout(grid);
  card->box()->addStretch(1);
  return card;
}

// ---------------------------------------------------------------- 불러오기

void CameraSettingsPage::showEvent(QShowEvent* event) {
  QWidget::showEvent(event);
  if (!loaded_) refreshCameras();
}

void CameraSettingsPage::refreshCameras() {
  if (!deps_.rest) return;
  loaded_ = true;
  if (camera_.isEmpty()) state_->showLoading();
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->get(kCameras, [self](net::ApiResult r) {
    if (!self) return;
    if (!r.ok) {
      if (r.status == 403) return self->state_->showNoPermission(QStringLiteral("camera.manage"));
      return self->state_->showError(QStringLiteral("카메라 목록을 받지 못했습니다 — %1").arg(failReason(r)));
    }
    self->cameras_ = r.body.is_array() ? r.body : json::array();
    {
      const QSignalBlocker block(self->list_);
      self->list_->clear();
      for (const json& c : self->cameras_) {
        auto* it = new QListWidgetItem(jstr(c, "name"), self->list_);
        it->setData(kIdRole, jstr(c, "id"));
        it->setToolTip(jstr(c, "host"));
        it->setSizeHint(QSize(0, m::kRow));
      }
      emit self->search_->textChanged(self->search_->text());
    }
    if (self->cameras_.empty()) {
      self->camera_.clear();
      self->base_ = self->draft_ = json::object();
      self->refreshState();
      return self->state_->showEmpty(QStringLiteral("등록된 카메라가 없습니다"), QStringLiteral("카메라 추가 마법사로 등록합니다"),
                                     QStringLiteral("카메라 추가"));
    }
    const QString keep = self->camera_;
    if (keep.isEmpty() || !self->cameraById(keep).is_object()) {
      self->camera_.clear();
      return self->setCamera(jstr(self->cameras_.front(), "id"));
    }
    // 고른 카메라 표시를 되살린다
    const QSignalBlocker block(self->list_);
    for (int i = 0; i < self->list_->count(); ++i)
      if (self->list_->item(i)->data(kIdRole).toString() == keep) self->list_->setCurrentRow(i);
  });
}

json CameraSettingsPage::cameraById(const QString& id) const {
  for (const json& c : cameras_)
    if (jstr(c, "id") == id) return c;
  return json();
}

void CameraSettingsPage::setCamera(const QString& id) {
  if (id.isEmpty() || dirtyCount() > 0 || saving_) {
    // 고른 표시를 지금 카메라로 되돌린다
    const QSignalBlocker block(list_);
    for (int i = 0; i < list_->count(); ++i)
      if (list_->item(i)->data(kIdRole).toString() == camera_) list_->setCurrentRow(i);
    return;
  }
  {
    const QSignalBlocker block(list_);
    for (int i = 0; i < list_->count(); ++i)
      if (list_->item(i)->data(kIdRole).toString() == id) list_->setCurrentRow(i);
  }
  if (id == camera_ && base_.contains("id")) return;
  loadCamera(id);
}

void CameraSettingsPage::loadCamera(const QString& id) {
  if (!deps_.rest) return;
  const int gen = ++generation_;
  camera_ = id;
  base_ = draft_ = json::object();
  failed_ = forbidden_ = group_pending_ = false;
  off_reason_.clear();
  record_kbps_ = 0;
  record_state_.clear();
  group_name_.clear();
  group_members_.clear();
  state_->showLoading();
  refreshState();
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->get(kCameras + QLatin1Char('/') + id, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    if (!r.ok || !r.body.is_object()) {
      if (r.status == 403) return self->state_->showNoPermission(QStringLiteral("camera.manage"));
      return self->state_->showError(QStringLiteral("카메라 설정을 받지 못했습니다 — %1").arg(failReason(r)));
    }
    self->base_ = r.body;
    if (!self->base_.contains("recording") || !self->base_["recording"].is_object()) self->base_["recording"] = json::object();
    self->draft_ = self->base_;
    self->fillFields();
    self->state_->showReady();
    self->refreshState();
    self->loadGroups();
    self->loadStats();
  });
}

void CameraSettingsPage::loadGroups() {
  const json groups = field(base_, "groups");
  group_name_.clear();
  group_members_.clear();
  refreshSegment();
  if (!groups.is_array() || groups.empty() || !groups.front().is_string()) return;
  const QString first = qs(groups.front().get<std::string>());
  const int gen = generation_;
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->get(kGroups + QLatin1Char('/') + first, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_ || !r.ok) return;
    self->group_name_ = jstr(r.body, "name");
    for (const json& mbr : field(r.body, "members"))
      if (mbr.is_string()) self->group_members_ << qs(mbr.get<std::string>());
    self->refreshSegment();
  });
}

void CameraSettingsPage::loadStats() {
  const int gen = generation_;
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->get(kCameras + QLatin1Char('/') + camera_ + QStringLiteral("/diagnostics"), [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    const json rec = r.ok ? field(field(r.body, "channels"), "record") : json();
    const json kbps = field(field(rec, "stats"), "bitrate_kbps");
    self->record_kbps_ = kbps.is_number() ? kbps.get<double>() : 0;
    self->record_state_ = jstr(rec, "state");
    self->refreshState();
  });
}

// ---------------------------------------------------------------- 초안

void CameraSettingsPage::fillFields() {
  filling_ = true;
  name_->setText(jstr(draft_, "name"));
  host_->setText(jstr(draft_, "host"));
  port_->setValue(jint(draft_, "http_port", 80));
  user_->setText(jstr(draft_, "username"));
  password_->clear();
  auto profiles = [this](QComboBox* c, const char* key) {
    c->clear();
    const QString cur = jstr(draft_, key);
    for (const json& p : field(draft_, "media_profiles")) c->addItem(profileLabel(p), jstr(p, "token"));
    if (!cur.isEmpty() && c->findData(cur) < 0) c->addItem(cur + QStringLiteral(" · 조사 결과에 없음"), cur);
    if (c->count() == 0) c->addItem(QStringLiteral("프로파일 없음 · 기능 조사 필요"));
    c->setCurrentIndex(std::max(0, c->findData(cur)));
  };
  profiles(record_profile_, "record_profile");
  profiles(live_profile_, "live_profile");
  transport_->button(jstr(draft_, "rtsp_transport") == QLatin1String("udp") ? 1 : 0)->setChecked(true);
  const json rec = field(draft_, "recording");
  auto pickData = [](QComboBox* c, int v) {
    if (c->findData(v) < 0) c->addItem(QStringLiteral("%1초").arg(v), v);
    c->setCurrentIndex(c->findData(v));
  };
  pickData(pre_, jint(rec, "pre_event_s", 5));
  pickData(post_, jint(rec, "post_event_s", 10));
  retention_->setValue(jint(rec, "retention_days", 30));
  const QString suite = jstr(rec, "cipher_suite");
  if (!suite.isEmpty() && cipher_->findData(suite) < 0) cipher_->addItem(suite, suite);
  cipher_->setCurrentIndex(std::max(0, cipher_->findData(suite)));
  dual_->setChecked(field(rec, "dual_record").is_boolean() && rec.at("dual_record").get<bool>());
  const QString target = jstr(rec, "event_storage");
  event_target_->setText(target.isEmpty() ? QStringLiteral("녹화본에 표시만") : target);
  const bool audio = field(rec, "record_audio").is_boolean() && rec.at("record_audio").get<bool>();
  setChip(audio_lock_, audio ? QStringLiteral("▲ 녹음 켜짐") : QStringLiteral("잠김"), Tone::Warn);
  filling_ = false;
  refreshMode();
}

void CameraSettingsPage::setDraft(const QString& key, const json& value) {
  if (filling_ || camera_.isEmpty() || !base_.contains("id")) return;
  const std::string k = ss(key);
  if (key == QLatin1String("password") && value.is_string() && value.get<std::string>().empty())
    draft_.erase(k);
  else
    draft_[k] = value;
  failed_ = false;
  refreshState();
}

void CameraSettingsPage::setRecording(const char* key, const json& value) {
  if (filling_ || camera_.isEmpty() || !base_.contains("id")) return;
  draft_["recording"][key] = value;
  failed_ = false;
  if (std::string_view(key) == "mode") refreshMode();
  refreshState();
}

int CameraSettingsPage::dirtyCount() const {
  if (!base_.contains("id")) return 0;
  return static_cast<int>(changedKeys(base_, draft_).size()) + (group_pending_ ? 1 : 0);
}

bool CameraSettingsPage::readOnly() const {
  return forbidden_ || (deps_.session && !deps_.session->hasGlobalPermission(kManage));
}

void CameraSettingsPage::revert() {
  if (saving_) return;
  draft_ = base_;
  group_pending_ = false;
  failed_ = false;
  off_reason_.clear();
  fillFields();
  refreshState();
}

// ---------------------------------------------------------------- 표시

void CameraSettingsPage::refreshMode() {
  const json rec = field(draft_, "recording");
  const QString mode = jstr(rec, "mode").isEmpty() ? QStringLiteral("continuous") : jstr(rec, "mode");
  for (int i = 0; i < 4; ++i) modes_->button(i)->setChecked(mode == QLatin1String(kModes[i].id));
  const Schedule sched = scheduleFromJson(field(rec, "schedule"));
  grid_->setSchedule(sched);
  const bool on = mode == QLatin1String("schedule");
  grid_->setEditable(on && !readOnly() && !saving_);
  for (QAbstractButton* b : brushes_->buttons()) b->setEnabled(on && !readOnly() && !saving_);
  schedule_note_->setVisible(!on);
  tz_->setText(sched.tz);
}

void CameraSettingsPage::refreshSegment() {
  const json rec = field(draft_, "recording");
  const int seg = jint(rec, "segment_seconds", kSegmentDefault);
  segment_value_->setText(QStringLiteral("%1초").arg(seg));
  const SegmentStats st = segmentStats(seg, gopSeconds(findProfile(draft_, jstr(draft_, "record_profile"))));
  segment_actual_->setText(QStringLiteral("%1~%2초").arg(st.actual_min, 0, 'f', 1).arg(st.actual_max, 0, 'f', 1));
  segment_per_day_->setText(QStringLiteral("약 %1개").arg(QLocale(QLocale::English).toString(st.per_day)));
  segment_index_->setText(QStringLiteral("%1 MB/일").arg(st.index_mb, 0, 'f', 1));
  for (QAbstractButton* b : segment_presets_->buttons()) b->setChecked(segment_presets_->id(b) == seg);
  group_label_->setText(group_name_.isEmpty() ? QStringLiteral("그룹 없음")
                                              : QStringLiteral("%1 · %2대").arg(group_name_).arg(group_members_.size()));
  group_apply_->setVisible(!group_pending_);
  group_apply_->setEnabled(group_members_.size() > 1 && !readOnly() && !saving_);
  group_pending_box_->setVisible(group_pending_);
  group_pending_label_->setText(QStringLiteral("● %1대에 적용 예정").arg(group_members_.size()));
}

void CameraSettingsPage::refreshUsage() {
  const json rec = field(draft_, "recording");
  const int days = jint(rec, "retention_days", 30);
  const bool dual = field(rec, "dual_record").is_boolean() && rec.at("dual_record").get<bool>();
  usage_node_->setText(usagePerNode(record_kbps_, days));
  usage_total_->setText(usageTotal(record_kbps_, days, dual));
  dual_label_->setText(dual ? QStringLiteral("대기 노드도 녹화 · 세션 +1") : QStringLiteral("꺼짐 · 전환 시 공백 가능"));
}

void CameraSettingsPage::refreshState() {
  const bool have = base_.contains("id");
  const QStringList changed = have ? changedKeys(base_, draft_) : QStringList();
  const int dirty = dirtyCount();
  const bool ro = readOnly();
  const bool locked = deps_.session && deps_.session->state() == net::SessionManager::State::Reconnecting;
  auto any = [&](std::initializer_list<const char*> keys) {
    return std::any_of(keys.begin(), keys.end(), [&](const char* k) { return changed.contains(QString::fromLatin1(k)); });
  };
  general_changed_->setVisible(any({"name", "host", "http_port"}));
  channels_changed_->setVisible(any({"record_profile", "live_profile", "rtsp_transport"}));
  segment_changed_->setVisible(any({"recording.segment_seconds"}) || group_pending_);
  mode_changed_->setVisible(any({"recording.mode", "recording.schedule"}));
  buffer_changed_->setVisible(any({"recording.pre_event_s", "recording.post_event_s", "recording.retention_days"}));
  cipher_changed_->setVisible(any({"recording.cipher_suite", "recording.dual_record"}));
  security_changed_->setVisible(any({"username", "password"}));

  QString state;
  if (!have) {
    status_->hide();
  } else {
    status_->show();
    if (ro) {
      setChip(status_, QStringLiteral("읽기 전용 · camera.manage 필요"), Tone::Muted), state = QStringLiteral("readonly");
    } else if (saving_) {
      setChip(status_, QStringLiteral("저장 중…"), Tone::Normal), state = QStringLiteral("saving");
    } else if (failed_) {
      setChip(status_, QStringLiteral("✕ 저장 실패"), Tone::Bad), state = QStringLiteral("failed");
    } else if (dirty > 0 && locked) {
      setChip(status_, QStringLiteral("● 저장 잠김 · 서버 전환 중"), Tone::Warn), state = QStringLiteral("locked");
    } else if (dirty > 0) {
      setChip(status_, QStringLiteral("● 저장 안 됨 · %1").arg(dirty), Tone::Warn), state = QStringLiteral("dirty");
    } else {
      setChip(status_, QStringLiteral("✓ 저장됨"), Tone::Ok), state = QStringLiteral("saved");
    }
  }
  status_->setProperty("saveState", state);
  save_->setEnabled(have && dirty > 0 && !ro && !saving_ && !locked);
  save_->setToolTip(locked ? QStringLiteral("서버 전환 중 · 저장 잠김")
                           : ro ? ui::kit::permissionTooltip(kManage) : ui::kit::tooltipWithKey(QStringLiteral("저장"), QKeySequence::Save));
  revert_->setEnabled(have && dirty > 0 && !saving_);
  fail_band_->setVisible(failed_);
  fail_text_->setText(QStringLiteral("%1 · 변경 %2개 유지").arg(fail_reason_).arg(dirty));
  list_->setEnabled(dirty == 0 && !saving_);
  list_->setToolTip(dirty > 0 ? QStringLiteral("저장하거나 되돌린 뒤 다른 카메라를 고릅니다") : QString());
  for (QWidget* w : editors_) w->setEnabled(have && !ro && !saving_);

  const QString name = jstr(draft_, "name");
  path_name_->setText(name);
  head_name_->setText(name);
  QStringList meta = {camera_.left(8)};
  if (!jstr(draft_, "model").isEmpty()) meta << jstr(draft_, "model");
  if (!jstr(draft_, "host").isEmpty()) meta << jstr(draft_, "host");
  head_meta_->setText(have ? meta.join(QStringLiteral(" · ")) : QString());
  head_meta_->setToolTip(camera_);
  if (!have) {
    head_rec_->clear();
  } else if (jstr(field(base_, "recording"), "mode") == QLatin1String("off")) {
    head_rec_->setText(QStringLiteral("○ 녹화 꺼짐"));
    health::setTone(head_rec_, Tone::Muted);
  } else if (record_state_ == QLatin1String("streaming")) {
    head_rec_->setText(QStringLiteral("● REC · 녹화 채널 수신 중"));
    health::setTone(head_rec_, Tone::Bad);
  } else {
    head_rec_->setText(record_state_.isEmpty() ? QString() : QStringLiteral("○ 녹화 채널 %1").arg(record_state_));
    health::setTone(head_rec_, Tone::Warn);
  }
  const json* rec_p = findProfile(draft_, jstr(draft_, "record_profile"));
  const json* live_p = findProfile(draft_, jstr(draft_, "live_profile"));
  ladder_small_->setText(QStringLiteral("라이브 · %1").arg(sizeOf(live_p ? live_p : rec_p)));
  ladder_big_->setText(QStringLiteral("녹화 · %1").arg(sizeOf(rec_p)));
  refreshSegment();
  refreshUsage();
  grid_->setEditable(jstr(field(draft_, "recording"), "mode") == QLatin1String("schedule") && !ro && !saving_);
}

// ---------------------------------------------------------------- 저장

void CameraSettingsPage::save() {
  const bool locked = deps_.session && deps_.session->state() == net::SessionManager::State::Reconnecting;
  if (!deps_.rest || saving_ || readOnly() || locked || dirtyCount() == 0) return;
  json patch = savePatch(base_, draft_);
  // 사유는 서버 감사 기록용 — 지금 서버는 모르는 키를 무시한다
  if (!off_reason_.isEmpty() && patch.contains("recording")) patch["reason"] = ss(off_reason_);
  saving_ = true;
  failed_ = false;
  group_failed_ = 0;
  refreshState();
  refreshMode();
  const int gen = generation_;
  if (patch.empty()) return saveGroup(0, gen);
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->put(kCameras + QLatin1Char('/') + camera_, patch, [self, gen](net::ApiResult r) {
    if (!self || gen != self->generation_) return;
    self->finishSave(r);
  });
}

void CameraSettingsPage::finishSave(const net::ApiResult& r) {
  if (!r.ok) {
    saving_ = false;
    if (r.status == 403) forbidden_ = true;
    fail(failReason(r));
    return;
  }
  // 서버가 돌려준 저장 결과를 새 기준으로(비밀번호는 응답에 없으므로 칸도 비운다)
  base_ = r.body.is_object() ? r.body : draft_;
  if (!base_.contains("recording") || !base_["recording"].is_object()) base_["recording"] = json::object();
  base_.erase("password");
  draft_ = base_;
  off_reason_.clear();
  fillFields();
  if (group_pending_) return saveGroup(0, generation_);
  saving_ = false;
  refreshState();
  refreshMode();
  emit notice(QStringLiteral("저장했습니다"));
  loadStats();
}

void CameraSettingsPage::saveGroup(int index, int generation) {
  QStringList others = group_members_;
  others.removeAll(camera_);
  if (index >= others.size()) {
    saving_ = false;
    if (group_failed_ > 0) {
      fail(QStringLiteral("같은 그룹 %1대 중 %2대에 적용하지 못했습니다").arg(others.size()).arg(group_failed_));
    } else {
      group_pending_ = false;
      refreshState();
      emit notice(QStringLiteral("저장했습니다 · 같은 그룹 %1대에 세그먼트 %2초 적용")
                      .arg(others.size())
                      .arg(jint(field(base_, "recording"), "segment_seconds", kSegmentDefault)));
    }
    refreshMode();
    return;
  }
  const json body = {{"segment_seconds", jint(field(draft_, "recording"), "segment_seconds", kSegmentDefault)}};
  QPointer<CameraSettingsPage> self(this);
  deps_.rest->put(kCameras + QLatin1Char('/') + others[index] + QStringLiteral("/recording"), body,
                  [self, index, generation](net::ApiResult r) {
                    if (!self || generation != self->generation_) return;
                    if (!r.ok) ++self->group_failed_;
                    self->saveGroup(index + 1, generation);
                  });
}

void CameraSettingsPage::fail(const QString& reason) {
  failed_ = true;
  fail_reason_ = reason;
  refreshState();
  refreshMode();
}

// ---------------------------------------------------------------- 대화 상자

ui::kit::DangerConfirm* CameraSettingsPage::askRecordingOff() {
  if (!base_.contains("id") || readOnly()) return nullptr;
  const QString name = jstr(draft_, "name");
  auto* dlg = new ui::kit::DangerConfirm(
      QStringLiteral("녹화 끄기"),
      QStringLiteral("○ 끄는 동안 녹화 공백 — 그 사이 영상은 다시 만들 수 없습니다. 꺼진 구간은 재생 레인에 녹화 꺼짐으로 남습니다. "
                     "실제 반영은 저장을 누를 때입니다."),
      name.isEmpty() ? camera_ : name, QStringLiteral("녹화 끄기"), this);
  dlg->setObjectName(QStringLiteral("S10-04-off"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  QPointer<CameraSettingsPage> self(this);
  connect(dlg, &QDialog::accepted, this, [self, dlg] {
    if (!self) return;
    self->off_reason_ = dlg->reason();
    self->setRecording("mode", "off");
  });
  connect(dlg, &QDialog::finished, this, [this] { refreshMode(); });
  dlg->open();
  return dlg;
}

QDialog* CameraSettingsPage::askGroupApply() {
  if (group_members_.size() < 2 || readOnly()) return nullptr;
  const int seg = jint(field(draft_, "recording"), "segment_seconds", kSegmentDefault);
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S10-05-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setWindowTitle(QStringLiteral("그룹에 적용"));
  ui::kit::setThemedStyle(dlg, settingsStyle());
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kSpaceXl + 2, m::kSpaceXl + 2, m::kSpaceXl + 2, m::kSpaceXl + 2);
  col->setSpacing(m::kSpaceLg);
  auto* title = new QLabel(QStringLiteral("세그먼트 %1초 · %2 에 적용").arg(seg).arg(group_name_), dlg);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  col->addWidget(title);
  auto* list = new Card(dlg);
  list->setObjectName(QStringLiteral("S10-05-dialog-list"));
  list->box()->setContentsMargins(m::kSpaceMd + 2, m::kSpaceSm, m::kSpaceMd + 2, m::kSpaceSm);
  for (const QString& id : group_members_) {
    const json c = id == camera_ ? base_ : cameraById(id);
    auto* row = hbox();
    row->addWidget(new QLabel(c.is_object() ? jstr(c, "name") : id, list), 1);
    auto* from = health::mutedLabel(c.is_object() ? QStringLiteral("%1초").arg(jint(field(c, "recording"), "segment_seconds", kSegmentDefault))
                                                  : QStringLiteral("—"),
                                    list);
    from->setFont(monoFont(m::kTextSm));
    row->addWidget(from);
    row->addWidget(new QLabel(QStringLiteral("→"), list));
    auto* to = new QLabel(QStringLiteral("%1초").arg(seg), list);
    to->setFont(monoFont(m::kTextSm));
    row->addWidget(to);
    list->box()->addLayout(row);
  }
  col->addWidget(list);
  col->addWidget(health::mutedLabel(QStringLiteral("다음 세그먼트부터 · 저장할 때 반영 · 감사 기록"), dlg));
  auto* buttons = hbox();
  buttons->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S10-05-dialog-cancel"));
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* apply = ui::kit::primaryButton(QStringLiteral("%1대에 적용").arg(group_members_.size()), dlg);
  apply->setObjectName(QStringLiteral("S10-05-dialog-apply"));
  connect(apply, &QPushButton::clicked, dlg, &QDialog::accept);
  buttons->addWidget(apply);
  col->addLayout(buttons);
  connect(dlg, &QDialog::accepted, this, [this] {
    group_pending_ = true;
    failed_ = false;
    refreshState();
  });
  dlg->open();
  return dlg;
}

QDialog* CameraSettingsPage::askReplace() {
  if (!base_.contains("id") || readOnly()) return nullptr;
  auto* dlg = new QDialog(this);
  dlg->setObjectName(QStringLiteral("S10-10-dialog"));
  dlg->setAttribute(Qt::WA_DeleteOnClose);
  dlg->setWindowTitle(QStringLiteral("장치 교체"));
  dlg->setMinimumWidth(500);
  ui::kit::setThemedStyle(dlg, settingsStyle());
  auto* col = new QVBoxLayout(dlg);
  col->setContentsMargins(m::kSpaceXl + 2, m::kSpaceXl + 2, m::kSpaceXl + 2, m::kSpaceXl + 2);
  col->setSpacing(m::kSpaceLg);
  auto* head = hbox();
  auto* title = new QLabel(QStringLiteral("장치 교체"), dlg);
  title->setFont(ui::uiFont(m::kTextMd, QFont::DemiBold));
  head->addWidget(title);
  head->addStretch(1);
  head->addWidget(new ui::HelpButton(
      QStringLiteral("장치 교체"), QStringLiteral("같은 자리의 카메라를 바꿀 때 새로 등록하지 않고 카메라 ID 를 유지합니다."),
      QStringLiteral("권한 · 레이아웃 · 그룹 · 녹화 이력이 끊기지 않고, 재생 타임라인에 교체 마커가 남습니다. 해상도나 화각이 바뀌면 "
                     "마스크는 다시 확인할 때까지 내보내기에 쓰이지 않습니다. 서버 엔드포인트: POST /api/v1/cameras/{id}/replace."),
      dlg));
  col->addLayout(head);
  auto* info = new QGridLayout;
  info->setHorizontalSpacing(m::kSpaceLg);
  info->addWidget(health::mutedLabel(QStringLiteral("유지"), dlg), 0, 0);
  info->addWidget(new QLabel(QStringLiteral("%1 · %2").arg(camera_.left(8), jstr(base_, "name")), dlg), 0, 1);
  info->addWidget(health::mutedLabel(QStringLiteral("현재 장치"), dlg), 1, 0);
  QStringList dev;
  for (const char* k : {"model", "serial", "host"})
    if (!jstr(base_, k).isEmpty()) dev << (std::string_view(k) == "serial" ? QStringLiteral("S/N ") : QString()) + jstr(base_, k);
  info->addWidget(new QLabel(dev.join(QStringLiteral(" · ")), dlg), 1, 1);
  info->setColumnStretch(1, 1);
  col->addLayout(info);
  auto* fields = hbox();
  auto edit = [&](const QString& label, const QString& name, const QString& value, bool secret) {
    auto* box = new QVBoxLayout;
    box->setSpacing(m::kSpaceXs);
    box->addWidget(fieldLabel(label, dlg));
    auto* e = new QLineEdit(value, dlg);
    e->setObjectName(name);
    e->setAccessibleName(label);
    if (secret) e->setEchoMode(QLineEdit::Password);
    box->addWidget(e);
    fields->addLayout(box, secret ? 1 : 2);
    return e;
  };
  QLineEdit* host = edit(QStringLiteral("새 장치 주소"), QStringLiteral("S10-10-host"), jstr(base_, "host"), false);
  QLineEdit* user = edit(QStringLiteral("계정"), QStringLiteral("S10-10-user"), jstr(base_, "username"), false);
  QLineEdit* pass = edit(QStringLiteral("비밀번호"), QStringLiteral("S10-10-password"), {}, true);
  col->addLayout(fields);
  auto* steps = new QLabel(QStringLiteral("1. 기능 조사 · 프로파일 다시 연결\n2. 마스크 · PTZ 범위 재확인\n3. 타임라인에 교체 표시"), dlg);
  col->addWidget(steps);
  auto* result = new QLabel(dlg);
  result->setObjectName(QStringLiteral("S10-10-result"));
  result->setWordWrap(true);
  result->hide();
  col->addWidget(result);
  auto* buttons = hbox();
  buttons->addStretch(1);
  auto* cancel = ui::kit::secondaryButton(QStringLiteral("취소"), dlg);
  cancel->setObjectName(QStringLiteral("S10-10-cancel"));
  connect(cancel, &QPushButton::clicked, dlg, &QDialog::reject);
  buttons->addWidget(cancel);
  auto* start = ui::kit::primaryButton(QStringLiteral("조사 시작"), dlg);
  start->setObjectName(QStringLiteral("S10-10-start"));
  buttons->addWidget(start);
  col->addLayout(buttons);
  const QString path = kCameras + QLatin1Char('/') + camera_ + QStringLiteral("/replace");
  QPointer<CameraSettingsPage> self(this);
  QPointer<QDialog> guard(dlg);
  connect(start, &QPushButton::clicked, dlg, [=, this] {
    start->setEnabled(false);
    const json body = {{"host", ss(host->text().trimmed())},
                       {"port", jint(base_, "http_port", 80)},
                       {"username", ss(user->text().trimmed())},
                       {"password", ss(pass->text())}};
    deps_.rest->post(path, body, [self, guard, start, result, path](net::ApiResult r) {
      if (!self || !guard) return;
      start->setEnabled(true);
      const Probe probe = ui::kit::classifyProbe(r);
      result->setProperty("screenState", probe == Probe::ServerPending ? QStringLiteral("server_pending") : QString());
      switch (probe) {
        case Probe::Available:
          emit self->notice(QStringLiteral("장치 교체 조사를 시작했습니다"));
          guard->accept();
          return self->loadCamera(self->camera_);
        case Probe::ServerPending:
          result->setText(QStringLiteral("서버 준비 중 — POST %1 이 아직 없습니다").arg(path));
          break;
        case Probe::NoPermission:
          result->setText(ui::kit::permissionTooltip(kManage));
          break;
        case Probe::Error:
          result->setText(QStringLiteral("조사를 시작하지 못했습니다 — %1").arg(failReason(r)));
          break;
      }
      health::setTone(result, probe == Probe::ServerPending ? Tone::Muted : Tone::Bad);
      result->show();
    });
  });
  dlg->open();
  return dlg;
}

}  // namespace nvr::client::screens::camera_settings
