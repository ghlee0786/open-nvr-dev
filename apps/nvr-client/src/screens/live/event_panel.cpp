#include "screens/live/event_panel.h"

#include "screens/alarm/alarm_logic.h"

#include <algorithm>
#include <utility>

#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QToolButton>
#include <QVBoxLayout>

#include "common/json_util.h"
#include "net/rest_client.h"
#include "timeline/recording_index.h"
#include "timeline/timeline_model.h"
#include "ui/help_button.h"
#include "ui/icons.h"
#include "ui/kit/buttons.h"
#include "ui/kit/feature_probe.h"
#include "ui/kit/format_time.h"
#include "ui/kit/screen_state.h"
#include "ui/kit/style.h"
#include "ui/metrics.h"
#include "ui/theme.h"

namespace nvr::client::screens::live {

using nlohmann::json;
namespace m = ui::metrics;

namespace {

QString jstr(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_string() ? qs(it->get<std::string>()) : QString();
}

qint64 ji64(const json& j, const char* key) {
  auto it = j.find(key);
  return it != j.end() && it->is_number() ? it->get<qint64>() : 0;
}

// 줄 전체를 누르면 재생 — 안의 [확인] 단추는 자기 클릭을 먼저 먹는다
class EventRow : public QFrame {
 public:
  using QFrame::QFrame;
  std::function<void()> activated;

 protected:
  void mousePressEvent(QMouseEvent* e) override { e->accept(); }  // 놓을 때 받으려면 누름을 받아야 한다
  void mouseReleaseEvent(QMouseEvent* e) override {
    if (e->button() == Qt::LeftButton && rect().contains(e->position().toPoint()) && activated) activated();
    QFrame::mouseReleaseEvent(e);
  }
};

}  // namespace

std::optional<LiveEvent> liveEventFromJson(const json& j) {
  if (!j.is_object()) return std::nullopt;
  LiveEvent ev;
  ev.id = jstr(j, "id");
  ev.camera = jstr(j, "camera_id");
  if (ev.id.isEmpty() || ev.camera.isEmpty()) return std::nullopt;
  ev.type = jstr(j, "type");
  ev.severity = static_cast<int>(ji64(j, "severity"));
  ev.at_us = ji64(j, "start_us");
  ev.acked = ji64(j, "acked_us") > 0;
  if (auto d = j.find("data"); d != j.end() && d->is_object()) ev.alarm = jstr(*d, "alarm_id");
  if (ev.alarm.isEmpty()) ev.alarm = jstr(j, "alarm_id");
  return ev;
}

QString eventTypeName(const QString& type) {
  static const std::map<QString, QString> names = {
      {QStringLiteral("motion"), QStringLiteral("모션 감지")},
      {QStringLiteral("line_crossing"), QStringLiteral("라인 통과")},
      {QStringLiteral("intrusion"), QStringLiteral("침입")},
      {QStringLiteral("tamper"), QStringLiteral("영상 훼손")},
      {QStringLiteral("video_loss"), QStringLiteral("영상 끊김")},
      {QStringLiteral("io"), QStringLiteral("IO 입력")},
      {QStringLiteral("digital_input"), QStringLiteral("IO 입력")},
      {QStringLiteral("camera_offline"), QStringLiteral("연결 끊김")},
      {QStringLiteral("disk"), QStringLiteral("디스크")},
      // 서버가 남기는 type — PullPoint eventKind(motion · input · relay · other) · 서버 사건(camera.* · recording.* · storage.*)
      {QStringLiteral("input"), QStringLiteral("IO 입력")},
      {QStringLiteral("relay"), QStringLiteral("릴레이 출력")},
      {QStringLiteral("other"), QStringLiteral("기타 이벤트")},
      {QStringLiteral("camera.offline"), QStringLiteral("연결 끊김")},
      {QStringLiteral("camera.online"), QStringLiteral("연결 복구")},
      {QStringLiteral("camera.auth_failed"), QStringLiteral("카메라 인증 실패")},
      {QStringLiteral("camera.clock_skew"), QStringLiteral("카메라 시각 어긋남")},
      {QStringLiteral("recording.gap"), QStringLiteral("녹화 공백")},
      {QStringLiteral("recording.integrity"), QStringLiteral("녹화 무결성")},
      {QStringLiteral("storage.volume_offline"), QStringLiteral("볼륨 오프라인")},
      {QStringLiteral("storage.volume_full"), QStringLiteral("볼륨 가득 참")},
  };
  auto it = names.find(type);
  return it != names.end() ? it->second : type;
}

EventPanel::EventPanel(net::RestClient* rest, QWidget* parent)
    : QWidget(parent), rest_(rest), state_(new ui::kit::ScreenState), list_(new QWidget), rows_(new QVBoxLayout(list_)),
      unacked_(new QLabel(this)), stall_(new QLabel(this)) {
  setObjectName(QStringLiteral("S1-14"));
  setAttribute(Qt::WA_StyledBackground);
  auto* box = new QVBoxLayout(this);
  box->setContentsMargins(0, 0, 0, 0);
  box->setSpacing(0);

  auto* head = new QWidget(this);
  head->setObjectName(QStringLiteral("S1-14-head"));
  head->setAttribute(Qt::WA_StyledBackground);
  auto* hbox = new QHBoxLayout(head);
  hbox->setContentsMargins(m::kSpaceLg, m::kSpaceMd, m::kSpaceMd, m::kSpaceMd);
  hbox->setSpacing(m::kSpaceMd);
  auto* title = new QLabel(QStringLiteral("실시간 이벤트"), head);
  title->setFont(ui::uiFont(m::kTextBody, QFont::DemiBold));
  unacked_->setObjectName(QStringLiteral("S1-14-unacked"));
  unacked_->setFont(ui::uiFont(m::kTextXs));
  stall_->setObjectName(QStringLiteral("S1-14-stall"));
  stall_->setFont(ui::uiFont(m::kTextXs, QFont::DemiBold));
  stall_->hide();
  hbox->addWidget(title);
  hbox->addWidget(unacked_);
  hbox->addWidget(stall_);
  hbox->addStretch(1);
  hbox->addWidget(new ui::HelpButton(
      QStringLiteral("실시간 이벤트"),
      QStringLiteral("카메라 이벤트와 시스템 경보가 새로운 순서로 쌓입니다. 정보 이벤트는 [확인] 한 번으로, 알람은 조치 메모를 "
                     "적어야 확인됩니다."),
      QStringLiteral("심각도 = ◆ 심각 · ▲ 주의 · ● 정보 · ✓ 처리됨. 담당자 지정 · 인계는 알람 콘솔에서 합니다. 항목을 누르면 그 "
                     "시점 재생으로 이동합니다. 실시간 수신이 끊기면 이 머리글에 '수신 중단 n초'가 뜹니다. 이벤트 스냅샷 "
                     "이미지는 서버가 내려 주면 보입니다(GET /api/v1/events/{id}/snapshot)."),
      head));
  box->addWidget(head);

  rows_->setContentsMargins(0, 0, 0, 0);
  rows_->setSpacing(0);
  rows_->addStretch(1);
  auto* scroll = new QScrollArea;
  scroll->setObjectName(QStringLiteral("S1-14-list"));
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  scroll->setWidget(list_);
  state_->setObjectName(QStringLiteral("S1-14-state"));
  state_->setContent(scroll);
  box->addWidget(state_, 1);
  connect(state_, &ui::kit::ScreenState::retryRequested, this, &EventPanel::reload);

  ui::kit::setThemedStyle(this, QStringLiteral("#S1-14 { background: {{pn}}; }"
                                               " #S1-14-head { border-bottom: 1px solid {{ln}}; }"
                                               " #S1-14-unacked { color: {{evt}}; border: 1px solid {{wl}}; border-radius: {{r-help}};"
                                               "   padding: 1px 8px; }"
                                               " #S1-14-stall { color: {{rect}}; }"
                                               " #S1-14-list, #S1-14-list > QWidget > QWidget { background: {{pn}}; }"
                                               " QFrame[eventRow=\"true\"] { border-bottom: 1px solid {{ln}}; }"
                                               " QFrame[eventRow=\"true\"]:hover { background: {{rs}}; }"
                                               " QLabel[role=\"time\"] { color: {{tx2}}; }"
                                               " QLabel[role=\"note\"] { color: {{tx3}}; }"
                                               " QLabel[role=\"alarm\"] { color: {{rect}}; border: 1px solid {{bl}}; border-radius: {{r-lg}};"
                                               "   padding: 0 6px; }"));
  connect(&ui::ThemeManager::instance(), &ui::ThemeManager::themeChanged, this, &EventPanel::rebuild);

  reload_timer_.setInterval(kReloadMs);
  connect(&reload_timer_, &QTimer::timeout, this, &EventPanel::reload);
  reload_timer_.start();
  stall_timer_.setInterval(1000);
  connect(&stall_timer_, &QTimer::timeout, this, &EventPanel::updateHeader);
  updateHeader();
}

void EventPanel::setCameraNames(std::function<QString(const QString&)> name) {
  name_ = std::move(name);
  rebuild();
}

void EventPanel::reload() {
  if (!rest_ || loading_) return;
  loading_ = true;  // 처음 상태가 '불러오는 중' 이다 — 주기적으로 다시 받을 때는 상태를 흔들지 않는다
  const qint64 now = QDateTime::currentMSecsSinceEpoch() * 1000;
  const qint64 from = now - 24LL * 3600 * 1'000'000;
  QPointer<EventPanel> self(this);
  rest_->get(QStringLiteral("/api/v1/events?from=%1&limit=%2").arg(from).arg(kMaxRows), [self](net::ApiResult r) {
    if (!self) return;
    self->loading_ = false;
    const ui::kit::Probe probe = ui::kit::classifyProbe(r);
    if (!ui::kit::applyProbe(self->state_, probe, r, {QStringLiteral("GET /api/v1/events")}, QStringLiteral("EVENT")))
      return;
    QList<LiveEvent> got;
    if (auto it = r.body.find("events"); r.body.is_object() && it != r.body.end() && it->is_array())
      for (const json& e : *it)
        if (auto ev = liveEventFromJson(e)) got << *ev;
    std::stable_sort(got.begin(), got.end(), [](const LiveEvent& a, const LiveEvent& b) { return a.at_us > b.at_us; });
    self->events_ = got;
    self->pushed_unacked_.clear();  // 서버 목록으로 새로 — 그 밖은 모른다
    self->pushed_order_.clear();
    self->pushed_overflow_.clear();
    self->loadAlarms();
    self->state_->showReady();  // 앞서 오류 · 준비 중이었어도 이제 받았다(빈 목록이면 rebuild 가 빈 상태로)
    self->rebuild();
  });
}

void EventPanel::clear() {
  events_.clear();
  acked_here_.clear();
  pushed_unacked_.clear();
  pushed_order_.clear();
  pushed_overflow_.clear();
  alarm_closed_.clear();
  alarms_known_ = false;
  rebuild();
}

void EventPanel::addEvent(const LiveEvent& ev) {
  auto same = std::find_if(events_.begin(), events_.end(), [&](const LiveEvent& e) { return e.id == ev.id; });
  if (same != events_.end()) events_.erase(same);
  const auto at = std::find_if(events_.begin(), events_.end(), [&](const LiveEvent& e) { return e.at_us < ev.at_us; });
  events_.insert(at, ev);
  if (pushed_unacked_.remove(ev.id)) pushed_order_.removeOne(ev.id);
  while (events_.size() > kMaxRows) {
    if (!events_.last().acked && !pushed_unacked_.contains(events_.last().id)) {
      pushed_unacked_.insert(events_.last().id, events_.last().camera);
      pushed_order_ << events_.last().id;
    }
    events_.removeLast();
  }
  while (pushed_unacked_.size() > pushed_limit_ && !pushed_order_.isEmpty())
    pushed_overflow_.insert(pushed_unacked_.take(pushed_order_.takeFirst()));
  rebuild();
}

void EventPanel::setAlarmState(const QString& alarm, const QString& state) {
  if (alarm.isEmpty() || state.isEmpty()) return;
  alarm::Alarm a;
  a.state = state;
  alarm_closed_.insert(alarm, alarm::isClosed(a));
  refreshCritical();
}

void EventPanel::loadAlarms() {
  if (!rest_) return;
  QPointer<EventPanel> self(this);
  rest_->get(QStringLiteral("/api/v1/alarms"), [self](net::ApiResult r) {
    if (!self || !r.ok) return;  // 모르는 서버(404 …)면 이벤트 확인으로 본다
    self->alarms_known_ = true;
    QSet<QString> open;
    for (const alarm::Alarm& a : alarm::alarmsFromJson(r.body)) {
      self->alarm_closed_.insert(a.id, alarm::isClosed(a));
      if (!alarm::isClosed(a)) open.insert(a.id);
    }
    // 열린 목록에 없는 연결 알람은 닫힌 것이다
    for (const LiveEvent& e : self->events_)
      if (!e.alarm.isEmpty() && !open.contains(e.alarm)) self->alarm_closed_.insert(e.alarm, true);
    self->refreshCritical();
  });
}


void EventPanel::setReceiving(bool receiving) {
  if (receiving_ == receiving) return;
  receiving_ = receiving;
  if (!receiving) {
    stalled_.start();
    stall_timer_.start();
  } else {
    stall_timer_.stop();
  }
  updateHeader();
}

int EventPanel::unackedCount() const {
  return static_cast<int>(std::count_if(events_.begin(), events_.end(), [](const LiveEvent& e) { return !e.acked; }));
}

void EventPanel::refreshCritical() {
  const bool pending = criticalPending();
  if (pending != critical_pending_) {
    critical_pending_ = pending;
    emit criticalPendingChanged(pending);
  }
}

bool EventPanel::criticalPending() const {
  // 결정 L: 연결된 알람의 상태를 알면 닫혔는지로(확인 ack 와 상관없이), 모르면 이벤트 확인으로 본다
  return std::any_of(events_.begin(), events_.end(), [this](const LiveEvent& e) {
    if (timeline::severityFromServer(e.severity) != QLatin1String("critical")) return false;
    if (const auto it = alarm_closed_.find(e.alarm); !e.alarm.isEmpty() && it != alarm_closed_.end()) return !*it;
    return !e.acked;
  });
}

void EventPanel::acknowledge(const QString& id) {
  auto it = std::find_if(events_.begin(), events_.end(), [&](const LiveEvent& e) { return e.id == id; });
  if (it == events_.end() || it->acked || locked_) return;  // 잠긴 동안에는 확인하지 않는다(S1-18)
  if (!it->alarm.isEmpty()) {
    emit alarmResolveRequested(*it);
    return;
  }
  if (!rest_) return;
  QPointer<EventPanel> self(this);
  rest_->post(QStringLiteral("/api/v1/events/%1/ack").arg(id), json::object(), [self, id](net::ApiResult r) {
    if (!self) return;
    if (!r.ok) {
      switch (ui::kit::classifyProbe(r)) {
        case ui::kit::Probe::ServerPending:
          emit self->notice(QStringLiteral("서버 준비 중 — POST /api/v1/events/{id}/ack"));
          break;
        case ui::kit::Probe::NoPermission: emit self->notice(QStringLiteral("권한: EVENT 필요")); break;
        default: emit self->notice(QStringLiteral("이벤트를 확인하지 못했다 — 다시 시도")); break;
      }
      return;
    }
    self->markAcked(id);
  });
}

void EventPanel::markAcked(const QString& id) {
  acked_here_.insert(id);
  applyAck(id);
}

void EventPanel::markAckedElsewhere(const QString& id) { applyAck(id); }

void EventPanel::applyAck(const QString& id) {
  QString camera;
  for (LiveEvent& e : events_)
    if (e.id == id && !e.acked) e.acked = true, camera = e.camera;
  if (camera.isEmpty() && pushed_unacked_.contains(id)) {  // 목록 밖으로 밀려난 것을 확인했다
    camera = pushed_unacked_.take(id);
    pushed_order_.removeOne(id);
  }
  rebuild();
  if (camera.isEmpty()) return;
  for (const LiveEvent& e : events_)
    if (e.camera == camera && !e.acked) return;  // 그 카메라에 미확인이 남았다 — 표시는 그대로
  for (const QString& cam : pushed_unacked_)
    if (cam == camera) return;  // 목록 밖으로 밀려난 미확인도 남았다
  if (pushed_overflow_.contains(camera)) return;  // 상한으로 버린 미확인이 있다 — reload 까지 유지
  emit cameraEventsAcked(camera);
}

void EventPanel::setLocked(bool locked) {
  if (locked_ == locked) return;
  locked_ = locked;
  rebuild();
}

void EventPanel::updateHeader() {
  unacked_->setText(QStringLiteral("미확인 %1").arg(unackedCount()));
  stall_->setVisible(!receiving_);
  if (!receiving_) stall_->setText(QStringLiteral("수신 중단 %1초").arg(stalled_.elapsed() / 1000));
}

QWidget* EventPanel::makeRow(const LiveEvent& ev, int index) {
  const auto& theme = ui::ThemeManager::instance();
  const QString sev = timeline::severityFromServer(ev.severity);
  const bool here = acked_here_.contains(ev.id);
  // 서버에서 이미 처리된 채 온 알람 = ✓ 처리됨(정상 색). 그 밖은 확인해도 심각도 표기를 그대로 둔다(캔버스 evDefs).
  const bool processed = ev.acked && !here && !ev.alarm.isEmpty();
  const char* bar = processed ? "ok" : sev == QLatin1String("critical") ? "rec" : sev == QLatin1String("warning") ? "ev" : "ac";
  const char* text = processed ? "okt" : sev == QLatin1String("critical") ? "rect" : sev == QLatin1String("warning") ? "evt" : "ac";
  const QString icon = processed ? QStringLiteral("check-circle-fill")
                       : sev == QLatin1String("critical") ? QStringLiteral("diamond-fill")
                       : sev == QLatin1String("warning")  ? QStringLiteral("triangle-fill")
                                                          : QStringLiteral("record-fill");  // 캔버스 ● 정보

  auto* row = new EventRow(list_);
  row->setObjectName(QStringLiteral("S1-14-row-%1").arg(index));
  row->setProperty("eventRow", true);
  row->setProperty("eventId", ev.id);
  row->setCursor(Qt::PointingHandCursor);
  row->setToolTip(QStringLiteral("이 시점 재생"));
  row->activated = [this, camera = ev.camera, at = ev.at_us] { emit playRequested(camera, at); };
  auto* box = new QHBoxLayout(row);
  box->setContentsMargins(m::kSpaceLg, 9, m::kSpaceLg, 9);
  box->setSpacing(10);
  auto* stripe = new QFrame(row);
  stripe->setFixedWidth(3);
  stripe->setStyleSheet(QStringLiteral("background: %1; border-radius: 1px;").arg(theme.color(QString::fromLatin1(bar)).name()));
  box->addWidget(stripe);

  auto* body = new QVBoxLayout;
  body->setSpacing(2);
  auto* line = new QHBoxLayout;
  line->setSpacing(m::kSpaceMd);
  auto* time = new QLabel(ui::kit::formatTime(ev.at_us, ui::kit::TimeFormat::Time), row);
  time->setProperty("role", "time");
  QFont mono = ui::uiFont(m::kTextSm);
  ui::setTabularNumbers(mono);
  time->setFont(mono);
  line->addWidget(time);
  if (!icon.isEmpty()) {
    auto* sym = new QLabel(row);
    sym->setPixmap(ui::iconPixmap(icon, m::kIconXs - 2, theme.color(QString::fromLatin1(text)), devicePixelRatioF()));
    line->addWidget(sym);
  }
  auto* type = new QLabel(eventTypeName(ev.type) + (processed ? QStringLiteral(" · 처리됨") : QString()), row);
  type->setObjectName(QStringLiteral("S1-14-type-%1").arg(index));
  type->setFont(ui::uiFont(m::kTextXs, QFont::DemiBold));
  type->setStyleSheet(QStringLiteral("color: %1;").arg(theme.color(QString::fromLatin1(text)).name()));
  line->addWidget(type);
  if (!ev.alarm.isEmpty()) {
    auto* chip = new QLabel(QStringLiteral("알람"), row);
    chip->setProperty("role", "alarm");
    chip->setFont(ui::uiFont(m::kTextXs));
    line->addWidget(chip);
  }
  line->addStretch(1);
  body->addLayout(line);
  auto* cam = new QLabel(name_ ? name_(ev.camera) : ev.camera, row);
  cam->setFont(ui::uiFont(m::kTextSm));
  // 패널 폭(최대 330)보다 긴 카메라 이름은 잘라서 [확인] 이 밀려나지 않게
  cam->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
  body->addWidget(cam);
  box->addLayout(body, 1);

  // [확인] · 잠김 · 확인됨 · 조치 기록(캔버스 showAck · note)
  const QString note_text = !ev.acked && locked_ ? QStringLiteral("잠김")
                            : here               ? (ev.alarm.isEmpty() ? QStringLiteral("확인됨") : QStringLiteral("조치 기록"))
                                                 : QString();
  if (!ev.acked && !locked_) {
    QPushButton* ack = ui::kit::secondaryButton(QStringLiteral("확인"), row);
    ui::kit::setButtonSmall(ack);
    ack->setObjectName(QStringLiteral("S1-14-ack-%1").arg(index));
    ack->setToolTip(ev.alarm.isEmpty() ? QStringLiteral("이벤트 확인") : QStringLiteral("알람 조치 메모를 적고 확인"));
    connect(ack, &QPushButton::clicked, this, [this, id = ev.id] { acknowledge(id); });
    box->addWidget(ack);
  } else if (!note_text.isEmpty()) {
    auto* note = new QLabel(note_text, row);
    note->setObjectName(QStringLiteral("S1-14-note-%1").arg(index));
    note->setProperty("role", "note");
    note->setFont(ui::uiFont(m::kTextXs));
    if (!ev.acked && locked_) note->setToolTip(QStringLiteral("조작 잠김 — 잠금을 풀면 확인할 수 있습니다"));
    box->addWidget(note);
  }
  return row;
}

void EventPanel::rebuild() {
  while (rows_->count() > 1) {
    QLayoutItem* item = rows_->takeAt(0);
    delete item->widget();
    delete item;
  }
  for (int i = 0; i < events_.size(); ++i) rows_->insertWidget(i, makeRow(events_[i], i));
  if (state_->state() != ui::kit::ScreenState::State::Error &&
      state_->state() != ui::kit::ScreenState::State::ServerPending &&
      state_->state() != ui::kit::ScreenState::State::NoPermission) {
    if (events_.isEmpty())
      state_->showEmpty(QStringLiteral("최근 24시간 이벤트가 없다"), QStringLiteral("새 이벤트가 오면 여기에 쌓인다"));
    else
      state_->showReady();
  }
  updateHeader();
  refreshCritical();
}

}  // namespace nvr::client::screens::live
